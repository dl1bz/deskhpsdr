/* Copyright (C)
* 2015 - John Melton, G0ORX/N6LYT
* 2024-2026 - Heiko Amft, DL1BZ (Project deskHPSDR)
*
* SPDX-License-Identifier: GPL-3.0-or-later
*
*   This program is free software: you can redistribute it and/or modify
*   it under the terms of the GNU General Public License as published by
*   the Free Software Foundation, either version 3 of the License, or
*   (at your option) any later version.
*
*   This program is distributed in the hope that it will be useful,
*   but WITHOUT ANY WARRANTY; without even the implied warranty of
*   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
*   GNU General Public License for more details.
*
*   You should have received a copy of the GNU General Public License
*   along with this program.  If not, see <https://www.gnu.org/licenses/>.
*
*/

#include <gtk/gtk.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <net/if_arp.h>
#include <net/if.h>
#include <netinet/ip.h>
#include <ifaddrs.h>
#include <semaphore.h>
#include <math.h>
#include <sys/select.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>

#include "main.h"
#include "alex.h"
#include "audio.h"
#include "band.h"
#include "new_protocol.h"
#include "discovered.h"
#include "mode.h"
#include "filter.h"
#include "radio.h"
#include "receiver.h"
#include "transmitter.h"
#include "tx_off.h"
#include "vfo.h"
#include "toolbar.h"
#include "vox.h"
#include "ext.h"
#include "iambic.h"
#include "rigctl.h"
#include "message.h"
#include "nw_toolset.h"
#include "tci_audio.h"
#include "ddc_menu.h"
#include "sem_utils.h"

#ifdef SATURN
  #include "saturnmain.h"
#endif

#ifdef __APPLE__
  #include "toolset.h"
#endif

#ifdef DUMP_TX_DATA
  long rxiqi[1000000];
  long rxiqq[1000000];
  int  rxiq_count = 0;
#endif

#define min(x,y) (x<y?x:y)

#define PI 3.1415926535897932F

#define P2_SOFT_ADC_OVF_POS_THRESHOLD  8388607
#define P2_SOFT_ADC_OVF_NEG_THRESHOLD -8388608

/*
 * A new 'action table' defines what to to
 * with a sample packet received from a DDC
 */

#define RXACTION_SKIP   0    // skip samples
#define RXACTION_NORMAL 1    // deliver 238 samples to a receiver
#define RXACTION_PS     2    // deliver 2*119 samples to PS engine
#define RXACTION_DIV    3    // take 2*119 samples, mix them, deliver to a receiver

static int rxcase[MAX_DDC];
static int rxid[MAX_DDC];

int p2_jitter_buffer_enabled = 0;
int p2_jitter_buffer_depth_ms = 20;

#define P2_JITTER_SLOT_COUNT 8192
#define P2_JITTER_SLOT_MASK  (P2_JITTER_SLOT_COUNT - 1)

typedef struct {
  mybuffer *packet;
  uint32_t sequence;
} P2_JITTER_SLOT;

typedef struct {
  GMutex mutex;
  GCond cond;
  P2_JITTER_SLOT slots[P2_JITTER_SLOT_COUNT];
  uint32_t expected_sequence;
  uint32_t resync_expected_sequence;
  gint64 first_arrival_us;
  gint64 next_release_us;
  gint64 packet_period_us;
  unsigned int queued;
  int started;
  int primed;
  int resync_expected_valid;
} P2_JITTER_STATE;

static P2_JITTER_STATE p2_jitter[MAX_DDC];
static int p2_jitter_initialized = 0;

int data_socket = -1;

static atomic_int P2running;
static atomic_int p2_initialized;
static atomic_int p2_session_started;

static void p2_report_runtime_failure(const char *message) {
  int expected = 1;
  if (atomic_compare_exchange_strong_explicit(&P2running, &expected, 0,
      memory_order_acq_rel, memory_order_acquire)) {
    g_idle_add(fatal_error, (gpointer) message);
  }
}


static struct sockaddr_in base_addr;
static int base_addr_length;

static struct sockaddr_in receiver_addr;
static int receiver_addr_length;

static struct sockaddr_in transmitter_addr;
static int transmitter_addr_length;

static struct sockaddr_in high_priority_addr;
static int high_priority_addr_length;

static struct sockaddr_in audio_addr;
static int audio_addr_length;

static struct sockaddr_in iq_addr;
static int iq_addr_length;

static struct sockaddr_in data_addr[MAX_DDC];
static int data_addr_length[MAX_DDC];

static GThread *new_protocol_thread_id;
static GThread *new_protocol_rxaudio_thread_id;
static GThread *new_protocol_txiq_thread_id;
static GThread *new_protocol_timer_thread_id;

static unsigned long high_priority_sequence = 0;
static unsigned long general_sequence = 0;
static unsigned long rx_specific_sequence = 0;
static unsigned long tx_specific_sequence = 0;
static uint32_t ddc_sequence[MAX_DDC];

static unsigned long tx_iq_sequence = 0;

static uint32_t micsamples_sequence = 0;

#ifdef __APPLE__
  static sem_t *high_priority_sem_buffer;
  static sem_t *mic_line_sem;
  static sem_t *iq_sem[MAX_DDC];
  static sem_t *txiq_sem;
  static sem_t *rxaudio_sem;
#else
  static sem_t high_priority_sem_buffer;
  static sem_t mic_line_sem;
  static sem_t iq_sem[MAX_DDC];
  static sem_t txiq_sem;
  static sem_t rxaudio_sem;
#endif

static GThread *high_priority_thread_id;
static GThread *mic_line_thread_id;
static GThread *iq_thread_id[MAX_DDC];

static unsigned long audio_sequence = 0;

// Use this to determine the source port of messages received
static struct sockaddr_in addr;
static socklen_t length = sizeof(addr);

// Use this to track whether the PA is currently enabled
static int local_pa_enable = 0;

/////////////////////////////////////////////////////////////////////////////////////////////////////////
//
// Ring buffer for outgoing samples.
// Samples going to the radio are produced in big chunks.
// The TX engine receives bunches of mic samples (e.g. 512),
// and produces bunches of TX IQ samples (2048 in this case).
// During RX, audio samples are also created in chunks although
// they are smaller, namely 1024 / (sample_rate/48).
//
// So the idea is to put all the samples that go to the radio into
// a large ring buffer (about 4k samples), and send them to the
// radio following the pace of incoming mic samples.
//
// TXIQRINGBUF must contain a multiple of 1440 bytes (240 samples).
// RXAUDIORINGBUF must contain a multiple of 256 bytes (64 samples).
//
// The ring buffers must be thread-safe.
//
/////////////////////////////////////////////////////////////////////////////////////////////////////////

#define TXIQRINGBUFLEN    97920  // (85 msec)
#define RXAUDIORINGBUFLEN 32768  // 8192 stereo samples, about 171 ms at 48 kHz

static unsigned char *RXAUDIORINGBUF = NULL;
static unsigned char *TXIQRINGBUF = NULL;

static atomic_int txiq_inptr;  // pointer updated when writing into the ring buffer
static atomic_int txiq_outptr;  // pointer updated when reading from the ring buffer
static atomic_int txiq_count;  // number of samples queued since last sem_post
static atomic_uint_fast64_t txiq_blocks_queued;
static atomic_uint_fast64_t txiq_blocks_sent;

/*
 * P2 reports TX FIFO underflow while the DUC FIFO is initially filling.
 * Arm underflow reporting only after the first clean TX status packet.
 * The report flags keep diagnostics to one line per TX phase.
 */
static int p2_tx_fifo_armed = 0;
static int p2_tx_fifo_underrun_reported = 0;
static int p2_tx_fifo_overrun_reported = 0;

static atomic_int rxaudio_inptr;  // pointer updated when writing into the ring buffer
static atomic_int rxaudio_outptr;  // pointer updated when reading from the ring buffer
static int rxaudio_count = 0;  // number of samples queued since last sem_post
static atomic_int rxaudio_drain;  // a flag for draining the RX audio buffer
static int rxaudio_flag = 0;  // 0: RX, 1: TX

static pthread_mutex_t send_rxaudio_mutex   = PTHREAD_MUTEX_INITIALIZER;

/////////////////////////////////////////////////////////////////////////////
//
// PEDESTRIAN BUFFER MANAGEMENT
//
////////////////////////////////////////////////////////////////////////////
//
// Instead of allocating and free-ing (malloc/free) the network buffers
// at a very high rate, we do it the "pedestrian" way, which may
// alleviate the system load a little.
//
// Therefore we allocate a pool of network buffers *once*, make
// them a linked list, and maintain a free list.
//
// Buffers move between the receive thread and several consumer threads.
// The free-stack transition is lock-free and contains only atomic
// pointer/state updates -- no allocation.
//
////////////////////////////////////////////////////////////////////////////

//
// number of allocated receive buffers
//
static int num_buf = 0;

#define P2_INITIAL_BUFFERS 8192
// DL1YCFs recommendation

//
/* head of buffer ownership list */
//
static mybuffer *buflist = NULL;

/*
 * Network receive-buffer ownership.
 *
 * The network receive pool is an intrusive lock-free LIFO stack:
 *
 *   - new_protocol_thread() is the only consumer/pop side
 *   - HP/MIC/IQ/jitter threads may concurrently return/push buffers
 *
 * No mutex and no allocator are used in the receive hot path.  LIFO reuse
 * also tends to keep the active working set cache-hot.
 *
 * free_next is only used while a network buffer is on this free stack.
 */
static gpointer freebuf_head = NULL;

/*
 * Protocol restart epoch.  Buffers already owned by a consumer retain their
 * old generation until that consumer releases them.  They are never forced
 * free during restart.
 */
static volatile gint buffer_generation = 1;


//
// The buffers used by new_protocol_thread
//
#define RXIQRINGBUFLEN 1024
static volatile mybuffer *iq_buffer[MAX_DDC][RXIQRINGBUFLEN];
static atomic_int iq_inptr[MAX_DDC];
static atomic_int iq_outptr[MAX_DDC];
static int iq_count[MAX_DDC] = { 0 };
static volatile gint iq_diag_peak[MAX_DDC] = { 0 };

static mybuffer *high_priority_buffer;

#define HPRIORINGBUFLEN 64
static volatile mybuffer *high_priority_ring[HPRIORINGBUFLEN];
static atomic_int high_priority_inptr;
static atomic_int high_priority_outptr;

#define MICRINGBUFLEN 128
static volatile mybuffer *mic_line_buffer[MICRINGBUFLEN];
static atomic_int mic_inptr;
static atomic_int mic_outptr;
static int mic_count = 0;

static unsigned char general_buffer[60];
static unsigned char high_priority_buffer_to_radio[1444];
static unsigned char transmit_specific_buffer[60];
static unsigned char receive_specific_buffer[1444];

static void new_protocol_trace_diversity_high_priority(int xmit,
    int rxvfo,
    int txvfo,
    int rxant,
    int txant,
    unsigned int alex0,
    unsigned int alex1,
    long long ddc0,
    long long ddc1) {
  static int last_valid = 0;
  static int last_diversity = -1;
  static int last_xmit = -1;
  static int last_rxvfo = -1;
  static int last_txvfo = -1;
  static int last_rxant = -1;
  static int last_txant = -1;
  static int last_hp4 = -1;
  static int last_oc = -1;
  static int last_att0 = -1;
  static int last_att1 = -1;
  static unsigned int last_alex0 = 0;
  static unsigned int last_alex1 = 0;
  static long long last_ddc0 = 0;
  static long long last_ddc1 = 0;
  int active_id = active_receiver != NULL ? active_receiver->id : -1;
  int hp4 = high_priority_buffer_to_radio[4];
  int oc = high_priority_buffer_to_radio[1401];
  int att1 = high_priority_buffer_to_radio[1442];
  int att0 = high_priority_buffer_to_radio[1443];
  int should_log = !last_valid ||
                   diversity_enabled != last_diversity ||
                   xmit != last_xmit ||
                   rxvfo != last_rxvfo ||
                   txvfo != last_txvfo ||
                   rxant != last_rxant ||
                   txant != last_txant ||
                   hp4 != last_hp4 ||
                   oc != last_oc ||
                   att0 != last_att0 ||
                   att1 != last_att1 ||
                   alex0 != last_alex0 ||
                   alex1 != last_alex1 ||
                   ddc0 != last_ddc0 ||
                   ddc1 != last_ddc1;
  /*
   * Keep the trace bounded during normal operation, but keep logging while
   * Diversity is active or while the previous state still was Diversity.  If
   * the hardware relay matrix chatters, this shows which P2 high-priority
   * fields are alternating.
   */
  if (should_log && (diversity_enabled || last_diversity == 1)) {
    t_print("P2 DIVTRACE HP: div=%d xmit=%d ptt=%d active=%d rxvfo=%d txvfo=%d "
            "rxant=%d txant=%d dev=%d n_adc=%d rx=%d ddc0=%lld ddc1=%lld "
            "hp4=%02X oc=%02X alex0=%08X alex1=%08X att0=%d att1=%d\n",
            diversity_enabled, xmit, radio_ptt, active_id, rxvfo, txvfo,
            rxant, txant, device, n_adc, receivers, ddc0, ddc1, hp4, oc,
            alex0, alex1, att0, att1);
  }
  last_valid = 1;
  last_diversity = diversity_enabled;
  last_xmit = xmit;
  last_rxvfo = rxvfo;
  last_txvfo = txvfo;
  last_rxant = rxant;
  last_txant = txant;
  last_hp4 = hp4;
  last_oc = oc;
  last_att0 = att0;
  last_att1 = att1;
  last_alex0 = alex0;
  last_alex1 = alex1;
  last_ddc0 = ddc0;
  last_ddc1 = ddc1;
}

static void new_protocol_trace_diversity_receive_specific(int xmit) {
  static int last_valid = 0;
  static int last_diversity = -1;
  static int last_xmit = -1;
  static unsigned char last_enable = 0;
  static unsigned char last_dither = 0;
  static unsigned char last_random = 0;
  static unsigned char last_sync = 0;
  static unsigned char last_ddc[12];
  unsigned char current_ddc[12];
  memcpy(current_ddc, &receive_specific_buffer[17], sizeof(current_ddc));
  int should_log = !last_valid ||
                   diversity_enabled != last_diversity ||
                   xmit != last_xmit ||
                   receive_specific_buffer[7] != last_enable ||
                   receive_specific_buffer[5] != last_dither ||
                   receive_specific_buffer[6] != last_random ||
                   receive_specific_buffer[1363] != last_sync ||
                   memcmp(current_ddc, last_ddc, sizeof(current_ddc)) != 0;
  if (should_log && (diversity_enabled || last_diversity == 1)) {
    t_print("P2 DIVTRACE RS: div=%d xmit=%d ptt=%d dev=%d n_adc=%d rx=%d "
            "enable=%02X dither=%02X random=%02X sync=%02X "
            "ddc0[adc=%u sr=%u bits=%u] ddc1[adc=%u sr=%u bits=%u]\n",
            diversity_enabled, xmit, radio_ptt, device, n_adc, receivers,
            receive_specific_buffer[7], receive_specific_buffer[5],
            receive_specific_buffer[6], receive_specific_buffer[1363],
            receive_specific_buffer[17],
            ((unsigned int) receive_specific_buffer[18] << 8) | receive_specific_buffer[19],
            receive_specific_buffer[22],
            receive_specific_buffer[23],
            ((unsigned int) receive_specific_buffer[24] << 8) | receive_specific_buffer[25],
            receive_specific_buffer[28]);
  }
  last_valid = 1;
  last_diversity = diversity_enabled;
  last_xmit = xmit;
  last_enable = receive_specific_buffer[7];
  last_dither = receive_specific_buffer[5];
  last_random = receive_specific_buffer[6];
  last_sync = receive_specific_buffer[1363];
  memcpy(last_ddc, current_ddc, sizeof(last_ddc));
}

static unsigned char last_oc_state = 0xFF;
static int last_oc_xmit = -1, last_oc_tune = -1;

//
// new_protocol_receive_specific and friends are not thread-safe, but called
// periodically from  timer thread *and* asynchronously from everywhere else
// therefore we need to implement a critical section for each of these functions.
// The audio buffer needs a mutex since both RX and TX threads may write to
// this one (CW side tone).
//

static pthread_mutex_t rx_spec_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t tx_spec_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t hi_prio_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t general_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t p2_send_mutex = PTHREAD_MUTEX_INITIALIZER;

static int radio_dash = 0;
static int radio_dot = 0;

static void new_protocol_high_priority(void);
static void new_protocol_general(void);
static void new_protocol_receive_specific(void);
static void new_protocol_transmit_specific(void);
static int p2_receiver_adc_assignment(int ddc, int fallback_adc);

// Keep the attenuation of ADCs not assigned to a receiver at 31 dB.
// Use the same ADC/DDC assignment as the RX-specific packet.
static void p2_receiver_attenuation(int diversity_rx, int att[2]) {
  att[0] = att[1] = 31;
  if (diversity_rx) {
    att[0] = att[1] = adc[0].attenuation & 0x1F;
    return;
  }
  for (int i = 0; i < receivers; i++) {
    int ddc = i;
    if (device == NEW_DEVICE_ANGELIA || device == NEW_DEVICE_ORION ||
        device == NEW_DEVICE_ORION2 || device == NEW_DEVICE_SATURN) {
      ddc += 2;
    }
    int adc_id = p2_receiver_adc_assignment(ddc, receiver[i]->adc);
    if (adc_id >= 0 && adc_id < 2) {
      att[adc_id] = adc[adc_id].attenuation & 0x1F;
    }
  }
}
static gpointer new_protocol_thread(gpointer data);
static gpointer new_protocol_rxaudio_thread(gpointer data);
static gpointer new_protocol_txiq_thread(gpointer data);
static gpointer new_protocol_timer_thread(gpointer data);
static gpointer high_priority_thread(gpointer data);
static gpointer mic_line_thread(gpointer data);
static gpointer iq_thread(gpointer data);
static void  process_iq_data(const unsigned char *buffer, RECEIVER *rx, int adc);
static void  process_ps_iq_data(const unsigned char *buffer);
static void process_div_iq_data(const unsigned char *buffer);
static void  process_high_priority(void);
static void  process_mic_data(const unsigned char *buffer);

//
// Allocate receive buffers.  Allocation is performed during protocol setup,
// never from the receive hot path.
//
static void allocate_my_buffers(int count) {
  int i;
  for (i = 0; i < count; i++) {
    mybuffer *bp = malloc(sizeof(mybuffer));
    if (bp == NULL) {
      t_print("NewProtocol: malloc failed while allocating receive buffers\n");
      return;
    }
    g_atomic_int_set(&bp->free, 1);
    bp->owner = MYBUFFER_OWNER_NETWORK;
    bp->generation = (uint32_t) g_atomic_int_get(&buffer_generation);
    bp->next = buflist;
    buflist = bp;
    /*
     * Allocation occurs outside the packet receive hot path.  Publish the
     * new free buffer with the same CAS push used by consumer releases so a
     * concurrent late release during protocol restart remains safe.
     */
    gpointer head;
    do {
      head = g_atomic_pointer_get(&freebuf_head);
      bp->free_next = (mybuffer *) head;
    } while (!g_atomic_pointer_compare_and_exchange(&freebuf_head, head, bp));
    num_buf++;
  }
}

static void ensure_my_buffers(int count) {
  if (num_buf < count) {
    allocate_my_buffers(count - num_buf);
    t_print("NewProtocol: receive buffers preallocated to %d\n", num_buf);
  }
}

/*
 * Return a receive buffer.
 *
 * Saturn/XDMA owns a separate pool.  Network buffers are pushed onto the
 * lock-free free stack.  The 0->1 CAS prevents duplicate insertion if a
 * release path is reached twice before the buffer is reused.
 */
static void release_my_buffer(mybuffer *bp) {
  if (bp == NULL) {
    return;
  }
#ifdef SATURN
  if (bp->owner == MYBUFFER_OWNER_SATURN) {
    saturn_release_buffer(bp);
    return;
  }
#endif
  if (!g_atomic_int_compare_and_exchange(&bp->free, 0, 1)) {
    return;
  }
  gpointer head;
  do {
    head = g_atomic_pointer_get(&freebuf_head);
    bp->free_next = (mybuffer *) head;
  } while (!g_atomic_pointer_compare_and_exchange(&freebuf_head, head, bp));
}

/*
 * Start a new protocol generation.  Do NOT mark buffers owned by consumers
 * free here: old ring entries may still reference them.  Those consumers
 * discard stale-generation packets and return the buffers normally.
 */
static void advance_my_buffer_generation(void) {
  g_atomic_int_inc(&buffer_generation);
}

/*
 * Return true only for a buffer belonging to the current protocol run.
 * A stale buffer is still owned by its consumer and must be released once.
 */
static int my_buffer_is_current(mybuffer *bp) {
  if (bp == NULL) {
    return 0;
  }
#ifdef SATURN
  if (bp->owner == MYBUFFER_OWNER_SATURN) {
    return saturn_buffer_is_current(bp);
  }
#endif
  if (g_atomic_int_get(&bp->free)) {
    return 0;
  }
  return bp->generation == (uint32_t) g_atomic_int_get(&buffer_generation);
}

/*
 * Obtain a network receive buffer in O(1) without locking.
 *
 * new_protocol_thread() is the only popper.  Multiple consumer threads may
 * push concurrently.  Since no other thread can pop the current head, the
 * single-consumer Treiber-stack pop is not exposed to an ABA removal race.
 */
static mybuffer *get_my_buffer(void) {
  mybuffer *bp;
  mybuffer *next;
  for (;;) {
    bp = (mybuffer *) g_atomic_pointer_get(&freebuf_head);
    if (bp == NULL) {
      return NULL;
    }
    next = bp->free_next;
    if (g_atomic_pointer_compare_and_exchange(&freebuf_head, bp, next)) {
      break;
    }
  }
  bp->free_next = NULL;
  g_atomic_int_set(&bp->free, 0);
  bp->generation = (uint32_t) g_atomic_int_get(&buffer_generation);
  return bp;
}

void schedule_high_priority(void) {
  if (protocol == NEW_PROTOCOL) {
    new_protocol_high_priority();
  }
}

void schedule_general(void) {
  if (protocol == NEW_PROTOCOL) {
    new_protocol_general();
  }
}

void schedule_receive_specific(void) {
  if (protocol == NEW_PROTOCOL) {
    new_protocol_receive_specific();
  }
}

void schedule_transmit_specific(void) {
  if (protocol == NEW_PROTOCOL) {
    new_protocol_transmit_specific();
  }
}


static int p2_jitter_seq_before(uint32_t a, uint32_t b) {
  return (int32_t)(a - b) < 0;
}

static uint32_t p2_jitter_packet_sequence(const mybuffer *mybuf) {
  const unsigned char *buffer = mybuf->buffer;
  return ((uint32_t)buffer[0] << 24)
         | ((uint32_t)buffer[1] << 16)
         | ((uint32_t)buffer[2] << 8)
         | (uint32_t)buffer[3];
}

static gint64 p2_jitter_packet_period_us(int ddc, const mybuffer *mybuf) {
  const unsigned char *buffer = mybuf->buffer;
  int samplesperframe = ((buffer[14] & 0xFF) << 8) | (buffer[15] & 0xFF);
  if (ddc < 0 || ddc >= MAX_DDC || samplesperframe <= 0) {
    return 0;
  }
  /*
   * Use the DDC rate actually programmed into Receive Specific.
   * This is authoritative for the incoming P2 stream.  The RECEIVER
   * sample-rate state can temporarily differ from the rate already
   * active in the FPGA, which would make the jitter pacer run at the
   * wrong speed.
   */
  int rate_khz = ((receive_specific_buffer[18 + (ddc * 6)] & 0xFF) << 8)
                 | (receive_specific_buffer[19 + (ddc * 6)] & 0xFF);
  int sample_rate = rate_khz * 1000;
  if (sample_rate <= 0) {
    return 0;
  }
  int paced_samples = samplesperframe;
  if (rxcase[ddc] == RXACTION_DIV) {
    paced_samples /= 2;
  }
  gint64 period_us = ((gint64)paced_samples * G_USEC_PER_SEC + (sample_rate / 2)) / sample_rate;
  return period_us > 0 ? period_us : 1;
}

static int p2_jitter_should_buffer(int ddc) {
  if (!g_atomic_int_get(&p2_jitter_buffer_enabled) || ddc < 0 || ddc >= MAX_DDC) {
    return 0;
  }
  return rxcase[ddc] == RXACTION_NORMAL || rxcase[ddc] == RXACTION_DIV;
}

static void p2_jitter_reset_locked(P2_JITTER_STATE *state) {
  for (int i = 0; i < P2_JITTER_SLOT_COUNT; i++) {
    if (state->slots[i].packet != NULL) {
      release_my_buffer(state->slots[i].packet);
      state->slots[i].packet = NULL;
    }
    state->slots[i].sequence = 0;
  }
  state->expected_sequence = 0;
  state->resync_expected_sequence = 0;
  state->first_arrival_us = 0;
  state->next_release_us = 0;
  state->packet_period_us = 0;
  state->queued = 0;
  state->started = 0;
  state->primed = 0;
  state->resync_expected_valid = 0;
}

static void p2_jitter_reset_all(void) {
  if (!p2_jitter_initialized) {
    return;
  }
  for (int ddc = 0; ddc < MAX_DDC; ddc++) {
    P2_JITTER_STATE *state = &p2_jitter[ddc];
    g_mutex_lock(&state->mutex);
    p2_jitter_reset_locked(state);
    g_cond_broadcast(&state->cond);
    g_mutex_unlock(&state->mutex);
  }
}

void new_protocol_set_jitter_buffer(int enabled, int depth_ms) {
  enabled = enabled ? 1 : 0;
  if (depth_ms < P2_JITTER_MIN_MS) {
    depth_ms = P2_JITTER_MIN_MS;
  } else if (depth_ms > P2_JITTER_MAX_MS) {
    depth_ms = P2_JITTER_MAX_MS;
  }
  if (g_atomic_int_get(&p2_jitter_buffer_enabled) == enabled &&
      g_atomic_int_get(&p2_jitter_buffer_depth_ms) == depth_ms) {
    return;
  }
  g_atomic_int_set(&p2_jitter_buffer_enabled, enabled);
  g_atomic_int_set(&p2_jitter_buffer_depth_ms, depth_ms);
  p2_jitter_reset_all();
  l_print("P2 jitter buffer: %s depth=%d ms\n",
          enabled ? "ON" : "OFF",
          depth_ms);
}

int new_protocol_get_buffer_diag(int ddc, P2_BUFFER_DIAG *diag) {
  if (diag == NULL || ddc < 0 || ddc >= MAX_DDC) {
    return 0;
  }
  memset(diag, 0, sizeof(*diag));
  diag->active = rxcase[ddc] != RXACTION_SKIP;
  diag->jitter_enabled = g_atomic_int_get(&p2_jitter_buffer_enabled)
                         && p2_jitter_should_buffer(ddc);
  diag->jitter_capacity = P2_JITTER_SLOT_COUNT;
  diag->jitter_target_ms = (double)g_atomic_int_get(&p2_jitter_buffer_depth_ms);
  diag->rxiq_capacity = RXIQRINGBUFLEN;
  /*
   * This is diagnostics only. Never block a P2 producer/consumer just to
   * paint the monitor: if the jitter mutex is busy, leave this sample at zero
   * and pick it up on the next 250 ms refresh.
   */
  P2_JITTER_STATE *state = &p2_jitter[ddc];
  if (p2_jitter_initialized && g_mutex_trylock(&state->mutex)) {
    diag->jitter_queued = state->queued;
    if (state->packet_period_us > 0) {
      diag->jitter_ms = ((double)state->queued * (double)state->packet_period_us) / 1000.0;
    }
    g_mutex_unlock(&state->mutex);
  }
  int inpt = atomic_load_explicit(&iq_inptr[ddc], memory_order_acquire);
  int outpt = atomic_load_explicit(&iq_outptr[ddc], memory_order_acquire);
  int queued = inpt - outpt;
  if (queued < 0) {
    queued += RXIQRINGBUFLEN;
  }
  diag->rxiq_queued = (unsigned int)queued;
  gint peak;
  do {
    peak = g_atomic_int_get(&iq_diag_peak[ddc]);
  } while (!g_atomic_int_compare_and_exchange(&iq_diag_peak[ddc], peak, queued));
  if (peak < queued) {
    peak = queued;
  }
  diag->rxiq_peak = (unsigned int)peak;
  return 1;
}


static int p2_jitter_enqueue(int ddc, mybuffer *mybuf) {
  if (!p2_jitter_should_buffer(ddc)) {
    return 0;
  }
  gint64 period_us = p2_jitter_packet_period_us(ddc, mybuf);
  if (period_us <= 0) {
    return 0;
  }
  P2_JITTER_STATE *state = &p2_jitter[ddc];
  uint32_t sequence = p2_jitter_packet_sequence(mybuf);
  gint64 now_us = g_get_monotonic_time();
  g_mutex_lock(&state->mutex);
  if (!g_atomic_int_get(&p2_jitter_buffer_enabled) || !p2_jitter_should_buffer(ddc)) {
    g_mutex_unlock(&state->mutex);
    return 0;
  }
  if (state->packet_period_us != 0 && state->packet_period_us != period_us) {
    p2_jitter_reset_locked(state);
  }
  state->packet_period_us = period_us;
  if (!state->started) {
    state->started = 1;
    if (state->resync_expected_valid) {
      int32_t delta = (int32_t)(sequence - state->resync_expected_sequence);
      if (delta < 0) {
        // Old/reordered packet from before the underflow: keep the resync anchor.
        state->started = 0;
        release_my_buffer(mybuf);
        g_mutex_unlock(&state->mutex);
        return 1;
      }
      if (delta > 0) {
        sequence_error_add(state->resync_expected_sequence, sequence);
      }
      state->resync_expected_valid = 0;
    }
    state->expected_sequence = sequence;
    state->first_arrival_us = now_us;
    state->next_release_us = 0;
  } else if (!state->primed && p2_jitter_seq_before(sequence, state->expected_sequence)) {
    state->expected_sequence = sequence;
  } else if (state->primed && p2_jitter_seq_before(sequence, state->expected_sequence)) {
    release_my_buffer(mybuf);
    g_mutex_unlock(&state->mutex);
    return 1;
  }
  unsigned int slot_index = sequence & P2_JITTER_SLOT_MASK;
  P2_JITTER_SLOT *slot = &state->slots[slot_index];
  if (slot->packet != NULL) {
    if (slot->sequence == sequence) {
      // Duplicate packet.
      release_my_buffer(mybuf);
      g_mutex_unlock(&state->mutex);
      return 1;
    }
    // The configured queue should never span a full slot table. If it does,
    // discard the stale occupant rather than corrupting sequence order.
    release_my_buffer(slot->packet);
    slot->packet = NULL;
    if (state->queued > 0) {
      state->queued--;
    }
  }
  slot->packet = mybuf;
  slot->sequence = sequence;
  state->queued++;
  g_cond_signal(&state->cond);
  g_mutex_unlock(&state->mutex);
  return 1;
}

static gpointer p2_jitter_thread(gpointer data) {
  int ddc = GPOINTER_TO_INT(data);
  P2_JITTER_STATE *state = &p2_jitter[ddc];
  while (1) {
    mybuffer *release_packet = NULL;
    g_mutex_lock(&state->mutex);
    while (!state->started || !g_atomic_int_get(&p2_jitter_buffer_enabled) ||
           !atomic_load_explicit(&P2running, memory_order_acquire)) {
      g_cond_wait(&state->cond, &state->mutex);
    }
    gint64 now_us = g_get_monotonic_time();
    if (!state->primed) {
      int depth_ms = g_atomic_int_get(&p2_jitter_buffer_depth_ms);
      gint64 prime_deadline = state->first_arrival_us + ((gint64)depth_ms * 1000);
      if (now_us < prime_deadline) {
        g_cond_wait_until(&state->cond, &state->mutex, prime_deadline);
        g_mutex_unlock(&state->mutex);
        continue;
      }
      state->primed = 1;
      state->next_release_us = prime_deadline;
    }
    if (state->packet_period_us <= 0) {
      p2_jitter_reset_locked(state);
      g_mutex_unlock(&state->mutex);
      continue;
    }
    now_us = g_get_monotonic_time();
    if (now_us < state->next_release_us) {
      g_cond_wait_until(&state->cond, &state->mutex, state->next_release_us);
      g_mutex_unlock(&state->mutex);
      continue;
    }
    /*
     * A completely drained jitter queue means the configured network
     * reserve has been exhausted.  Do not keep advancing expected_sequence
     * into the future while no packets are available.  Preserve the next
     * expected sequence as a resync anchor, then stop the pacer.  The first
     * packet that arrives after the outage can then account for any confirmed
     * missing sequence range before establishing a fresh sequence/time origin.
     * The normal priming path above will rebuild the configured depth before
     * output resumes.  No packet slots need clearing here because queued == 0.
     */
    if (state->queued == 0) {
      l_print("P2 jitter underflow: ddc=%d reserve exhausted, pausing for resync\n", ddc);
      state->resync_expected_sequence = state->expected_sequence;
      state->resync_expected_valid = 1;
      state->started = 0;
      state->primed = 0;
      state->first_arrival_us = 0;
      state->next_release_us = 0;
      state->packet_period_us = 0;
      g_mutex_unlock(&state->mutex);
      continue;
    }
    unsigned int slot_index = state->expected_sequence & P2_JITTER_SLOT_MASK;
    P2_JITTER_SLOT *slot = &state->slots[slot_index];
    if (slot->packet != NULL && slot->sequence == state->expected_sequence) {
      release_packet = slot->packet;
      slot->packet = NULL;
      if (state->queued > 0) {
        state->queued--;
      }
    } else {
      /*
       * The reorder window has expired for this sequence number.  Unlike a
       * socket-ingress gap, this is now a confirmed missing IQ datagram.
       * Latency trimming below deliberately does not use this path.
       */
      sequence_error_add(state->expected_sequence, state->expected_sequence + 1);
    }
    state->expected_sequence++;
    /*
     * Keep output pacing strictly at the nominal DDC rate.  If a network
     * catch-up burst accumulates substantially more latency than configured,
     * trim the oldest queued IQ packets in one controlled step instead of
     * feeding WDSP faster than real time.
     *
     * Trigger above 150% of the configured depth and trim back to 110%.
     * This deliberately trades one RX discontinuity for bounded latency and
     * prevents excess network backlog from being shifted into the audio ring.
     */
    int depth_ms = g_atomic_int_get(&p2_jitter_buffer_depth_ms);
    double target_packets = ((double)depth_ms * 1000.0)
                            / (double)state->packet_period_us;
    unsigned int trim_trigger = (unsigned int)(target_packets * 1.50);
    unsigned int trim_target = (unsigned int)(target_packets * 1.10);
    if (trim_trigger < 1) {
      trim_trigger = 1;
    }
    if (trim_target < 1) {
      trim_target = 1;
    }
    if (state->queued > trim_trigger) {
      unsigned int before = state->queued;
      unsigned int dropped = 0;
      while (state->queued > trim_target) {
        unsigned int trim_index = state->expected_sequence & P2_JITTER_SLOT_MASK;
        P2_JITTER_SLOT *trim_slot = &state->slots[trim_index];
        if (trim_slot->packet != NULL && trim_slot->sequence == state->expected_sequence) {
          release_my_buffer(trim_slot->packet);
          trim_slot->packet = NULL;
          state->queued--;
          dropped++;
        }
        state->expected_sequence++;
      }
      l_print("P2 jitter latency trim: ddc=%d queued=%u->%u dropped=%u target=%.1f\n",
              ddc, before, state->queued, dropped, target_packets);
    }
    state->next_release_us += state->packet_period_us;
    g_mutex_unlock(&state->mutex);
    if (release_packet != NULL) {
      saturn_post_iq_data(ddc, release_packet);
    }
  }
  return NULL;
}

void update_action_table(void) {
  int old_rxcase[MAX_DDC];
  memcpy(old_rxcase, rxcase, sizeof(old_rxcase));
  //
  // Depending on the values of mox, puresignal, and diversity,
  // determine the actions to be taken when a DDC packet arrives
  //
  int flag = 0;
  int xmit = radio_is_transmitting() | radio_ptt; // store such that it cannot change while building the flag
  int newdev = (device == NEW_DEVICE_ANGELIA  || device == NEW_DEVICE_ORION ||
                device == NEW_DEVICE_ORION2 || device == NEW_DEVICE_SATURN);
  if (duplex && xmit) { flag += 10000; }
  if (newdev) { flag += 1000; }
  if (xmit) { flag += 100; }
  if (transmitter->puresignal && xmit) { flag += 10; }
  if (diversity_enabled && !xmit) { flag += 1; }
  // Note that the PureSignal and DUPLEX flags are only set in the TX cases, since they
  // make no difference upon RXing
  // Note further, we do not use the diversity mixer upon transmitting.
  //
  // Therefore, the following 12 values for flag are possible:
  // flag=     0
  // flag=     1
  // flag=   100
  // flag=   110
  // flag=  1000
  // flag=  1001
  // flag=  1100
  // flag=  1110
  // flag= 10100
  // flag= 10110
  // flag= 11100
  // flag= 11110
  //
  // Set up rxcase and rxid for each of the 12 cases
  // note that rxid[i] can be left unspecified if rxcase[i] == RXACTION_SKIP
  //
  rxcase[0] = RXACTION_SKIP;
  rxcase[1] = RXACTION_SKIP;
  rxcase[2] = RXACTION_SKIP;
  rxcase[3] = RXACTION_SKIP;
  switch (flag) {
  case       0:                                                       // HERMES, RX, no DIVERSITY
  case   10100:                                                       // HERMES, TX, no PureSignal, DUPLEX
    rxid[0] = 0;
    rxcase[0] = RXACTION_NORMAL;
    if (receivers > 1) {
      rxid[1] = 1;
      rxcase[1] = RXACTION_NORMAL;
    }
    break;
  case     1:                                                         // never occurs since HERMES has only 1 ADC
  case  1001:                                                         // ORION, RX, DIVERSITY
    rxid[0] = 0;
    rxcase[0] = RXACTION_DIV;
    break;
  case  100:                                                          // HERMES or ORION, TX, no PureSignal, no DUPLEX
  case 1100:
    // just skip samples
    break;
  case  110:                                                          // HERMES or ORION, TX, PureSignal, no DUPLEX
  case 1110:
  case 10110:                                                         // HERMES, TX, DUPLEX, PS: duplex is ignored
    rxcase[0] = RXACTION_PS;
    break;
  case 11110:                                                         // ORION, TX, PureSignal, DUPLEX
    rxcase[0] = RXACTION_PS;
    __attribute__((fallthrough));
  case 1000:                                                          // ORION, RX, no DIVERSITY
  case 11100:                                                         // ORION, TX, no PureSignal, DUPLEX
    rxid[2] = 0;
    rxcase[2] = RXACTION_NORMAL;
    if (receivers > 1) {
      rxid[3] = 1;
      rxcase[3] = RXACTION_NORMAL;
    }
    break;
  default:
    t_print("ACTION TABLE: case not handled: %d\n", flag);
    break;
  }
  if (p2_jitter_initialized) {
    for (int ddc = 0; ddc < MAX_DDC; ddc++) {
      if (old_rxcase[ddc] != rxcase[ddc]) {
        P2_JITTER_STATE *state = &p2_jitter[ddc];
        g_mutex_lock(&state->mutex);
        p2_jitter_reset_locked(state);
        g_cond_broadcast(&state->cond);
        g_mutex_unlock(&state->mutex);
      }
    }
  }
}

static gboolean p2_diversity_brick3_mode_active(int xmit) {
  return diversity_enabled && !xmit &&
         diversity_brick3_mode &&
         protocol == NEW_PROTOCOL &&
         device == NEW_DEVICE_ANGELIA;
}

static void p2_write_ddc_frequency_word(unsigned char *buffer, int ddc, long long frequency) {
  unsigned long phase = (unsigned long)(((double) frequency) * 34.952533333333333333333333333333);
  buffer[ 9 + (ddc * 4)] = (phase >> 24) & 0xFF;
  buffer[10 + (ddc * 4)] = (phase >> 16) & 0xFF;
  buffer[11 + (ddc * 4)] = (phase >>  8) & 0xFF;
  buffer[12 + (ddc * 4)] = (phase) & 0xFF;
}

static void p2_write_ddc_receive_specific(unsigned char *buffer, int ddc, int adc, int sample_rate) {
  buffer[17 + (ddc * 6)] = adc;
  buffer[18 + (ddc * 6)] = ((sample_rate / 1000) >> 8) & 0xFF;
  buffer[19 + (ddc * 6)] = ((sample_rate / 1000)) & 0xFF;
  buffer[22 + (ddc * 6)] = 24;
}

static void p2_prime_route(void) {
#ifdef __APPLE__
  int s;
  struct sockaddr_in a;
  char dummy = 0;
  unsigned int ifindex = if_nametoindex(radio->info.network.interface_name);
  s = socket(AF_INET, SOCK_DGRAM, 0);
  if (s < 0) {
    return;
  }
  if (ifindex > 0) {
    (void) setsockopt(s, IPPROTO_IP, IP_BOUND_IF, &ifindex, sizeof(ifindex));
  }
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_addr = radio->info.network.address.sin_addr;
  // a.sin_port = htons(GENERAL_REGISTERS_FROM_HOST_PORT);
  /*
   * Prime the macOS route/ARP path without sending a malformed packet to
   * any P2 control port. Some firmware may not tolerate short packets on
   * the General registers port.
   */
  a.sin_port = htons(9);
  (void) sendto(s, &dummy, sizeof(dummy), 0, (struct sockaddr *) &a, sizeof(a));
  close(s);
#endif
}

static int p2_route_retry_errno(int err) {
  return err == EHOSTDOWN || err == EHOSTUNREACH || err == ENETDOWN || err == ENETUNREACH;
}

static ssize_t p2_serialized_sendto(int fd, const void *buf, size_t len, int flags,
                                    const struct sockaddr *addr, socklen_t addrlen) {
  ssize_t rc;
  int saved_errno;
  pthread_mutex_lock(&p2_send_mutex);
  rc = sendto(fd, buf, len, flags, addr, addrlen);
  saved_errno = errno;
  pthread_mutex_unlock(&p2_send_mutex);
  errno = saved_errno;
  return rc;
}

static ssize_t p2_sendto_route_retry(int fd, const void *buf, size_t len, int flags,
                                     const struct sockaddr *addr, socklen_t addrlen,
                                     const char *tag) {
  ssize_t rc = p2_serialized_sendto(fd, buf, len, flags, addr, addrlen);
  if (rc >= 0 || !p2_route_retry_errno(errno)) {
    return rc;
  }
  int first_err = errno;
  t_print("%s: first sendto failed errno=%d (%s), retry route/sendto\n",
          tag, first_err, strerror(first_err));
  for (int attempt = 0; attempt < 3; attempt++) {
    p2_prime_route();
    usleep(50000);
    rc = p2_serialized_sendto(fd, buf, len, flags, addr, addrlen);
    if (rc >= 0) {
      t_print("%s: sendto recovered after route retry %d\n",
              tag, attempt + 1);
      return rc;
    }
    if (!p2_route_retry_errno(errno)) {
      return rc;
    }
  }
  errno = first_err;
  return -1;
}

void new_protocol_init(void) {
  int i;
  atomic_store_explicit(&p2_initialized, 0, memory_order_relaxed);
  atomic_store_explicit(&p2_session_started, 0, memory_order_relaxed);
  //
  // This function initializes the P2 engine and does everything that
  // is only done once. Actions needed for a normal P2 restart are
  // then done in new_protocol_menu_start()
  //
  //
  // These are allocated once and forever
  //
  if (TXIQRINGBUF != NULL) {
    t_print("%s: WARNING: TXIQRINGBUF non-NULL\n", __func__);
    g_free(TXIQRINGBUF);
  }
  if (RXAUDIORINGBUF != NULL) {
    t_print("%s: WARNING: RXAUDIO_RINGGBUF non-NULL\n", __func__);
    g_free(RXAUDIORINGBUF);
  }
  TXIQRINGBUF = g_new(unsigned char, TXIQRINGBUFLEN);
  RXAUDIORINGBUF = g_new(unsigned char, RXAUDIORINGBUFLEN);
  if (transmitter->local_microphone) {
    if (audio_open_input() != 0) {
      t_print("audio_open_input failed\n");
      transmitter->local_microphone = 0;
    }
  }
  //
  // Initialize semaphores for the never-finishing threads
  // (HighPrio, Mic, rxIQ) and spawn these threads.
  //
#ifdef __APPLE__
  high_priority_sem_buffer = apple_sem(0);
  if (!high_priority_sem_buffer) {
    t_print("%s: apple_sem(high_priority) failed\n", __func__);
    return;
  }
  mic_line_sem = apple_sem(0);
  if (!mic_line_sem) {
    t_print("%s: apple_sem(mic) failed\n", __func__);
    sem_close(high_priority_sem_buffer);
    return;
  }
  for (i = 0; i < MAX_DDC; i++) {
    iq_sem[i] = apple_sem(0);
    if (!iq_sem[i]) {
      t_print("%s: apple_sem(iq[%d]) failed\n", __func__, i);
      while (--i >= 0) {
        sem_close(iq_sem[i]);
      }
      sem_close(mic_line_sem);
      sem_close(high_priority_sem_buffer);
      return;
    }
  }
#else
  if (sem_init(&high_priority_sem_buffer, 0, 0) != 0) {
    t_perror("new_protocol_init: sem_init(high_priority)");
    return;
  }
  if (sem_init(&mic_line_sem, 0, 0) != 0) {
    t_perror("new_protocol_init: sem_init(mic)");
    sem_destroy(&high_priority_sem_buffer);
    return;
  }
  for (i = 0; i < MAX_DDC; i++) {
    if (sem_init(&iq_sem[i], 0, 0) != 0) {
      t_perror("new_protocol_init: sem_init(iq)");
      while (--i >= 0) {
        sem_destroy(&iq_sem[i]);
      }
      sem_destroy(&mic_line_sem);
      sem_destroy(&high_priority_sem_buffer);
      return;
    }
  }
#endif
  //
  // Setup communication (this is also done *once*)
  // In XDMA mode, just call saturn_init(), in network mode, establish
  // data socket and port addresses.
  // Some QoS stuff included here, and the buffer length for incoming UDP packets
  //
  if (have_saturn_xdma) {
#ifdef SATURN
    saturn_init();
#endif
  } else {
    data_socket = socket(PF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (data_socket < 0) {
      t_perror("Could not create data socket:");
      g_idle_add(fatal_error, "P2: could not create data socket");
#ifdef __APPLE__
      for (int j = 0; j < MAX_DDC; j++) { sem_close(iq_sem[j]); }
      sem_close(mic_line_sem);
      sem_close(high_priority_sem_buffer);
#else
      for (int j = 0; j < MAX_DDC; j++) { sem_destroy(&iq_sem[j]); }
      sem_destroy(&mic_line_sem);
      sem_destroy(&high_priority_sem_buffer);
#endif
      return;
    }
    int optval = 1;
    socklen_t optlen = sizeof(optval);
    setsockopt(data_socket, SOL_SOCKET, SO_REUSEADDR, &optval, optlen);
    setsockopt(data_socket, SOL_SOCKET, SO_REUSEPORT, &optval, optlen);
    //
    // We need a receive buffer with a decent size, to be able to
    // store several incoming packets if they arrive in a burst.
    // My personal feeling is to let the kernel decide, but other
    // program explicitly specify the buffer sizes. What I  do here
    // is to query the buffer sizes after they have been set.
    // Note in the UDP case one normally does not need a large
    // send buffer because data is sent immediately.
    //
    // UDP RaspPi default values: RCVBUF: 0x34000, SNDBUF: 0x34000
    //            we set them to: RCVBUF: 0x40000, SNDBUF: 0x10000
    // then getsockopt() returns: RCVBUF: 0x68000, SNDBUF: 0x20000
    //
    // UDP MacOS  default values: RCVBUF: 0xC01D0, SNDBUF: 0x02400
    //            we set them to: RCVBUF: 0x40000, SNDBUF: 0x10000
    // then getsockopt() returns: RCVBUF: 0x40000, SNDBUF: 0x10000
    //
    int requested_rcvbuf;
    if (nw_settings.is_wired) {
      requested_rcvbuf = 0x80000;
    } else {
      requested_rcvbuf = 0x400000;
    }
    optval = requested_rcvbuf;
    if (setsockopt(data_socket, SOL_SOCKET, SO_RCVBUF, &optval, optlen) < 0) {
      t_perror("data_socket: set SO_RCVBUF");
    }
    if (nw_settings.is_wired) {
      optval = 0x10000;
    } else {
      optval = 0x20000;
    }
    if (setsockopt(data_socket, SOL_SOCKET, SO_SNDBUF, &optval, optlen) < 0) {
      t_perror("data_socket: set SO_SNDBUF");
    }
    optlen = sizeof(optval);
    if (getsockopt(data_socket, SOL_SOCKET, SO_RCVBUF, &optval, &optlen) < 0) {
      t_perror("data_socket: get SO_RCVBUF");
    } else {
      if (optlen == sizeof(optval)) {
        t_print("UDP Socket RCV buf requested=%d actual=%d\n",
                requested_rcvbuf, optval);
      }
    }
    optlen = sizeof(optval);
    if (getsockopt(data_socket, SOL_SOCKET, SO_SNDBUF, &optval, &optlen) < 0) {
      t_perror("data_socket: get SO_SNDBUF");
    } else {
      if (optlen == sizeof(optval)) { t_print("UDP Socket SND buf size=%d\n", optval); }
    }
    optlen = sizeof(optval);
#ifdef IPTOS_DSCP_EF
    optval = IPTOS_DSCP_EF;
#else
    //
    // On MacOS, IPTOS_DSCP_EF is not defined since the header files
    // reflect the 1999 standard. Hopefully, these bits (0xB8) are
    // directly written to the IP header
    //
    optval = 0xB8;
#endif
    if (setsockopt(data_socket, IPPROTO_IP, IP_TOS, &optval, optlen) < 0) {
      t_perror("data_socket: IP_TOS");
    }
#ifdef __APPLE__
    {
      unsigned int ifindex = if_nametoindex(radio->info.network.interface_name);
      if (ifindex > 0) {
        if (setsockopt(data_socket, IPPROTO_IP, IP_BOUND_IF, &ifindex, sizeof(ifindex)) < 0) {
          t_perror("data_socket: IP_BOUND_IF");
        } else {
          t_print("new_protocol_init: data_socket %d bound to ifname=%s ifindex=%u\n",
                  data_socket, radio->info.network.interface_name, ifindex);
        }
      } else {
        t_print("new_protocol_init: if_nametoindex(%s) failed\n", radio->info.network.interface_name);
      }
    }
#endif
    // bind to the interface
    if (bind(data_socket, (struct sockaddr *) &radio->info.network.interface_address,
             radio->info.network.interface_length) < 0) {
      t_perror("bind socket failed for data_socket:");
      g_idle_add(fatal_error, "Bind failed for data socket");
      close(data_socket);
      data_socket = -1;
#ifdef __APPLE__
      for (int j = 0; j < MAX_DDC; j++) { sem_close(iq_sem[j]); }
      sem_close(mic_line_sem);
      sem_close(high_priority_sem_buffer);
#else
      for (int j = 0; j < MAX_DDC; j++) { sem_destroy(&iq_sem[j]); }
      sem_destroy(&mic_line_sem);
      sem_destroy(&high_priority_sem_buffer);
#endif
      return;
    }
    {
      struct sockaddr_in local;
      socklen_t local_len = sizeof(local);
      if (getsockname(data_socket, (struct sockaddr *) &local, &local_len) == 0) {
        t_print("new_protocol_init: data_socket real local %s:%d\n",
                inet_ntoa(local.sin_addr),
                ntohs(local.sin_port));
      } else {
        t_perror("new_protocol_init: getsockname data_socket");
      }
    }
    {
      struct timeval rcv_timeout;
      rcv_timeout.tv_sec = 0;
      rcv_timeout.tv_usec = 100000;  // 100 ms
      if (setsockopt(data_socket, SOL_SOCKET, SO_RCVTIMEO, &rcv_timeout, sizeof(rcv_timeout)) < 0) {
        t_perror("data_socket: SO_RCVTIMEO");
      }
    }
    t_print("new_protocol_init: data_socket %d bound to interface %s:%d\n", data_socket,
            inet_ntoa(radio->info.network.interface_address.sin_addr), ntohs(radio->info.network.interface_address.sin_port));
    t_print("new_protocol_init: radio address %s:%d interface_length=%d address_length=%d\n",
            inet_ntoa(radio->info.network.address.sin_addr),
            ntohs(radio->info.network.address.sin_port),
            radio->info.network.interface_length,
            radio->info.network.address_length);
    memcpy(&base_addr, &radio->info.network.address, radio->info.network.address_length);
    base_addr_length = radio->info.network.address_length;
    base_addr.sin_port = htons(GENERAL_REGISTERS_FROM_HOST_PORT);
    //t_print("base_addr=%s\n",inet_ntoa(radio->info.network.address.sin_addr));
    memcpy(&receiver_addr, &radio->info.network.address, radio->info.network.address_length);
    receiver_addr_length = radio->info.network.address_length;
    receiver_addr.sin_port = htons(RECEIVER_SPECIFIC_REGISTERS_FROM_HOST_PORT);
    //t_print("receive_addr=%s\n",inet_ntoa(radio->info.network.address.sin_addr));
    memcpy(&transmitter_addr, &radio->info.network.address, radio->info.network.address_length);
    transmitter_addr_length = radio->info.network.address_length;
    transmitter_addr.sin_port = htons(TRANSMITTER_SPECIFIC_REGISTERS_FROM_HOST_PORT);
    //t_print("transmit_addr=%s\n",inet_ntoa(radio->info.network.address.sin_addr));
    memcpy(&high_priority_addr, &radio->info.network.address, radio->info.network.address_length);
    high_priority_addr_length = radio->info.network.address_length;
    high_priority_addr.sin_port = htons(HIGH_PRIORITY_FROM_HOST_PORT);
    //t_print("high_priority_addr=%s\n",inet_ntoa(radio->info.network.address.sin_addr));
    //t_print("new_protocol_thread: high_priority_addr setup for port %d\n",HIGH_PRIORITY_FROM_HOST_PORT);
    memcpy(&audio_addr, &radio->info.network.address, radio->info.network.address_length);
    audio_addr_length = radio->info.network.address_length;
    audio_addr.sin_port = htons(AUDIO_FROM_HOST_PORT);
    //t_print("audio_addr=%s\n",inet_ntoa(radio->info.network.address.sin_addr));
    memcpy(&iq_addr, &radio->info.network.address, radio->info.network.address_length);
    iq_addr_length = radio->info.network.address_length;
    iq_addr.sin_port = htons(TX_IQ_FROM_HOST_PORT);
    //t_print("iq_addr=%s\n",inet_ntoa(radio->info.network.address.sin_addr));
    for (i = 0; i < MAX_DDC; i++) {
      memcpy(&data_addr[i], &radio->info.network.address, radio->info.network.address_length);
      data_addr_length[i] = radio->info.network.address_length;
      data_addr[i].sin_port = htons(RX_IQ_TO_HOST_PORT_0 + i);
    }
  }
  high_priority_thread_id = g_thread_new("P2 HP", high_priority_thread, NULL);
  mic_line_thread_id = g_thread_new("P2 MIC", mic_line_thread, NULL);
  for (i = 0; i < MAX_DDC; i++) {
    char text[16];
    snprintf(text, 16, "P2 DDC%d", i);
    iq_thread_id[i] = g_thread_new(text, iq_thread, GINT_TO_POINTER(i));
    g_mutex_init(&p2_jitter[i].mutex);
    g_cond_init(&p2_jitter[i].cond);
    p2_jitter_reset_locked(&p2_jitter[i]);
    snprintf(text, 16, "P2 JIT%d", i);
    g_thread_new(text, p2_jitter_thread, GINT_TO_POINTER(i));
  }
  p2_jitter_initialized = 1;
  //
  // This does all the work which has to be done both at startup and upon each restart.
  // At this point the persistent P2 engine is fully initialized.
  //
  atomic_store_explicit(&p2_initialized, 1, memory_order_release);
  new_protocol_menu_start();
}

static void new_protocol_general(void) {
  const BAND *band;
  int rc;
  pthread_mutex_lock(&general_mutex);
  int txvfo = vfo_get_tx_vfo();
  band = band_get_band(vfo[txvfo].band);
  memset(general_buffer, 0, sizeof(general_buffer));
  general_buffer[0] = (general_sequence >> 24) & 0xFF;
  general_buffer[1] = (general_sequence >> 16) & 0xFF;
  general_buffer[2] = (general_sequence >>  8) & 0xFF;
  general_buffer[3] = (general_sequence) & 0xFF;
  // use defaults apart from
  general_buffer[37] = 0x08; //  phase word (not frequency)
  general_buffer[38] = 0x01; //  enable hardware timer
  if (!pa_enabled || band->disablePA) {
    local_pa_enable = 0;
    general_buffer[58] = 0x00;
  } else {
    local_pa_enable = 1;
    general_buffer[58] = 0x01; // enable PA
  }
  // t_print("new_protocol_general: PA Enable=%02X\n",general_buffer[58]);
  if (filter_board == APOLLO) {
    general_buffer[58] |= 0x02; // enable APOLLO tuner
  }
  if (filter_board == ALEX) {
    if (device == NEW_DEVICE_ORION2 || device == NEW_DEVICE_SATURN) {
      general_buffer[59] = 0x03; // enable Alex 0 and 1
    } else {
      general_buffer[59] = 0x01; // enable Alex 0
    }
  }
  //t_print("Alex Enable=%02X\n",general_buffer[59]);
  //t_print("new_protocol_general: %s:%d\n",inet_ntoa(base_addr.sin_addr),ntohs(base_addr.sin_port));
  if (have_saturn_xdma) {
#ifdef SATURN
    saturn_handle_general_packet(false, general_buffer);
#endif
  } else {
    if ((rc = p2_sendto_route_retry(data_socket, general_buffer, sizeof(general_buffer), 0,
                                    (struct sockaddr *) &base_addr,
                                    base_addr_length, __func__)) < 0) {
      int err = errno;
      t_print("%s: sendto general failed: fd=%d errno=%d (%s) dst=%s:%d len=%ld addrlen=%d\n",
              __func__, data_socket, err, strerror(err),
              inet_ntoa(base_addr.sin_addr), ntohs(base_addr.sin_port),
              (long) sizeof(general_buffer), base_addr_length);
      p2_report_runtime_failure("GP send failed (Network down?)");
      pthread_mutex_unlock(&general_mutex);
      return;
    }
    if (rc != sizeof(general_buffer)) {
      t_print("sendto socket for general: %d rather than %ld\n", rc, (long) sizeof(general_buffer));
#ifdef __DVL__
    } else {
      t_print("%s: sendto general OK rc=%d dst=%s:%d\n",
              __func__,
              rc,
              inet_ntoa(base_addr.sin_addr), ntohs(base_addr.sin_port));
#endif
    }
  }
  general_sequence++;
  pthread_mutex_unlock(&general_mutex);
}


static long long new_protocol_tci_afsk_tx_offset(int xmit, int txmode) {
  if (!xmit || active_receiver == NULL) {
    return 0LL;
  }
  /*
   * Native RTTY bypasses TCI audio, but it must use exactly the same DIGL/DIGU
   * RF reference shift as the proven AFSK path.  Therefore the offset remains
   * active while atomic_load_explicit(&CAT_rtty_is_active, memory_order_acquire) even though tci_audio_tx_enabled() is false.
   */
  if (!atomic_load_explicit(&CAT_rtty_is_active, memory_order_acquire) && !tci_audio_tx_enabled()) {
    return 0LL;
  }
  switch (txmode) {
  case modeDIGL:
    return (long long) active_receiver->digi_offset_l;
  case modeDIGU:
    return - (long long) active_receiver->digi_offset_u;
  default:
    return 0LL;
  }
}

static void new_protocol_high_priority(void) {
  int rxant, txant;
  long long DDCfrequency[2];  // DDC frequencies of the radio
  long long DUCfrequency;     // DUC frequency of the radio
  long long txfreq;           // frequency used for out-of-band detection
  long long duc_txfreq;       // frequency used for the TX carrier/DUC
  long long HPFfreq;          // frequency determining the HPF filters
  long long LPFfreq;          // frequency determining the LPF filters
  long long BPFfreq;          // frequency determining the BPF filters
  unsigned long phase;
  if ((data_socket == -1 && !have_saturn_xdma) || active_receiver == NULL) {
    return;
  }
  pthread_mutex_lock(&hi_prio_mutex);
  memset(high_priority_buffer_to_radio, 0, sizeof(high_priority_buffer_to_radio));
  //
  // If deskHPSDR is not (yet) transmitting, but a PTT signal came from the
  // radio, set HighPrio data accoring to the TX state as early as possible.
  // To this end, radio_is_transmitting() is ORed with radio_ptt.
  //
  int xmit     = radio_is_transmitting() | radio_ptt;
  int txvfo    = vfo_get_tx_vfo();    // VFO governing the TX frequency
  int rxvfo    = active_receiver->id; // id of the active receiver
  int othervfo = 1 - rxvfo;           // id of the "other" receiver (only valid if receivers > 1)
  int txmode   = vfo_get_tx_mode();
  /*
   * In Diversity receive mode the RF/display context is RX1.  RX2 is only
   * the auxiliary ADC monitor path.  Do not let an active RX2 focus select
   * RX2 band-dependent outputs or filter decisions while the radio is tuned
   * as a synchronized ADC0/ADC1 Diversity pair on RX1.
   */
  if (diversity_enabled && !xmit) {
    rxvfo = 0;
    othervfo = 1;
  }
  const BAND *txband = band_get_band(vfo[txvfo].band);
  const BAND *rxband = band_get_band(vfo[rxvfo].band);
  high_priority_buffer_to_radio[0] = (high_priority_sequence >> 24) & 0xFF;
  high_priority_buffer_to_radio[1] = (high_priority_sequence >> 16) & 0xFF;
  high_priority_buffer_to_radio[2] = (high_priority_sequence >>  8) & 0xFF;
  high_priority_buffer_to_radio[3] = (high_priority_sequence) & 0xFF;
  high_priority_buffer_to_radio[4] = atomic_load_explicit(&P2running, memory_order_acquire);
  if (xmit) {
    if (txmode == modeCWU || txmode == modeCWL) {
      //
      // For "internal" CW, we should not set
      // the MOX bit, everything is done in the FPGA.
      //
      // However, if we are doing CAT CW, MIDI CW or tuning/TwoTone,
      // we must put the SDR into TX mode. The same applies if the
      // radio reports a PTT signal, since only then we can use
      // a foot-switch to extend the TX time in a rag-chew QSO
      //
      if (tune || atomic_load_explicit(&CAT_cw_is_active, memory_order_acquire)
          || atomic_load_explicit(&MIDI_cw_is_active, memory_order_acquire)
          || !cw_keyer_internal
          || transmitter->twotone
          || transmitter->noise
          || radio_ptt) {
        high_priority_buffer_to_radio[4] |= 0x02;
      }
    } else {
      // not doing CW? always set MOX if transmitting
      high_priority_buffer_to_radio[4] |= 0x02;
    }
  }
  //
  //  Set DDC frequencies for RX1 and RX2
  //
  for (int id = 0; id < 2; id++) {
    // DDCfrequency[id] = vfo[id].frequency - vfo[id].lo;
    // if (vfo[id].rit_enabled) {
    //  DDCfrequency[id] += vfo[id].rit;
    // }
    DDCfrequency[id] = vfo[id].frequency + rx_get_mode_dc_offset(id);
    if (vfo[id].mode == modeCWU) {
      DDCfrequency[id] -= (long long) cw_keyer_sidetone_frequency;
    } else if (vfo[id].mode == modeCWL) {
      DDCfrequency[id] += (long long) cw_keyer_sidetone_frequency;
    }
    // DDCfrequency[id] += frequency_calibration -  vfo[id].lo;
    DDCfrequency[id] = apply_ppm_ll(DDCfrequency[id] - vfo[id].lo);
  }
  if (diversity_enabled && !xmit) {
    /*
     * All RX-side RF/filter decisions must see the same tuned frequency in
     * Diversity.  The actual DDC0/DDC1 frequency words are also written as
     * RX1 below, but keeping DDCfrequency[1] in sync prevents later filter
     * code from accidentally using VFO-B while Diversity is active.
     */
    DDCfrequency[1] = DDCfrequency[0];
  }
  // CW mode from the Host; disabled since deskhpsdr does not use this CW option.
  high_priority_buffer_to_radio[5] = 0x00;
  if (diversity_enabled && !xmit) {
    //
    // Use frequency of first receiver for both Diversity DDCs.
    // This is overridden later if we do PureSignal TX.
    //
    p2_write_ddc_frequency_word(high_priority_buffer_to_radio, 0, DDCfrequency[0]);
    p2_write_ddc_frequency_word(high_priority_buffer_to_radio, 1, DDCfrequency[0]);
    if (p2_diversity_brick3_mode_active(xmit)) {
      /*
       * Brick3 / Angelia compatibility:
       * Diversity uses DDC0/DDC1, but the Brick3 STM32 also receives the
       * RX2-frequency context from the FPGA.  Keep the normal Angelia
       * DDC2/DDC3 frequency slots valid and mirrored to RX1 while Diversity
       * is active, so the STM32 does not lose its RX2/DDC context.
       */
      p2_write_ddc_frequency_word(high_priority_buffer_to_radio, 2, DDCfrequency[0]);
      p2_write_ddc_frequency_word(high_priority_buffer_to_radio, 3, DDCfrequency[0]);
    }
  } else {
    //
    // Set frequencies for all receivers
    //
    // note that for HERMES, receiver[i] is associated with DDC(i) but beyond
    // (that is, ANGELIA, ORION, ORION2, SATURN) receiver[i] is associated with DDC(i+2)
    int ddc = 0;
    if (device == NEW_DEVICE_ANGELIA  || device == NEW_DEVICE_ORION ||
        device == NEW_DEVICE_ORION2 || device == NEW_DEVICE_SATURN) { ddc = 2; }
    phase = (unsigned long)(((double) DDCfrequency[0]) * 34.952533333333333333333333333333);
    high_priority_buffer_to_radio[ 9 + (ddc * 4)] = (phase >> 24) & 0xFF;
    high_priority_buffer_to_radio[10 + (ddc * 4)] = (phase >> 16) & 0xFF;
    high_priority_buffer_to_radio[11 + (ddc * 4)] = (phase >>  8) & 0xFF;
    high_priority_buffer_to_radio[12 + (ddc * 4)] = (phase) & 0xFF;
    if (receivers > 1) {
      phase = (unsigned long)(((double) DDCfrequency[1]) * 34.952533333333333333333333333333);
      high_priority_buffer_to_radio[13 + (ddc * 4)] = (phase >> 24) & 0xFF;
      high_priority_buffer_to_radio[14 + (ddc * 4)] = (phase >> 16) & 0xFF;
      high_priority_buffer_to_radio[15 + (ddc * 4)] = (phase >>  8) & 0xFF;
      high_priority_buffer_to_radio[16 + (ddc * 4)] = (phase) & 0xFF;
    }
    if (p2_angelia_ddc0_map && device == NEW_DEVICE_ANGELIA && !xmit && !diversity_enabled) {
      /*
       * Brick3 / ANAN-100D compatibility:
       * in normal RX, keep the existing Angelia DDC2/DDC3 mapping, but
       * mirror the RX frequency words into DDC0/DDC1 for STM32 band tracking.
       * Do not override the Diversity DDC0/DDC1 case or the PureSignal TX case.
       */
      phase = (unsigned long)(((double) DDCfrequency[0]) * 34.952533333333333333333333333333);
      high_priority_buffer_to_radio[ 9] = (phase >> 24) & 0xFF;
      high_priority_buffer_to_radio[10] = (phase >> 16) & 0xFF;
      high_priority_buffer_to_radio[11] = (phase >>  8) & 0xFF;
      high_priority_buffer_to_radio[12] = (phase) & 0xFF;
      phase = (unsigned long)(((double)(receivers > 1 ? DDCfrequency[1] : DDCfrequency[0]))
                              * 34.952533333333333333333333333333);
      high_priority_buffer_to_radio[13] = (phase >> 24) & 0xFF;
      high_priority_buffer_to_radio[14] = (phase >> 16) & 0xFF;
      high_priority_buffer_to_radio[15] = (phase >>  8) & 0xFF;
      high_priority_buffer_to_radio[16] = (phase) & 0xFF;
    }
  }
  //
  //  Set DUC frequency.
  //  txfreq is the "on the air" frequency for out-of-band checking
  //
  txfreq = vfo[txvfo].ctun ? vfo[txvfo].ctun_frequency : vfo[txvfo].frequency;
  if (vfo[txvfo].xit_enabled) {
    txfreq += vfo[txvfo].xit;
  }
  duc_txfreq = txfreq + new_protocol_tci_afsk_tx_offset(xmit, txmode);
  // DUCfrequency = duc_txfreq - vfo[txvfo].lo + frequency_calibration;
  DUCfrequency = apply_ppm_ll(duc_txfreq - vfo[txvfo].lo);
  phase = (unsigned long)(((double) DUCfrequency) * 34.952533333333333333333333333333);
  if (xmit && transmitter->puresignal) {
    //
    // Set DDC0 and DDC1 (synchronized) to the transmit frequency
    //
    high_priority_buffer_to_radio[ 9] = (phase >> 24) & 0xFF;
    high_priority_buffer_to_radio[10] = (phase >> 16) & 0xFF;
    high_priority_buffer_to_radio[11] = (phase >>  8) & 0xFF;
    high_priority_buffer_to_radio[12] = (phase) & 0xFF;
    high_priority_buffer_to_radio[13] = (phase >> 24) & 0xFF;
    high_priority_buffer_to_radio[14] = (phase >> 16) & 0xFF;
    high_priority_buffer_to_radio[15] = (phase >>  8) & 0xFF;
    high_priority_buffer_to_radio[16] = (phase) & 0xFF;
  } else if (xmit && device == NEW_DEVICE_HERMES && brick_ddc0_fix) {
    //
    // Brick P2 requires the DDC0 frequency context to follow the TX/DUC
    // frequency during transmit, even when PureSignal is disabled.  Without
    // this, cross-band operation with RX2 as the TX VFO can produce no RF.
    // DDC0 remains disabled here; only its frequency word is updated.
    //
    p2_write_ddc_frequency_word(high_priority_buffer_to_radio, 0, DUCfrequency);
  }
  //
  // DUC frequency and drive level
  //
  high_priority_buffer_to_radio[329] = (phase >> 24) & 0xFF;
  high_priority_buffer_to_radio[330] = (phase >> 16) & 0xFF;
  high_priority_buffer_to_radio[331] = (phase >>  8) & 0xFF;
  high_priority_buffer_to_radio[332] = (phase) & 0xFF;
  int power = 0;
  //
  // Fast "out-of-band" check. If out-of-band, set TX drive to zero.
  // This already happens during RX and is effective if the
  // radio firmware makes a RX->TX transition (e.g. because a
  // Morse key has been hit).
  //
  if ((txfreq >= txband->frequencyMin && txfreq <= txband->frequencyMax) || tx_out_of_band_allowed) {
    power = transmitter->drive_level;
  }
  high_priority_buffer_to_radio[345] = power & 0xFF;
  //
  // RigCtl CAT port
  //
  if (rigctl_tcp_running()) {
    high_priority_buffer_to_radio[1398] = (rigctl_tcp_port >> 8) & 0xFF;
    high_priority_buffer_to_radio[1399] = (rigctl_tcp_port) & 0xFF;
  } else {
    high_priority_buffer_to_radio[1398] = 0;
    high_priority_buffer_to_radio[1399] = 0;
  }
  //
  // band specific OpenCollector outputs
  //
  if (xmit) {
    high_priority_buffer_to_radio[1401] = txband->OCtx << 1;
    if (tune) {
      if (OCmemory_tune_time != 0) {
        struct timeval te;
        gettimeofday(&te, NULL);
        long long now = te.tv_sec * 1000LL + te.tv_usec / 1000;
        if (tune_timeout > now) {
          high_priority_buffer_to_radio[1401] |= OCtune << 1;
        }
      } else {
        high_priority_buffer_to_radio[1401] |= OCtune << 1;
      }
    }
  } else {
    high_priority_buffer_to_radio[1401] = rxband->OCrx << 1;
  }
  //
  // OC monitor: shows the OpenCollector state deskHPSDR sends to the radio.
  // This is NOT a hardware readback. It logs the P2 high-priority byte only.
  //
  if (high_priority_buffer_to_radio[1401] != last_oc_state ||
      xmit != last_oc_xmit ||
      tune != last_oc_tune) {
    unsigned char oc = high_priority_buffer_to_radio[1401] >> 1;
    last_oc_state = high_priority_buffer_to_radio[1401];
    last_oc_xmit = xmit;
    last_oc_tune = tune;
    t_print("%s: OC send state=0x%02X pins=%d%d%d%d%d%d%d raw1401=0x%02X xmit=%d tune=%d band_rx=%s band_tx=%s\n",
            __func__, oc,
            !!(oc & 0x01), !!(oc & 0x02), !!(oc & 0x04), !!(oc & 0x08),
            !!(oc & 0x10), !!(oc & 0x20), !!(oc & 0x40),
            high_priority_buffer_to_radio[1401], xmit, tune, rxband->title, txband->title);
  }
  //
  // Orion2/G2 XVTR relay and audio disable
  //
  if (device == NEW_DEVICE_ORION2 || device == NEW_DEVICE_SATURN) {
    if (receiver[0]->alex_antenna == 5) {
      //
      //                  route TXout to XvtrOut out when using XVTR input
      //                  (this is the condition also implemented in old_protocol)
      //                  Note: the firmware does a logical AND with the T/R bit
      //                  such that upon RX, Xvtr port is input, and on TX, Xvrt port
      //                  is output if the XVTR_OUT bit is set.
      //
      high_priority_buffer_to_radio[1400] |= ANAN7000_HIPRIO1400_XVTR_OUT;
    }
    if (mute_spkr_amp) {
      //
      // Mute the amplifier of the built-in speakers
      //
      high_priority_buffer_to_radio[1400] |= ANAN7000_HIPRIO1400_SPKR_MUTE;
    }
  }
  //
  //  ALEX bits. Note the "Jan 2023 protocol update":
  //  - the upper 16 bits of alex0 reflect the upper 16
  //    bits of alex1 for the "TX case". So if transmitting,
  //    these are the same, but if receiving, these bits
  //    have the state they would have during transmit.
  //    This applies to
  //    ALEX_TX_ANTENNA_1
  //    ALEX_TX_ANTENNA_2
  //    ALEX_TX_ANTENNA_3
  //    ALEX_30_20_LPF
  //    ALEX_60_40_LPF
  //    ALEX_80_LPF
  //    ALEX_160_LPF
  //    ALEX_6_BYPASS_LPF
  //    ALEX_12_10_LPF
  //    ALEX_17_15_LPF
  //    ALEX_TX_RELAY
  //    ALEX_PS_BIT
  //
  unsigned long alex0 = 0x00000000;
  unsigned long alex1 = 0x00000000;
  if (have_alex_att) {
    //
    // ANAN7000/8000 and SATURN do not have ALEX attenuators.
    //
    switch (receiver[0]->alex_attenuation) {
    case 0:
      alex0 |= ALEX_ATTENUATION_0dB;
      break;
    case 1:
      alex0 |= ALEX_ATTENUATION_10dB;
      break;
    case 2:
      alex0 |= ALEX_ATTENUATION_20dB;
      break;
    case 3:
      alex0 |= ALEX_ATTENUATION_30dB;
      break;
    }
  }
  //
  // T/R relay and PS bit
  //
  //
  //    Do not switch TR relay to "TX" if PA is disabled.
  //    This is necessary because the "PA enable flag" in the GeneralPacket
  //    had no effect in the Orion-II firmware up to 2.1.18
  //    (meanwhile it works: thanks to Rick N1GP)
  //    But we have to keep this "safety belt" for some time.
  //
  local_pa_enable = 0;
  if (!txband->disablePA  && pa_enabled) {
    local_pa_enable = 1;
    if (xmit) { alex0 |= ALEX_TX_RELAY; }
    alex1 |= ALEX_TX_RELAY;
  }
  if (transmitter->puresignal) {
    if (xmit) {alex0 |= ALEX_PS_BIT; }
    alex1 |= ALEX_PS_BIT;
  }
  //
  // Set RX filters
  //
  switch (device) {
  case NEW_DEVICE_G2E:
    // G2E has a single ADC and uses the ANAN-7000 style RX BPF bank.
    BPFfreq = DDCfrequency[rxvfo];
    if (adc0_filter_bypass) {
      BPFfreq = 0LL;
    }
    if (BPFfreq < 1500000LL) {
      alex0 |= ALEX_ANAN7000_RX_BYPASS_BPF;
    } else if (BPFfreq < 2100000LL) {
      alex0 |= ALEX_ANAN7000_RX_160_BPF;
    } else if (BPFfreq < 5500000LL) {
      alex0 |= ALEX_ANAN7000_RX_80_60_BPF;
    } else if (BPFfreq < 11000000LL) {
      alex0 |= ALEX_ANAN7000_RX_40_30_BPF;
    } else if (BPFfreq < 22000000LL) {
      alex0 |= ALEX_ANAN7000_RX_20_15_BPF;
    } else if (BPFfreq < 35000000LL) {
      alex0 |= ALEX_ANAN7000_RX_12_10_BPF;
    } else {
      alex0 |= ALEX_ANAN7000_RX_6_PRE_BPF;
    }
    break;
  case NEW_DEVICE_SATURN:
  case NEW_DEVICE_ORION2:
    //
    // We have band-pass RX filters for ADC0 and ADC1. So if two
    // receivers use the same ADC, the active one determines the
    // bandpass frequency.
    //
    //
    // ADC0 band pass
    //
    // Default to the active receiver frequency.  Zero is the BPF bypass
    // sentinel and must only be selected by an explicit filter bypass.
    BPFfreq = DDCfrequency[rxvfo];
    if (receivers > 1) {
      if (receiver[othervfo]->adc == 0) {
        BPFfreq = DDCfrequency[othervfo];   // Take frequency of non-active receiver
      }
    }
    if (receiver[rxvfo]->adc == 0) {
      BPFfreq = DDCfrequency[rxvfo];       // Take (overwrite with) frequency of active receiver
    }
    if (diversity_enabled && !xmit) {
      BPFfreq = DDCfrequency[0];
    }
    if (adc0_filter_bypass) {
      BPFfreq = 0LL;
    }
    if (BPFfreq < 1500000LL) {
      alex0 |= ALEX_ANAN7000_RX_BYPASS_BPF;
    } else if (BPFfreq < 2100000LL) {
      alex0 |= ALEX_ANAN7000_RX_160_BPF;
    } else if (BPFfreq < 5500000LL) {
      alex0 |= ALEX_ANAN7000_RX_80_60_BPF;
    } else if (BPFfreq < 11000000LL) {
      alex0 |= ALEX_ANAN7000_RX_40_30_BPF;
    } else if (BPFfreq < 22000000LL) {
      alex0 |= ALEX_ANAN7000_RX_20_15_BPF;
    } else if (BPFfreq < 35000000LL) {
      alex0 |= ALEX_ANAN7000_RX_12_10_BPF;
    } else {
      alex0 |= ALEX_ANAN7000_RX_6_PRE_BPF;
    }
    //
    // ADC1 band pass
    //
    // Default to the active receiver frequency.  Zero is the BPF bypass
    // sentinel and must only be selected by an explicit filter bypass.
    BPFfreq = DDCfrequency[rxvfo];
    if (receivers > 1) {
      if (receiver[othervfo]->adc == 1) {
        BPFfreq = DDCfrequency[othervfo];   // Take frequency of non-active receiver
      }
    }
    if (receiver[rxvfo]->adc == 1) {
      BPFfreq = DDCfrequency[rxvfo];       // Take (overwrite with) frequency of active receiver
    }
    if (diversity_enabled && !xmit) {
      BPFfreq = DDCfrequency[0];
    }
    if (adc1_filter_bypass) {
      BPFfreq = 0LL;
    }
    if (BPFfreq < 1500000LL) {
      alex1 |= ALEX_ANAN7000_RX_BYPASS_BPF;
    } else if (BPFfreq < 2100000LL) {
      alex1 |= ALEX_ANAN7000_RX_160_BPF;
    } else if (BPFfreq < 5500000LL) {
      alex1 |= ALEX_ANAN7000_RX_80_60_BPF;
    } else if (BPFfreq < 11000000LL) {
      alex1 |= ALEX_ANAN7000_RX_40_30_BPF;
    } else if (BPFfreq < 22000000LL) {
      alex1 |= ALEX_ANAN7000_RX_20_15_BPF;
    } else if (BPFfreq < 35000000LL) {
      alex1 |= ALEX_ANAN7000_RX_12_10_BPF;
    } else {
      alex1 |= ALEX_ANAN7000_RX_6_PRE_BPF;
    }
    //
    // The main purpose of RX2 is DIVERSITY. Therefore,
    // ground RX2 upon TX *always*. This needs to be
    // re-considered if RX2 should be used for PS feedback.
    //
    if (xmit) {
      alex1 |= ALEX1_ANAN7000_RX_GNDonTX;
    }
    break;
  default:
    //
    //      Old (ANAN-100/200) high-pass filters
    //      If both RX are active and use ADC0,
    //      HPF filter settings depend on MIN(rx1freq,rx2freq)
    //
    HPFfreq = 0LL;
    if (receiver[0]->adc == 0) {
      HPFfreq = DDCfrequency[0];
    }
    if (receivers > 1) {
      if (receiver[1]->adc == 0 && DDCfrequency[1] < DDCfrequency[0]) {
        HPFfreq = DDCfrequency[1];
      }
    }
    // Bypass HPFs if using EXT1 for PureSignal feedback!
    if (xmit && transmitter->puresignal && receiver[PS_RX_FEEDBACK]->alex_antenna == 6) { HPFfreq = 0LL; }
    if (adc0_filter_bypass) {
      HPFfreq = 0LL;
    }
    if (HPFfreq < 1800000LL) {
      alex0 |= ALEX_BYPASS_HPF;
    } else if (HPFfreq < 6500000LL) {
      alex0 |= ALEX_1_5MHZ_HPF;
    } else if (HPFfreq < 9500000LL) {
      alex0 |= ALEX_6_5MHZ_HPF;
    } else if (HPFfreq < 13000000LL) {
      alex0 |= ALEX_9_5MHZ_HPF;
    } else if (HPFfreq < 20000000LL) {
      alex0 |= ALEX_13MHZ_HPF;
    } else if (HPFfreq < 50000000LL) {
      alex0 |= ALEX_20MHZ_HPF;
    } else {
      alex0 |= ALEX_6M_PREAMP;
    }
    break;
  }
  //
  //   Pre-Orion2 boards: If using Ant1/2/3, the RX signal goes through the TX low-pass
  //                      filters. Therefore we must set these according to the ADC0
  //                      (receive) frequency while RXing, according  to the Max
  //                      of rx1freq and rx2freq. If TXing, the TX freq governs the LPF
  //                      in either case.
  //
  LPFfreq = DUCfrequency;
  if (!xmit && (device != NEW_DEVICE_ORION2 && device != NEW_DEVICE_SATURN && device != NEW_DEVICE_G2E)
      && receiver[0]->alex_antenna < 3) {
    LPFfreq = 40000000LL;  // disable the LPF
    if (receiver[0]->adc == 0) {
      LPFfreq = DDCfrequency[0];
    }
    if (receivers > 1) {
      if (receiver[1]->adc == 0 && DDCfrequency[1] > DDCfrequency[0]) {
        LPFfreq = DDCfrequency[1];
      }
    }
    if (adc0_filter_bypass) {
      LPFfreq = 40000000LL;   // disable LPF
    }
  }
  if (LPFfreq > 35600000LL) {
    alex0 |= ALEX_6_BYPASS_LPF;
  } else if (LPFfreq > 24000000LL) {
    alex0 |= ALEX_12_10_LPF;
  } else if (LPFfreq > 16500000LL) {
    alex0 |= ALEX_17_15_LPF;
  } else if (LPFfreq > 8000000LL) {
    alex0 |= ALEX_30_20_LPF;
  } else if (LPFfreq > 5000000LL) {
    alex0 |= ALEX_60_40_LPF;
  } else if (LPFfreq > 2500000LL) {
    alex0 |= ALEX_80_LPF;
  } else {
    alex0 |= ALEX_160_LPF;
  }
  //
  // Set LPF in alex1 word according to DUC frequency
  //
  if (DUCfrequency > 35600000LL) {
    alex1 |= ALEX_6_BYPASS_LPF;
  } else if (DUCfrequency > 24000000LL) {
    alex1 |= ALEX_12_10_LPF;
  } else if (DUCfrequency > 16500000LL) {
    alex1 |= ALEX_17_15_LPF;
  } else if (DUCfrequency > 8000000LL) {
    alex1 |= ALEX_30_20_LPF;
  } else if (DUCfrequency > 5000000LL) {
    alex1 |= ALEX_60_40_LPF;
  } else if (DUCfrequency > 2500000LL) {
    alex1 |= ALEX_80_LPF;
  } else {
    alex1 |= ALEX_160_LPF;
  }
  //
  //  Set bits that route Ext1/Ext2/XVRTin to the RX
  //
  //  If transmitting with PureSignal, we must use the alex_antenna
  //  settings of the PS_RX_FEEDBACK receiver
  //
  //  ANAN-7000 routes signals differently (these bits have no function on ANAN-80000)
  //            and uses ALEX0(14) to connnect Ext/XvrtIn to the RX.
  //
  rxant = receiver[0]->alex_antenna;                      // 0,1,2  or 3,4,5
  if (xmit && transmitter->puresignal) {
    rxant = receiver[PS_RX_FEEDBACK]->alex_antenna;     // 0, 6, or 7
  }
  if (device == NEW_DEVICE_ORION2 || device == NEW_DEVICE_SATURN || device == NEW_DEVICE_G2E) {
    rxant += 100;
  } else if (new_pa_board) {
    // New-PA setting invalid on ANAN-7000,8000
    rxant += 1000;
  }
  //
  // There are several combination which do not exist (no jacket present)
  // or which do not work (using EXT1-on-TX with ANAN-7000).
  // In these cases, fall back to a "reasonable" case (e.g. use EXT1 if
  // there is no EXT2).
  // As a result, the "New PA board" setting is overriden for PureSignal
  // feedback: EXT1 assumes old PA board and ByPass assumes new PA board.
  //
  switch (rxant) {
  case 3:           // EXT1 with old pa board
  case 6:           // EXT1-on-TX: assume old pa board
  case 1006:
    alex0 |= ALEX_RX_ANTENNA_EXT1 | ALEX_RX_ANTENNA_BYPASS;
    break;
  case 4:           // EXT2 with old pa board
    alex0 |= ALEX_RX_ANTENNA_EXT2 | ALEX_RX_ANTENNA_BYPASS;
    break;
  case 5:           // XVTR with old pa board
    alex0 |= ALEX_RX_ANTENNA_XVTR | ALEX_RX_ANTENNA_BYPASS;
    break;
  case 104:         // EXT2 with ANAN-7000: does not exist, use EXT1
  case 103:         // EXT1 with ANAN-7000
    alex0 |= ALEX_RX_ANTENNA_EXT1 | ALEX0_ANAN7000_RX_SELECT;
    break;
  case 105:         // XVTR with ANAN-7000
    alex0 |= ALEX_RX_ANTENNA_XVTR | ALEX0_ANAN7000_RX_SELECT;
    break;
  case 106:         // EXT1-on-TX with ANAN-7000: does not exist, use ByPass
  case 107:         // Bypass-on-TX with ANAN-7000
    alex0 |= ALEX_RX_ANTENNA_BYPASS;
    break;
  case 1003:        // EXT1 with new PA board
    alex0 |= ALEX_RX_ANTENNA_EXT1;
    break;
  case 1004:        // EXT2 with new PA board
    alex0 |= ALEX_RX_ANTENNA_EXT2;
    break;
  case 1005:        // XVRT with new PA board
    alex0 |= ALEX_RX_ANTENNA_XVTR;
    break;
  case 7:           // Bypass-on-TX: assume new PA board
  case 1007:
    alex0 |= ALEX_RX_ANTENNA_BYPASS;
    break;
  }
  //
  //  Now we set the bits for Ant1/2/3 (RX and TX may be different).
  //  If receiving, let alex0 reflect the ANT1/2/3 setting for RX
  //  and alex1 that for TX. If transmitting, both reflect TX.
  //
  txant = transmitter->alex_antenna;
  // ASSUMPTION: receiver[0] is associated with the first ADC
  rxant = receiver[0]->alex_antenna;
  //
  // PARANOIA:
  // TX antenna outside allowed range: this cannot happen.
  // But we want to make *absolutely* sure that one of ANT1/2/2
  // is actually switched. So in the "impossible" case of an
  // illegal value for transmitter->alex_antenna, set it to ANT1.
  //
  if (txant < 0 || txant > 2) {
    t_print("WARNING: illegal TX antenna chosen, using ANT1\n");
    transmitter->alex_antenna = 0;
    txant = 0;
  }
  //
  // If *not* using ANT1,2,3 for RX: we can reduce "relay chatter"
  // and leave the ANT1/2/2 setting in the TX state. If transmitting,
  // use TX setting for alex0 anyway.
  //
  if (rxant > 2 || xmit) { rxant = txant; }
  switch (rxant) {
  case 0:  // ANT 1
    alex0 |= ALEX_TX_ANTENNA_1;
    break;
  case 1:  // ANT 2
    alex0 |= ALEX_TX_ANTENNA_2;
    break;
  case 2:  // ANT 3
    alex0 |= ALEX_TX_ANTENNA_3;
    break;
  }
  switch (txant) {
  case 0:  // ANT 1
    alex1 |= ALEX_TX_ANTENNA_1;
    break;
  case 1:  // ANT 2
    alex1 |= ALEX_TX_ANTENNA_2;
    break;
  case 2:  // ANT 3
    alex1 |= ALEX_TX_ANTENNA_3;
    break;
  }
  high_priority_buffer_to_radio[1432] = (alex0 >> 24) & 0xFF;
  high_priority_buffer_to_radio[1433] = (alex0 >> 16) & 0xFF;
  high_priority_buffer_to_radio[1434] = (alex0 >>  8) & 0xFF;
  high_priority_buffer_to_radio[1435] = (alex0) & 0xFF;
  //t_print("ALEX0 bits:  %02X %02X %02X %02X\n",high_priority_buffer_to_radio[1432],high_priority_buffer_to_radio[1433],high_priority_buffer_to_radio[1434],high_priority_buffer_to_radio[1435]);
  high_priority_buffer_to_radio[1428] = (alex1 >> 24) & 0xFF;
  high_priority_buffer_to_radio[1429] = (alex1 >> 16) & 0xFF;
  high_priority_buffer_to_radio[1430] = (alex1 >>  8) & 0xFF;
  high_priority_buffer_to_radio[1431] = (alex1) & 0xFF;
  //t_print("ALEX1 bits:  %02X %02X %02X %02X\n",high_priority_buffer_to_radio[1428],high_priority_buffer_to_radio[1429],high_priority_buffer_to_radio[1430],high_priority_buffer_to_radio[1431]);
  //
  // ADC step attenuator of ADC0 and ADC1
  //
  int rx_att[2];
  p2_receiver_attenuation(diversity_enabled && !xmit, rx_att);
  high_priority_buffer_to_radio[1443] = rx_att[0];
  high_priority_buffer_to_radio[1442] = rx_att[1];
  //
  //  Upon transmitting with PA enabled, set the attenuators to maximum attenuation
  //  Exception: use value of transmitter->attenuation if transmitting with PURESIGNAL.
  //
  //  NOTE: this has no effect according to the latest protocol definition, where
  //        bytes 58 and 59 of the TXspecific packet determine the attenuator settings
  //        during transmit (the code below is essentially duplicated there)
  //         BUT, there might be old firmware around that does not fully implement this.
  //
  if (xmit && local_pa_enable) {
    high_priority_buffer_to_radio[1442] = 31;
    high_priority_buffer_to_radio[1443] = 31;
  }
  if (xmit && (transmitter->puresignal || (duplex && transmitter->twotone))) {
    // Same ADC0 feedback path as in the TX-specific packet.
    high_priority_buffer_to_radio[1443] = transmitter->attenuation & 0x1F;
  }
  new_protocol_trace_diversity_high_priority(xmit, rxvfo, txvfo, rxant, txant, alex0, alex1,
      DDCfrequency[0], DDCfrequency[1]);
  //
  // Send the HighPrio buffer to the radio
  //
  //t_print("new_protocol_high_priority: %s:%d\n",inet_ntoa(high_priority_addr.sin_addr),ntohs(high_priority_addr.sin_port));
  if (have_saturn_xdma) {
#ifdef SATURN
    saturn_handle_high_priority(false, high_priority_buffer_to_radio);
#endif
  } else {
    int rc;
    if ((rc = p2_sendto_route_retry(data_socket, high_priority_buffer_to_radio, sizeof(high_priority_buffer_to_radio), 0,
                                    (struct sockaddr *) &high_priority_addr, high_priority_addr_length, __func__)) < 0) {
      int err = errno;
      t_print("%s: sendto high_priority failed: fd=%d errno=%d (%s) dst=%s:%d len=%ld addrlen=%d\n",
              __func__, data_socket, err, strerror(err),
              inet_ntoa(high_priority_addr.sin_addr), ntohs(high_priority_addr.sin_port),
              (long) sizeof(high_priority_buffer_to_radio), high_priority_addr_length);
      p2_report_runtime_failure("HP send failed (Network down?)");
      pthread_mutex_unlock(&hi_prio_mutex);
      return;
    } else if (rc != sizeof(high_priority_buffer_to_radio)) {
      t_print("sendto socket for high_priority: %d rather than %ld\n", rc, (long) sizeof(high_priority_buffer_to_radio));
#ifdef __DVL__
    } else {
      t_print("%s: sendto high_priority OK rc=%d dst=%s:%d\n",
              __func__,
              rc,
              inet_ntoa(high_priority_addr.sin_addr), ntohs(high_priority_addr.sin_port));
#endif
    }
  }
  high_priority_sequence++;
  update_action_table();
  pthread_mutex_unlock(&hi_prio_mutex);
}

static void new_protocol_transmit_specific(void) {
  pthread_mutex_lock(&tx_spec_mutex);
  int txmode = vfo_get_tx_mode();
  memset(transmit_specific_buffer, 0, sizeof(transmit_specific_buffer));
  transmit_specific_buffer[0] = (tx_specific_sequence >> 24) & 0xFF;
  transmit_specific_buffer[1] = (tx_specific_sequence >> 16) & 0xFF;
  transmit_specific_buffer[2] = (tx_specific_sequence >>  8) & 0xFF;
  transmit_specific_buffer[3] = (tx_specific_sequence) & 0xFF;
  transmit_specific_buffer[4] = 1; // 1 DAC
  transmit_specific_buffer[5] = 0; //  default no CW
  if ((txmode == modeCWU || txmode == modeCWL) && cw_keyer_internal
      && !atomic_load_explicit(&CAT_cw_is_active, memory_order_acquire)
      && !atomic_load_explicit(&MIDI_cw_is_active, memory_order_acquire)
      && !tune
      && !transmitter->twotone
      && !transmitter->noise) {
    //
    // Set this byte only if in CW, and if using "CW handled in radio"
    //
    transmit_specific_buffer[5] |= 0x02;
    if (cw_keys_reversed) {
      transmit_specific_buffer[5] |= 0x04;
    }
    if (cw_keyer_mode == KEYER_MODE_A) {
      transmit_specific_buffer[5] |= 0x08;
    }
    if (cw_keyer_mode == KEYER_MODE_B) {
      transmit_specific_buffer[5] |= 0x28;
    }
    if (cw_keyer_sidetone_volume != 0) {
      transmit_specific_buffer[5] |= 0x10;
    }
    if (cw_keyer_spacing) {
      transmit_specific_buffer[5] |= 0x40;
    }
    if (cw_breakin) {
      transmit_specific_buffer[5] |= 0x80;
    }
  }
  //
  // This is a quirk working around a bug in the
  // FPGA iambic keyer
  //
  uint8_t rfdelay = cw_keyer_ptt_delay;
  uint8_t rfmax = 900 / cw_keyer_speed;
  if (rfdelay > rfmax) { rfdelay = rfmax; }
  transmit_specific_buffer[ 6] = cw_keyer_sidetone_volume & 0x7F;
  transmit_specific_buffer[ 7] = (cw_keyer_sidetone_frequency >> 8) & 0xFF;
  transmit_specific_buffer[ 8] = (cw_keyer_sidetone_frequency) & 0xFF;
  transmit_specific_buffer[ 9] = cw_keyer_speed;
  transmit_specific_buffer[10] = cw_keyer_weight;
  transmit_specific_buffer[11] = (cw_keyer_hang_time >> 8) & 0xFF;
  transmit_specific_buffer[12] = (cw_keyer_hang_time) & 0xFF;
  transmit_specific_buffer[13] = rfdelay;
  transmit_specific_buffer[14] = 0;
  transmit_specific_buffer[15] = 0;   // should be 192: TX sample rate 192k
  transmit_specific_buffer[16] = 0;   // should be 24:  TX IQ sample width 24 bits
  transmit_specific_buffer[17] = cw_ramp_width;
  transmit_specific_buffer[50] = 0;
  if (mic_linein) {
    transmit_specific_buffer[50] |= 0x01;
  }
  if (mic_boost) {
    transmit_specific_buffer[50] |= 0x02;
  }
  if (mic_ptt_enabled == 0) { // set if disabled
    transmit_specific_buffer[50] |= 0x04;
  }
  if (mic_ptt_tip_bias_ring) {
    transmit_specific_buffer[50] |= 0x08;
  }
  if (mic_bias_enabled) {
    transmit_specific_buffer[50] |= 0x10;
  }
  if (mic_input_xlr) {
    transmit_specific_buffer[50] |= 0x20;
  }
  //
  // A value of 0..31 represents a LineIn gain of -12.0 .. 34.5 in 1.5 dB steps
  //
  transmit_specific_buffer[51] = (int)((linein_gain + 34.0) * 0.6739 + 0.5);
  //
  // Setting of the ADC0/ADC1 step attenuators while transmitting
  //
  int tx_att[2];
  p2_receiver_attenuation(0, tx_att);
  transmit_specific_buffer[59] = tx_att[0];
  transmit_specific_buffer[58] = tx_att[1];
  if (local_pa_enable) {
    transmit_specific_buffer[58] = 31;   // ADC1
    transmit_specific_buffer[59] = 31;   // ADC0
  }
  if (transmitter->puresignal || (duplex && transmitter->twotone)) {
    /*
     * PureSignal and duplex two-tone analysis use the same physical
     * coupler -> ADC0 feedback path.  Reuse the feedback attenuation already
     * established for PureSignal instead of maintaining a second IMD-specific
     * attenuation value.
     */
    transmit_specific_buffer[59] = transmitter->attenuation;
  }
  //t_print("new_protocol_transmit_specific: %s:%d\n",inet_ntoa(transmitter_addr.sin_addr),ntohs(transmitter_addr.sin_port));
  if (have_saturn_xdma) {
#ifdef SATURN
    saturn_handle_duc_specific(false, transmit_specific_buffer);
#endif
  } else {
    int rc;
    if ((rc = p2_sendto_route_retry(data_socket, transmit_specific_buffer, sizeof(transmit_specific_buffer), 0,
                                    (struct sockaddr *) &transmitter_addr, transmitter_addr_length, __func__)) < 0) {
      int err = errno;
      t_print("%s: sendto transmit_specific failed: fd=%d errno=%d (%s) dst=%s:%d len=%ld addrlen=%d\n",
              __func__, data_socket, err, strerror(err),
              inet_ntoa(transmitter_addr.sin_addr), ntohs(transmitter_addr.sin_port),
              (long) sizeof(transmit_specific_buffer), transmitter_addr_length);
      p2_report_runtime_failure("TxSpec send failed (Network down?)");
      pthread_mutex_unlock(&tx_spec_mutex);
      return;
    }
    if (rc != sizeof(transmit_specific_buffer)) {
      t_print("sendto socket for transmit_specific: %d rather than %ld\n", rc, (long) sizeof(transmit_specific_buffer));
#ifdef __DVL__
    } else {
      t_print("%s: sendto transmit_specific OK rc=%d dst=%s:%d\n",
              __func__,
              rc,
              inet_ntoa(transmitter_addr.sin_addr), ntohs(transmitter_addr.sin_port));
#endif
    }
  }
  tx_specific_sequence++;
  pthread_mutex_unlock(&tx_spec_mutex);
}


static int p2_ddc_adc_assignment(int ddc, int fallback_adc) {
  int adc = fallback_adc;
  if (ddc >= 0 && ddc < P2_MAX_DDCS) {
    adc = p2_ddc_adc_map[ddc];
  }
  if (n_adc <= 1) {
    return 0;
  }
  if (adc < 0 || adc >= n_adc) {
    adc = fallback_adc;
  }
  if (adc < 0 || adc >= n_adc) {
    adc = 0;
  }
  return adc;
}

static int p2_receiver_adc_assignment(int ddc, int fallback_adc) {
  /*
   * Keep the user configurable ADC/DDC matrix limited to the devices it was
   * introduced for.  Orion/Orion2/Saturn/G2 already expose receiver ADC
   * selection through receiver[i]->adc; silently overriding that with the
   * global DDC matrix would change existing multi-ADC setups.
   */
  switch (device) {
  case NEW_DEVICE_HERMES:
  case NEW_DEVICE_ANGELIA:
    return p2_ddc_adc_assignment(ddc, fallback_adc);
  default:
    return p2_ddc_adc_assignment(-1, fallback_adc);
  }
}

static void new_protocol_receive_specific(void) {
  int i;
  int xmit;
  pthread_mutex_lock(&rx_spec_mutex);
  memset(receive_specific_buffer, 0, sizeof(receive_specific_buffer));
  xmit = radio_is_transmitting() | radio_ptt;
  receive_specific_buffer[0] = (rx_specific_sequence >> 24) & 0xFF;
  receive_specific_buffer[1] = (rx_specific_sequence >> 16) & 0xFF;
  receive_specific_buffer[2] = (rx_specific_sequence >>  8) & 0xFF;
  receive_specific_buffer[3] = (rx_specific_sequence) & 0xFF;
  receive_specific_buffer[4] = n_adc; // number of ADCs
  for (i = 0; i < receivers; i++) {
    // note that for HERMES, receiver[i] is associated with DDC(i) but beyond
    // (that is, ANGELIA, ORION, ORION2, G2) receiver[i] is associated with DDC(i+2)
    int ddc = i;
    if (device == NEW_DEVICE_ANGELIA  || device == NEW_DEVICE_ORION ||
        device == NEW_DEVICE_ORION2 || device == NEW_DEVICE_SATURN) { ddc = 2 + i; }
    //
    // If there is at least one RX which has the dither or random bit set,
    // this bit is set for the corresponding ADC
    //
    int adc = p2_receiver_adc_assignment(ddc, receiver[i]->adc);
    if (!diversity_enabled || xmit) {
      receive_specific_buffer[5] |= receiver[i]->dither << adc; // dither enable
      receive_specific_buffer[6] |= receiver[i]->random << adc; // random enable
    }
    if (!xmit && !diversity_enabled) {
      // normal RX without diversity
      receive_specific_buffer[7] |= (1 << ddc); // DDC enable
    }
    if (xmit && duplex) {
      // transmitting with duplex
      receive_specific_buffer[7] |= (1 << ddc); // DDC enable
    }
    receive_specific_buffer[17 + (ddc * 6)] = adc;
    receive_specific_buffer[18 + (ddc * 6)] = ((receiver[i]->sample_rate / 1000) >> 8) & 0xFF;
    receive_specific_buffer[19 + (ddc * 6)] = ((receiver[i]->sample_rate / 1000)) & 0xFF;
    receive_specific_buffer[22 + (ddc * 6)] = 24;
  }
  if (transmitter->puresignal && xmit) {
    //
    //    Some things are fixed.
    //    the sample rate is always 192.
    //    the DDC for PS_RX_FEEDBACK is always DDC0, and ADC is taken from PS_RX_FEEDBACK
    //    the DDC for PS_TX_FEEDBACK is always DDC1, and the ADC is nadc (ADC1 for HERMES, ADC2 beyond)
    //    dither and random are always off
    //    there are 24 bits per sample
    //
    receive_specific_buffer[17] = receiver[PS_RX_FEEDBACK]->adc; // ADC0 associated with DDC0
    receive_specific_buffer[18] = 0;                             // sample rate MSB
    receive_specific_buffer[19] = 192;                           // sample rate LSB
    receive_specific_buffer[22] = 24;                            // bits per sample
    receive_specific_buffer[23] = n_adc;                         // TX-DAC (last ADC + 1) associated with DDC1
    receive_specific_buffer[24] = 0;                             // sample rate MSB
    receive_specific_buffer[25] = 192;                           // sample rate LSB
    receive_specific_buffer[28] = 24;                            // bits per sample
    receive_specific_buffer[1363] = 0x02;                        // sync DDC1 to DDC0
    receive_specific_buffer[7] |= 1;                             // enable  DDC0
  }
  if (diversity_enabled && !xmit) {
    //
    //    Some things are fixed.
    //    We always use DDC0 for the signals from ADC0, and DDC1 for the signals from ADC1
    //    The sample rate of both DDCs is that of receiver[0].
    //    Boths ADCs take the dither/random setting from receiver[0]
    //
    int adc0 = 0;
    int adc1 = (n_adc > 1) ? 1 : 0;
    receive_specific_buffer[5] &= (uint8_t) ~((1 << adc0) | (1 <<
      adc1));          // clear ADC0/ADC1 dither bits from normal RX loop
    receive_specific_buffer[6] &= (uint8_t) ~((1 << adc0) | (1 <<
      adc1));          // clear ADC0/ADC1 random bits from normal RX loop
    receive_specific_buffer[5] |= receiver[0]->dither << adc0;                     // dither DDC0: take value from RX1
    receive_specific_buffer[5] |= receiver[0]->dither << adc1;                     // dither DDC1: take value from RX1
    receive_specific_buffer[6] |= receiver[0]->random << adc0;                     // random DDC0: take value from RX1
    receive_specific_buffer[6] |= receiver[0]->random << adc1;                     // random DDC1: take value from RX1
    p2_write_ddc_receive_specific(receive_specific_buffer, 0, adc0, receiver[0]->sample_rate);
    p2_write_ddc_receive_specific(receive_specific_buffer, 1, adc1, receiver[0]->sample_rate);
    receive_specific_buffer[1363] = 0x02;                                          // sync DDC1 to DDC0
    if (p2_diversity_brick3_mode_active(xmit)) {
      /*
       * Keep DDC2/DDC3 enabled in addition to DDC0/DDC1 on Brick3/Angelia.
       * Do not rely on the normal receiver loop having populated both slots:
       * deskHPSDR may run with only one GUI receiver, but the Brick3 STM32
       * still needs a valid RX2/DDC3 context while Diversity uses DDC0/DDC1.
       */
      p2_write_ddc_receive_specific(receive_specific_buffer, 2, adc0, receiver[0]->sample_rate);
      p2_write_ddc_receive_specific(receive_specific_buffer, 3, adc1, receiver[0]->sample_rate);
      receive_specific_buffer[7] = 0x0F;
    } else {
      receive_specific_buffer[7] =
              1;                                              // enable DDC0 only; DDC1 is synchronized to DDC0
    }
  }
  new_protocol_trace_diversity_receive_specific(xmit);
  //t_print("new_protocol_receive_specific: %s:%d enable=%02X\n",inet_ntoa(receiver_addr.sin_addr),ntohs(receiver_addr.sin_port),receive_specific_buffer[7]);
  if (have_saturn_xdma) {
#ifdef SATURN
    saturn_handle_ddc_specific(false, receive_specific_buffer);
#endif
  } else {
    int rc;
    if ((rc = p2_sendto_route_retry(data_socket, receive_specific_buffer, sizeof(receive_specific_buffer), 0,
                                    (struct sockaddr *) &receiver_addr, receiver_addr_length, __func__)) < 0) {
      int err = errno;
      t_print("%s: sendto receive_specific failed: fd=%d errno=%d (%s) dst=%s:%d len=%ld addrlen=%d\n",
              __func__, data_socket, err, strerror(err),
              inet_ntoa(receiver_addr.sin_addr), ntohs(receiver_addr.sin_port),
              (long) sizeof(receive_specific_buffer), receiver_addr_length);
      p2_report_runtime_failure("RxSpec send failed (Network down?)");
      pthread_mutex_unlock(&rx_spec_mutex);
      return;
    } else if (rc != sizeof(receive_specific_buffer)) {
      t_print("sendto socket for receive_specific: %d rather than %ld\n", rc, (long) sizeof(receive_specific_buffer));
#ifdef __DVL__
    } else {
      t_print("%s: sendto receive_specific OK rc=%d dst=%s:%d\n",
              __func__,
              rc,
              inet_ntoa(receiver_addr.sin_addr), ntohs(receiver_addr.sin_port));
#endif
    }
  }
  rx_specific_sequence++;
  update_action_table();
  pthread_mutex_unlock(&rx_spec_mutex);
}

//
// Function available to e.g. rigctl to stop the protocol
//
void new_protocol_menu_stop(void) {
  if (!atomic_exchange_explicit(&p2_session_started, 0, memory_order_acq_rel)) {
    return;
  }
  fd_set fds;
  struct timeval tv;
  char *buffer;
  atomic_store_explicit(&P2running, 0, memory_order_release);
  for (int ddc = 0; ddc < MAX_DDC; ddc++) {
    g_mutex_lock(&p2_jitter[ddc].mutex);
    g_cond_broadcast(&p2_jitter[ddc].cond);
    g_mutex_unlock(&p2_jitter[ddc].mutex);
  }
  //
  // Wait 100 msec so we know that the TX IQ and RX audio
  // threads block on the semaphore. Then, post the semaphores
  // such that the threads can read "P2running" and terminate
  //
  usleep(100000);
#ifdef __APPLE__
  sem_post(txiq_sem);
  sem_post(rxaudio_sem);
#else
  sem_post(&txiq_sem);
  sem_post(&rxaudio_sem);
#endif
  g_thread_join(new_protocol_rxaudio_thread_id);
  g_thread_join(new_protocol_txiq_thread_id);
#ifdef __APPLE__
  sem_close(txiq_sem);
  sem_close(rxaudio_sem);
#else
  sem_destroy(&txiq_sem);
  sem_destroy(&rxaudio_sem);
#endif
  if (!have_saturn_xdma) {
    g_thread_join(new_protocol_thread_id);
  }
  g_thread_join(new_protocol_timer_thread_id);
  new_protocol_high_priority();
  // let the FPGA rest a while
  usleep(200000);  // 200 ms
  if (!have_saturn_xdma && data_socket != -1) {
    buffer = malloc(NET_BUFFER_SIZE);
    if (buffer != NULL) {
      while (1) {
        FD_ZERO(&fds);
        FD_SET(data_socket, &fds);
        tv.tv_usec = 50000;
        tv.tv_sec = 0;
        if (select(data_socket + 1, &fds, NULL, NULL, &tv) <= 0) {
          break;
        }
        recvfrom(data_socket, buffer, NET_BUFFER_SIZE, 0, (struct sockaddr *) &addr, &length);
      }
      free(buffer);
    }
  }
}

//
// Function available e.g. to rigctl to (re-) start the new protocol
//
void new_protocol_menu_start(void) {
  if (!atomic_load_explicit(&p2_initialized, memory_order_acquire)) {
    t_print("%s: P2 engine not initialized\n", __func__);
    return;
  }
  if (atomic_load_explicit(&p2_session_started, memory_order_acquire)) {
    return;
  }
  //
  // reset sequence numbers, action table, etc.
  //
  high_priority_sequence = 0;
  rx_specific_sequence = 0;
  tx_specific_sequence = 0;
  micsamples_sequence = 0;
  audio_sequence = 0;
  tx_iq_sequence = 0;
  atomic_store_explicit(&txiq_inptr, 0, memory_order_relaxed);
  atomic_store_explicit(&txiq_outptr, 0, memory_order_relaxed);
  atomic_store_explicit(&txiq_count, 0, memory_order_relaxed);
  atomic_store_explicit(&txiq_blocks_queued, 0, memory_order_relaxed);
  atomic_store_explicit(&txiq_blocks_sent, 0, memory_order_relaxed);
  p2_tx_fifo_armed = 0;
  p2_tx_fifo_underrun_reported = 0;
  p2_tx_fifo_overrun_reported = 0;
  pthread_mutex_lock(&send_rxaudio_mutex);
  atomic_store_explicit(&rxaudio_inptr, 0, memory_order_relaxed);
  atomic_store_explicit(&rxaudio_outptr, 0, memory_order_relaxed);
  rxaudio_count = 0;
  atomic_store_explicit(&rxaudio_drain, 0, memory_order_relaxed);
  rxaudio_flag = 0;
  pthread_mutex_unlock(&send_rxaudio_mutex);
  memset(rxcase, 0, sizeof(rxcase));
  memset(rxid, 0, sizeof(rxid));
  memset(ddc_sequence, 0, sizeof(ddc_sequence));
  update_action_table();
  if (!have_saturn_xdma) {
    advance_my_buffer_generation();
  }
  p2_jitter_reset_all();
  //
  // Keep buffers still owned by old consumer-ring entries reserved until
  // those consumers discard and release them.  Only ensure pool capacity.
  //
  if (have_saturn_xdma) {
#ifdef SATURN
    saturn_advance_buffer_generation();
#endif
  } else {
    ensure_my_buffers(P2_INITIAL_BUFFERS);
  }
#ifdef AUDIO_RINGBUFFER
  if (transmitter != NULL && transmitter->local_microphone) {
    audio_reset_mic_buffer();
  }
#endif
#ifdef __APPLE__
  txiq_sem = apple_sem(0);
  if (!txiq_sem) {
    t_print("%s: apple_sem(txiq) failed\n", __func__);
    return;
  }
  rxaudio_sem = apple_sem(0);
  if (!rxaudio_sem) {
    t_print("%s: apple_sem(rxaudio) failed\n", __func__);
    sem_close(txiq_sem);
    return;
  }
#else
  if (sem_init(&txiq_sem, 0, 0) != 0) {
    t_perror("new_protocol_menu_start: sem_init(txiq)");
    return;
  }
  t_print("%s: txiq_sem initialized\n", __func__);
  if (sem_init(&rxaudio_sem, 0, 0) != 0) {
    t_perror("new_protocol_menu_start: sem_init(rxaudio)");
    sem_destroy(&txiq_sem);
    return;
  }
  t_print("%s: rxaudio_sem initialized\n", __func__);
#endif
  atomic_store_explicit(&P2running, 1, memory_order_release);
  for (int ddc = 0; ddc < MAX_DDC; ddc++) {
    g_mutex_lock(&p2_jitter[ddc].mutex);
    g_cond_broadcast(&p2_jitter[ddc].cond);
    g_mutex_unlock(&p2_jitter[ddc].mutex);
  }
  t_print("%s: P2running set\n", __func__);
  new_protocol_rxaudio_thread_id = g_thread_new("P2 SPKR", new_protocol_rxaudio_thread, NULL);
  t_print("%s: P2 SPKR thread started\n", __func__);
  new_protocol_txiq_thread_id = g_thread_new("P2 TXIQ", new_protocol_txiq_thread, NULL);
  t_print("%s: P2 TXIQ thread started\n", __func__);
  if (!have_saturn_xdma) {
    t_print("%s: P2 main thread started\n", __func__);
    new_protocol_thread_id = g_thread_new("P2 main", new_protocol_thread, NULL);
  }
#ifdef __APPLE__
  int major_version = get_macos_major_version();
  t_print("%s: macOS major version: %d => prime macOS route\n", __func__, major_version);
  p2_prime_route();
  usleep(100000);
#endif
  t_print("%s: send general\n", __func__);
  new_protocol_general();
  usleep(100000);                    // let FPGA digest the port numbers
  t_print("%s: send rx_specific\n", __func__);
  new_protocol_receive_specific();
  usleep(50000);
  t_print("%s: send tx_specific\n", __func__);
  new_protocol_transmit_specific();
  usleep(50000);
  t_print("%s: send high_priority\n", __func__);
  new_protocol_high_priority();
  new_protocol_timer_thread_id = g_thread_new("P2 task", new_protocol_timer_thread, NULL);
  atomic_store_explicit(&p2_session_started, 1, memory_order_release);
  if (!atomic_load_explicit(&P2running, memory_order_acquire)) {
    t_print("%s: P2 startup failed, stopping session\n", __func__);
    new_protocol_menu_stop();
    return;
  }
}

static gpointer new_protocol_rxaudio_thread(gpointer data) {
  int nptr;
  int catch_up = 0;
  double last = -9999.9;
  double FIFO = 0.0;
  unsigned char audiobuffer[260];
  //
  // Ideally, a RX audio buffer with 64 samples is sent every 1333 usecs.
  // We thus wait until we have 64 samples, and then send a packet
  // (in network mode) or start DMA (in xdma mode).
  // After sending a packet in network mode, wait a little bit before
  // attempting to send the next one.
  //
  while (atomic_load_explicit(&P2running, memory_order_acquire)) {
#ifdef __APPLE__
    if (sem_wait_nointr(rxaudio_sem) != 0) { continue; }
#else
    if (sem_wait_nointr(&rxaudio_sem) != 0) { continue; }
#endif
    if (!atomic_load_explicit(&P2running, memory_order_acquire)) { break; }
    (void) atomic_load_explicit(&rxaudio_inptr, memory_order_acquire);
    int outptr = atomic_load_explicit(&rxaudio_outptr, memory_order_relaxed);
    nptr = outptr + 256;
    if (nptr >= RXAUDIORINGBUFLEN) { nptr = 0; }
    if (atomic_load_explicit(&rxaudio_drain, memory_order_acquire)) {
      // remove data from buffer but do not send
      atomic_store_explicit(&rxaudio_outptr, nptr, memory_order_release);
      continue;
    }
    audiobuffer[0] = (audio_sequence >> 24) & 0xFF;
    audiobuffer[1] = (audio_sequence >> 16) & 0xFF;
    audiobuffer[2] = (audio_sequence >>  8) & 0xFF;
    audiobuffer[3] = (audio_sequence) & 0xFF;
    audio_sequence++;
    memcpy(&audiobuffer[4], &RXAUDIORINGBUF[outptr], 256);
    atomic_store_explicit(&rxaudio_outptr, nptr, memory_order_release);
    if (have_saturn_xdma) {
#ifdef SATURN
      saturn_handle_speaker_audio(audiobuffer);
#endif
    } else {
      //
      // We used to have a fixed sleeping time of 1000 usec, and
      // observed that there is no guarantee to wake up in time
      // The idea is now to monitor how fast we actually send
      // the packets, and FIFO is the coarse (!) estimation of the
      // FPGA-FIFO filling level.
      // If we lag behind and FIFO goes low, send packets with
      // little or no delay. Never sleep longer than 1000 usec, the
      // fixed time we had before.
      //
      struct timespec ts;
      double now;
      clock_gettime(CLOCK_MONOTONIC, &ts);
      now = ts.tv_sec + 1.0E-9 * ts.tv_nsec;
      FIFO -= (now - last) * 48000.0;
      last = now;
      if (FIFO < 0.0) {
        FIFO = 0.0;
      }
      //
      // Depending on how we estimate the FIFO filling, wait
      // 1000usec, or 300 usec, or nothing, before sending
      // out the next packet.  A long scheduler delay can leave
      // a large amount of audio queued in the host ring.  In that
      // case nominal-rate pacing can never recover the lost time,
      // so temporarily send without the artificial delay until the
      // host backlog has been reduced again.  Hysteresis keeps normal
      // WDSP block bursts out of this catch-up path.
      //
      int queued_bytes = atomic_load_explicit(&rxaudio_inptr, memory_order_acquire)
                         - atomic_load_explicit(&rxaudio_outptr, memory_order_acquire);
      if (queued_bytes < 0) { queued_bytes += RXAUDIORINGBUFLEN; }
      if (!catch_up && queued_bytes >= (RXAUDIORINGBUFLEN / 2)) {
        catch_up = 1;
      } else if (catch_up && queued_bytes <= (RXAUDIORINGBUFLEN / 4)) {
        catch_up = 0;
      }
      if (!catch_up &&
          ((!nw_settings.is_wired && FIFO > 900.0) || (nw_settings.is_wired && FIFO > 500.0))) {
        // Wait about 1000 usec before sending the next packet.
        ts.tv_nsec += 1000000;
        if (ts.tv_nsec > 999999999) {
          ts.tv_sec++;
          ts.tv_nsec -= 1000000000;
        }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
      } else if (!catch_up &&
                 ((!nw_settings.is_wired && FIFO > 450.0) || (nw_settings.is_wired && FIFO > 250.0))) {
        // Wait about 300 usec before sending the next packet.
        ts.tv_nsec += 300000;
        if (ts.tv_nsec > 999999999) {
          ts.tv_sec++;
          ts.tv_nsec -= 1000000000;
        }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
      }
      FIFO += 64.0;  // number of samples in THIS packet
      ssize_t rc = p2_sendto_route_retry(data_socket,
                                         audiobuffer,
                                         sizeof(audiobuffer),
                                         0,
                                         (struct sockaddr *) &audio_addr,
                                         audio_addr_length,
                                         "new_protocol_rxaudio_thread");
      if (rc < 0) {
        int err = errno;
        t_print("%s: sendto socket failed for %ld bytes of audio: errno=%d (%s)\n",
                __func__,
                (long) sizeof(audiobuffer),
                err,
                strerror(err));
        p2_report_runtime_failure("Audio send failed (Network down?)");
        break;
      }
      if (rc != (ssize_t) sizeof(audiobuffer)) {
        t_print("%s: short audio send: requested=%ld sent=%zd\n",
                __func__,
                (long) sizeof(audiobuffer),
                rc);
        p2_report_runtime_failure("Audio send failed (short UDP packet)");
        break;
      }
    }
  }
  int rxaudio_in = atomic_load_explicit(&rxaudio_inptr, memory_order_acquire);
  int rxaudio_out = atomic_load_explicit(&rxaudio_outptr, memory_order_acquire);
  if (rxaudio_in != rxaudio_out ||
      atomic_load_explicit(&rxaudio_drain, memory_order_acquire)) {
    t_print("%s: discarding queued RX audio on exit\n", __func__);
    atomic_store_explicit(&rxaudio_outptr, rxaudio_in, memory_order_release);
    atomic_store_explicit(&rxaudio_drain, 0, memory_order_release);
  }
  return NULL;
}

static gpointer new_protocol_txiq_thread(gpointer data) {
  int nptr;
  double last = -9999.9;
  double FIFO = 0.0;
  unsigned char iqbuffer[1444];
  //
  // Ideally, a TX IQ buffer with 240 sample is sent every 1250 usecs.
  // We thus wait until we have 240 samples, and then send
  // a packet (in network mode) or start DMA (in xdma mode).
  // After sending a packet in network mode, take care that
  // after sending a packet, there is a delay of 1000 usec before
  // sending the next one.
  //
  while (atomic_load_explicit(&P2running, memory_order_acquire)) {
#ifdef __APPLE__
    if (sem_wait_nointr(txiq_sem) != 0) { continue; }
#else
    if (sem_wait_nointr(&txiq_sem) != 0) { continue; }
#endif
    if (!atomic_load_explicit(&P2running, memory_order_acquire)) { break; }
    iqbuffer[0] = (tx_iq_sequence >> 24) & 0xFF;
    iqbuffer[1] = (tx_iq_sequence >> 16) & 0xFF;
    iqbuffer[2] = (tx_iq_sequence >>  8) & 0xFF;
    iqbuffer[3] = (tx_iq_sequence) & 0xFF;
    tx_iq_sequence++;
    (void) atomic_load_explicit(&txiq_inptr, memory_order_acquire);
    int outptr = atomic_load_explicit(&txiq_outptr, memory_order_relaxed);
    nptr = outptr + 1440;
    if (nptr >= TXIQRINGBUFLEN) { nptr = 0; }
    memcpy(&iqbuffer[4], &TXIQRINGBUF[outptr], 1440);
    atomic_store_explicit(&txiq_outptr, nptr, memory_order_release);
    if (have_saturn_xdma) {
#ifdef SATURN
      saturn_handle_duc_iq(false, iqbuffer);
#endif
      (void) atomic_fetch_add_explicit(&txiq_blocks_sent, 1, memory_order_release);
    } else {
      //
      // The idea is to monitor how fast we actually send
      // the packets, since both usleep() and clock_nanosleep()
      // may sleep longer than intended.
      // FIFO is the coarse (!) estimation of the TX DUC FIFO filling.
      // If we lag behind and FIFO goes low, send packet immediately.
      //
      struct timespec ts;
      double now;
      clock_gettime(CLOCK_MONOTONIC, &ts);
      now = ts.tv_sec + 1.0E-9 * ts.tv_nsec;
      FIFO -= (now - last) * 192000.0;
      last = now;
      if (FIFO < 0.0) {
        //
        // normally this occurs at the RX-TX transition
        //
        FIFO = 0.0;
      }
      if ((!nw_settings.is_wired && FIFO > 1800.0) || (nw_settings.is_wired && FIFO > 1250.0)) {
        //
        // Wait about 1000 usec before sending the next packet.
        // In reality, it takes a little longer before we resume work
        //
        ts.tv_nsec += 1000000;
        if (ts.tv_nsec > 999999999) {
          ts.tv_sec++;
          ts.tv_nsec -= 1000000000;
        }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
      }
      FIFO += 240.0;  // number of samples in THIS packet
      if (p2_serialized_sendto(data_socket, iqbuffer, sizeof(iqbuffer), 0,
                               (struct sockaddr *) &iq_addr, iq_addr_length) < 0) {
        p2_report_runtime_failure("TX IQ send failed (Network down?)");
      } else {
        (void) atomic_fetch_add_explicit(&txiq_blocks_sent, 1, memory_order_release);
      }
    }
  }
  return NULL;
}

// Validate UDP data before diagnostics, jitter buffering or dispatch.
// The decoders consume six bytes per complex I/Q sample. Allow shorter
// frames and trailing padding if the declared samples fit the datagram.
static int p2_rx_packet_length_valid(const unsigned char *buffer, int length, int port) {
  // A full receive buffer may indicate truncation by recvfrom(). The
  // supported P2 datagrams are smaller than NET_BUFFER_SIZE.
  if (length < 0 || length >= NET_BUFFER_SIZE) {
    return 0;
  }
  if (port >= RX_IQ_TO_HOST_PORT_0 && port <= RX_IQ_TO_HOST_PORT_7) {
    if (length < 16) {
      return 0;
    }
    int samples = ((int)buffer[14] << 8) | buffer[15];
    return samples > 0 && samples <= (length - 16) / 6;
  }
  if (port == HIGH_PRIORITY_TO_HOST_PORT) {
    return length >= 60;
  }
  if (port == MIC_LINE_TO_HOST_PORT) {
    return length >= 4 + 2 * MIC_SAMPLES;
  }
  // Command replies are ignored; unknown ports are handled by the dispatcher.
  return 1;
}

static gpointer new_protocol_thread(gpointer data) {
  t_print("new_protocol_thread\n");
  /*
   * RX ingress diagnostics.  Sequence numbers are checked immediately after
   * recvfrom(), before the P2 jitter buffer and the protocol ring buffers.
   * This lets us distinguish packets already missing/reordered at the socket
   * boundary from discontinuities introduced farther downstream.
   * Streams 0..7 are DDC IQ, 8 is high priority, 9 is mic/line audio.
   */
  uint32_t ingress_expected[10] = { 0 };
  unsigned char ingress_valid[10] = { 0 };
  guint64 ingress_packets[10] = { 0 };
  guint64 ingress_missing[10] = { 0 };
  guint64 ingress_reordered[10] = { 0 };
  gint64 ingress_last_us[10] = { 0 };
  gint64 ingress_max_gap_us[10] = { 0 };
  gint64 ingress_report_us = g_get_monotonic_time();
  gint64 buffer_exhaustion_report_us = 0;
  //
  // This thread should do as little work as possible and avoid any blocking.
  // Ideally, all data is just copied into ring buffers, and other threads
  // then take care of processing the data. At least, this should apply to the
  // DDC-IQ and Microphone packets since they eventually get stuck in WDSP
  // (fexchange calls).
  //
  while (atomic_load_explicit(&P2running, memory_order_acquire)) {
    int ddc;
    short sourceport;
    int bytesread;
    mybuffer *mybuf;
    unsigned char *buffer;
    mybuf = get_my_buffer();
    if (mybuf == NULL) {
      gint64 now_us = g_get_monotonic_time();
      if (buffer_exhaustion_report_us == 0 ||
          now_us - buffer_exhaustion_report_us >= G_USEC_PER_SEC) {
        t_print("new_protocol_thread: no receive buffer available\n");
        buffer_exhaustion_report_us = now_us;
      }
      g_usleep(1000);
      continue;
    }
    buffer = mybuf->buffer;
    bytesread = recvfrom(data_socket, buffer, NET_BUFFER_SIZE, 0, (struct sockaddr *) &addr, &length);
    if (!atomic_load_explicit(&P2running, memory_order_acquire)) {
      //
      // When leaving deskHPSDR, it may happen that the protocol has been stopped while
      // we were doing "recvfrom". In this case, we want to let the main
      // thread terminate gracefully, including writing the props files.
      //
      release_my_buffer(mybuf);
      break;
    }
    if (bytesread < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        release_my_buffer(mybuf);
        continue;
      }
      t_perror("recvfrom socket failed for new_protocol_thread:");
      p2_report_runtime_failure("P2 receive (Network problem?)");
      release_my_buffer(mybuf);
      break;
    }
    sourceport = ntohs(addr.sin_port);
    if (!p2_rx_packet_length_valid(buffer, bytesread, sourceport)) {
      release_my_buffer(mybuf);
      continue;
    }
    int ingress_stream = -1;
    if (sourceport >= RX_IQ_TO_HOST_PORT_0 && sourceport <= RX_IQ_TO_HOST_PORT_7) {
      ingress_stream = sourceport - RX_IQ_TO_HOST_PORT_0;
    } else if (sourceport == HIGH_PRIORITY_TO_HOST_PORT) {
      ingress_stream = 8;
    } else if (sourceport == MIC_LINE_TO_HOST_PORT) {
      ingress_stream = 9;
    }
    if (ingress_stream >= 0 && bytesread >= 4) {
      gint64 ingress_now_us = g_get_monotonic_time();
      uint32_t ingress_sequence = ((uint32_t)buffer[0] << 24)
                                  | ((uint32_t)buffer[1] << 16)
                                  | ((uint32_t)buffer[2] << 8)
                                  | (uint32_t)buffer[3];
      ingress_packets[ingress_stream]++;
      if (ingress_last_us[ingress_stream] != 0) {
        gint64 gap_us = ingress_now_us - ingress_last_us[ingress_stream];
        if (gap_us > ingress_max_gap_us[ingress_stream]) {
          ingress_max_gap_us[ingress_stream] = gap_us;
        }
      }
      ingress_last_us[ingress_stream] = ingress_now_us;
      if (!ingress_valid[ingress_stream]) {
        ingress_expected[ingress_stream] = ingress_sequence + 1;
        ingress_valid[ingress_stream] = 1;
      } else {
        int32_t delta = (int32_t)(ingress_sequence - ingress_expected[ingress_stream]);
        if (delta > 0) {
          ingress_missing[ingress_stream] += (guint64)delta;
          /*
           * IQ streams with an active jitter buffer can legitimately arrive
           * out of order.  In that case the jitter pacer decides whether an
           * expected datagram is really missing.  HP/MIC and unbuffered IQ
           * have no reorder window, so their socket-ingress gap remains the
           * authoritative loss indication.
           */
          if (ingress_stream >= 8 || !p2_jitter_should_buffer(ingress_stream)) {
            sequence_error_add(ingress_expected[ingress_stream], ingress_sequence);
          }
          ingress_expected[ingress_stream] = ingress_sequence + 1;
        } else if (delta < 0) {
          // An old/reordered datagram is not packet loss.  Do not move the
          // expected sequence backwards when it arrives late.
          ingress_reordered[ingress_stream]++;
        } else {
          ingress_expected[ingress_stream] = ingress_sequence + 1;
        }
      }
      if (ingress_now_us - ingress_report_us >= G_USEC_PER_SEC) {
        l_print("P2 ingress: IQ0 pkt=%" G_GUINT64_FORMAT " miss=%" G_GUINT64_FORMAT
                " reorder=%" G_GUINT64_FORMAT " gap=%.3fms"
                " MIC pkt=%" G_GUINT64_FORMAT " miss=%" G_GUINT64_FORMAT
                " reorder=%" G_GUINT64_FORMAT " gap=%.3fms"
                " HP pkt=%" G_GUINT64_FORMAT " miss=%" G_GUINT64_FORMAT
                " reorder=%" G_GUINT64_FORMAT " gap=%.3fms\n",
                ingress_packets[0], ingress_missing[0], ingress_reordered[0],
                ingress_max_gap_us[0] / 1000.0,
                ingress_packets[9], ingress_missing[9], ingress_reordered[9],
                ingress_max_gap_us[9] / 1000.0,
                ingress_packets[8], ingress_missing[8], ingress_reordered[8],
                ingress_max_gap_us[8] / 1000.0);
        for (int i = 0; i < 10; i++) {
          ingress_packets[i] = 0;
          ingress_missing[i] = 0;
          ingress_reordered[i] = 0;
          ingress_max_gap_us[i] = 0;
        }
        ingress_report_us = ingress_now_us;
      }
    }
    //t_print("new_protocol_thread: recvd %d bytes on port %d\n",bytesread,sourceport);
#ifdef __DVL__
    if (sourceport == RX_IQ_TO_HOST_PORT_0 || sourceport == HIGH_PRIORITY_TO_HOST_PORT) {
      t_print("new_protocol_thread: recvd %d bytes from %s:%d\n", bytesread, inet_ntoa(addr.sin_addr), sourceport);
    }
#endif
    switch (sourceport) {
    case RX_IQ_TO_HOST_PORT_0:
    case RX_IQ_TO_HOST_PORT_1:
    case RX_IQ_TO_HOST_PORT_2:
    case RX_IQ_TO_HOST_PORT_3:
    case RX_IQ_TO_HOST_PORT_4:
    case RX_IQ_TO_HOST_PORT_5:
    case RX_IQ_TO_HOST_PORT_6:
    case RX_IQ_TO_HOST_PORT_7:
      ddc = sourceport - RX_IQ_TO_HOST_PORT_0;
      if (!p2_jitter_enqueue(ddc, mybuf)) {
        saturn_post_iq_data(ddc, mybuf);
      }
      break;
    case COMMAND_RESPONSE_TO_HOST_PORT:
      //
      // Ignore these packets silently. They occur when
      // flashing a new firmware using the new protocol
      // programmer. But this should be done in a separate
      // program.
      //
      release_my_buffer(mybuf);
      break;
    case HIGH_PRIORITY_TO_HOST_PORT:
      saturn_post_high_priority(mybuf);
      break;
    case MIC_LINE_TO_HOST_PORT:
      saturn_post_micaudio(bytesread, mybuf);
      break;
    default:
      t_print("new_protocol_thread: Unknown port %d\n", sourceport);
      release_my_buffer(mybuf);
      break;
    }
  }
  return NULL;
}

static gpointer high_priority_thread(gpointer data) {
  int nptr;
  int optr;
  t_print("high_priority_thread\n");
  while (1) {
#ifdef __APPLE__
    if (sem_wait_nointr(high_priority_sem_buffer) != 0) { continue; }
#else
    if (sem_wait_nointr(&high_priority_sem_buffer) != 0) { continue; }
#endif
    (void) atomic_load_explicit(&high_priority_inptr, memory_order_acquire);
    optr = atomic_load_explicit(&high_priority_outptr, memory_order_relaxed);
    nptr = optr + 1;
    if (nptr >= HPRIORINGBUFLEN) { nptr = 0; }
    high_priority_buffer = (mybuffer *) high_priority_ring[optr];
    atomic_store_explicit(&high_priority_outptr, nptr, memory_order_release);
    if (!my_buffer_is_current(high_priority_buffer)) {
      release_my_buffer(high_priority_buffer);
      continue;
    }
    process_high_priority();
    release_my_buffer(high_priority_buffer);
  }
  return NULL;
}

static gpointer mic_line_thread(gpointer data) {
  t_print("mic_line_thread\n");
  mybuffer *mybuf;
  int nptr;
  //
  // Ideally, a mic sample buffer with 64 samples arrives
  // every 1333 usec, but they may come in bursts
  //
  while (1) {
#ifdef __APPLE__
    if (sem_wait_nointr(mic_line_sem) != 0) { continue; }
#else
    if (sem_wait_nointr(&mic_line_sem) != 0) { continue; }
#endif
    (void) atomic_load_explicit(&mic_inptr, memory_order_acquire);
    int outptr = atomic_load_explicit(&mic_outptr, memory_order_relaxed);
    nptr = outptr + 1;
    if (nptr >= MICRINGBUFLEN) { nptr = 0; }
    mybuf = (mybuffer *) mic_line_buffer[outptr];
    atomic_store_explicit(&mic_outptr, nptr, memory_order_release);
    // Discard packets still queued from a previous protocol generation.
    if (!my_buffer_is_current(mybuf)) {
      release_my_buffer(mybuf);
      continue;
    }
    process_mic_data(mybuf->buffer);
    release_my_buffer(mybuf);
  }
  return NULL;
}

//
// Despite the name, these "saturn post" routines are
// also used from within the new_protocol_thread
// to avoid code duplication. Their name stems from the
// fact that Rick first wrote them to support the XDMA
// interface.
//
void saturn_post_high_priority(mybuffer *buffer) {
  int iptr;
  int nptr;
  if (!atomic_load_explicit(&P2running, memory_order_acquire)) {
    release_my_buffer(buffer);
    return;
  }
  iptr = atomic_load_explicit(&high_priority_inptr, memory_order_relaxed);
  nptr = iptr + 1;
  if (nptr >= HPRIORINGBUFLEN) { nptr = 0; }
  if (nptr != atomic_load_explicit(&high_priority_outptr, memory_order_acquire)) {
    high_priority_ring[iptr] = buffer;
    atomic_store_explicit(&high_priority_inptr, nptr, memory_order_release);
#ifdef __APPLE__
    sem_post(high_priority_sem_buffer);
#else
    sem_post(&high_priority_sem_buffer);
#endif
  } else {
    t_print("%s: buffer overflow.\n", __func__);
    release_my_buffer(buffer);
  }
}

void saturn_post_micaudio(int bytesread, mybuffer *mybuf) {
  if (!atomic_load_explicit(&P2running, memory_order_acquire)) {
    release_my_buffer(mybuf);
    return;
  }
  if (mic_count < 0) {
    mic_count++;
    release_my_buffer(mybuf);
    return;
  }
  int iptr = atomic_load_explicit(&mic_inptr, memory_order_relaxed);
  int nptr = iptr + 1;
  if (nptr >= MICRINGBUFLEN) { nptr = 0; }
  if (nptr != atomic_load_explicit(&mic_outptr, memory_order_acquire)) {
    mic_line_buffer[iptr] = mybuf;
    atomic_store_explicit(&mic_inptr, nptr, memory_order_release);
#ifdef __APPLE__
    sem_post(mic_line_sem);
#else
    sem_post(&mic_line_sem);
#endif
  } else {
    t_print("%s: buffer overflow.\n", __func__);
    release_my_buffer(mybuf);
    // skip 16 mic buffers (21 msec)
    mic_count = -16;
  }
}


static inline void p2_iq_diag_update_peak(int ddc, int queued) {
  if (ddc < 0 || ddc >= MAX_DDC || queued <= 0) {
    return;
  }
  gint peak = g_atomic_int_get(&iq_diag_peak[ddc]);
  while (queued > peak &&
         !g_atomic_int_compare_and_exchange(&iq_diag_peak[ddc], peak, queued)) {
    peak = g_atomic_int_get(&iq_diag_peak[ddc]);
  }
}

void saturn_post_iq_data(int ddc, mybuffer *mybuf) {
  if (ddc < 0 || ddc >= MAX_DDC) {
    t_print("%s: invalid DDC(%d) seen!\n", __func__, ddc);
    release_my_buffer(mybuf);
    return;
  }
  if (!atomic_load_explicit(&P2running, memory_order_acquire)) {
    release_my_buffer(mybuf);
    return;
  }
  if (iq_count[ddc] < 0) {
    iq_count[ddc]++;
    release_my_buffer(mybuf);
    return;
  }
  //
  // Check sequence HERE
  //
  unsigned const char *buffer = mybuf->buffer;
  uint32_t sequence = ((uint32_t)buffer[0] << 24) | ((uint32_t)buffer[1] << 16) |
                      ((uint32_t)buffer[2] << 8) | (uint32_t)buffer[3];
  if (ddc_sequence[ddc] != sequence) {
    t_print("%s: DDC(%d) sequence error: expected %lu got %lu\n", __func__, ddc,
            (unsigned long) ddc_sequence[ddc], (unsigned long) sequence);
    // UDP loss is counted at socket ingress, before jitter buffering.  This
    // downstream check is diagnostic only because the jitter buffer may
    // intentionally trim or reorder packets.
    if ((uint32_t)(sequence - ddc_sequence[ddc]) < UINT32_C(0x80000000)) {
      ddc_sequence[ddc] = sequence + 1;
    }
  } else {
    ddc_sequence[ddc] = sequence + 1;
  }
  int iptr = atomic_load_explicit(&iq_inptr[ddc], memory_order_relaxed);
  int nptr = iptr + 1;
  if (nptr >= RXIQRINGBUFLEN) { nptr = 0; }
  if (nptr != atomic_load_explicit(&iq_outptr[ddc], memory_order_acquire)) {
    iq_buffer[ddc][iptr] = mybuf;
    atomic_store_explicit(&iq_inptr[ddc], nptr, memory_order_release);
    int queued = nptr - atomic_load_explicit(&iq_outptr[ddc], memory_order_acquire);
    if (queued < 0) {
      queued += RXIQRINGBUFLEN;
    }
    p2_iq_diag_update_peak(ddc, queued);
#ifdef __APPLE__
    sem_post(iq_sem[ddc]);
#else
    sem_post(&iq_sem[ddc]);
#endif
  } else {
    t_print("%s: DDC(%d) buffer overflow.\n", __func__, ddc);
    release_my_buffer(mybuf);
    // skip 128 incoming buffers
    iq_count[ddc] = -128;
  }
}

static gpointer iq_thread(gpointer data) {
  int ddc = GPOINTER_TO_INT(data);
  //
  // TEMPORARY: additional sequence check here
  //
  int nptr, optr;
  uint32_t sequence;
  uint32_t expected_sequence = 0;
  mybuffer *mybuf;
  const unsigned char *buffer;
  t_print("iq_thread: ddc=%d\n", ddc);
  //
  // At a regular pace, a buffer with 238 samples arrives
  // every 4960 usec at 48k and every 155 usec at 1536k,
  // but there may be bursts. Using Diversity the rate
  // is twice as high since 2 DDCs are packed into one
  // channel.
  //
  while (1) {
#ifdef __APPLE__
    if (sem_wait_nointr(iq_sem[ddc]) != 0) { continue; }
#else
    if (sem_wait_nointr(&iq_sem[ddc]) != 0) { continue; }
#endif
    (void) atomic_load_explicit(&iq_inptr[ddc], memory_order_acquire);
    optr = atomic_load_explicit(&iq_outptr[ddc], memory_order_relaxed);
    nptr = optr + 1;
    if (nptr >= RXIQRINGBUFLEN) { nptr = 0; }
    mybuf = (mybuffer *) iq_buffer[ddc][optr];
    atomic_store_explicit(&iq_outptr[ddc], nptr, memory_order_release);
    // Discard packets still queued from a previous protocol generation.
    if (!my_buffer_is_current(mybuf)) {
      release_my_buffer(mybuf);
      continue;
    }
    buffer = (unsigned char *) mybuf->buffer;
    //
    //  TEMP: perform additional sequence check
    //
    sequence = ((uint32_t)buffer[0] << 24) | ((uint32_t)buffer[1] << 16) |
               ((uint32_t)buffer[2] << 8) | (uint32_t)buffer[3];
    if (expected_sequence == 0) { expected_sequence = sequence; }
    if (sequence != expected_sequence) {
      t_print("%s: DDC(%d) sequence error: expected %lu got %lu\n", __func__, ddc,
              (unsigned long) expected_sequence, (unsigned long) sequence);
    }
    expected_sequence = sequence + 1;
    //
    //  Now comes the action table:
    //  for each DDC we have set up which action to be taken
    //  (and, possibly, for which receiver)
    //
    int action = rxcase[ddc];
    // PS and Diversity consume two complex samples per iteration. Check
    // the current action at consumption time, since it can change while
    // an otherwise valid datagram is queued.
    if ((action == RXACTION_PS || action == RXACTION_DIV) && (buffer[15] & 1)) {
      release_my_buffer(mybuf);
      continue;
    }
    switch (action) {
    case RXACTION_SKIP:
      break;
    case RXACTION_NORMAL:
      process_iq_data(buffer, receiver[rxid[ddc]],
                      p2_receiver_adc_assignment(ddc, receiver[rxid[ddc]]->adc));
      break;
    case RXACTION_PS:
      process_ps_iq_data(buffer);
      break;
    case RXACTION_DIV:
      process_div_iq_data(buffer);
      break;
    }
    release_my_buffer(mybuf);
  }
  return NULL;
}

static double p2_iq_sample_gain(const RECEIVER *rx) {
  if (protocol == NEW_PROTOCOL && rx != NULL && rx->sample_rate == 48000) {
    switch (device) {
    case NEW_DEVICE_HERMES:
      // Brick2 P2: 48 kHz delivers higher IQ amplitude (~+29 dB vs >=96 kHz).
      return 0.0354813389;  // -29 dB
    default:
      break;
    }
  }
  return 1.0;
}

static void process_iq_data(const unsigned char *buffer, RECEIVER *rx, int adc) {
  int b;
  int leftsample;
  int rightsample;
  double leftsampledouble;
  double rightsampledouble;
  int samplesperframe = ((buffer[14] & 0xFF) << 8) + (buffer[15] & 0xFF);
#ifdef P2IQDEBUG
  long long timestamp =
          ((long long)(buffer[4] & 0xFF) << 56)
          + ((long long)(buffer[5] & 0xFF) << 48)
          + ((long long)(buffer[6] & 0xFF) << 40)
          + ((long long)(buffer[7] & 0xFF) << 32)
          + ((long long)(buffer[8] & 0xFF) << 24)
          + ((long long)(buffer[9] & 0xFF) << 16)
          + ((long long)(buffer[10] & 0xFF) << 8)
          + ((long long)(buffer[11] & 0xFF));
  int bitspersample = ((buffer[12] & 0xFF) << 8) + (buffer[13] & 0xFF);
  t_print("%s: rx=%d bitspersample=%d samplesperframe=%d\n", __func__, rx->id, bitspersample, samplesperframe);
#endif
  b = 16;
  int i;
  for (i = 0; i < samplesperframe; i++) {
    // Sign-extend the high byte arithmetically, then add the lower bytes.
    leftsample   = ((int)(buffer[b++] ^ 0x80) - 0x80) * 65536;
    leftsample  += (int)((((unsigned char) buffer[b++]) << 8) & 0xFF00);
    leftsample  += (int)((unsigned char) buffer[b++] & 0xFF);
    rightsample  = ((int)(buffer[b++] ^ 0x80) - 0x80) * 65536;
    rightsample += (int)((((unsigned char) buffer[b++]) << 8) & 0xFF00);
    rightsample += (int)((unsigned char) buffer[b++] & 0xFF);
    if (leftsample >= P2_SOFT_ADC_OVF_POS_THRESHOLD ||
        leftsample <= P2_SOFT_ADC_OVF_NEG_THRESHOLD ||
        rightsample >= P2_SOFT_ADC_OVF_POS_THRESHOLD ||
        rightsample <= P2_SOFT_ADC_OVF_NEG_THRESHOLD) {
      if (adc == 1) {
        adc1_fs_ovl = 1;
      } else {
        adc0_fs_ovl = 1;
      }
    }
    // The "obscure" constant 1.1920928955078125E-7 is 1/(2^23)
    leftsampledouble = (double) leftsample * 1.1920928955078125E-7;
    rightsampledouble = (double) rightsample * 1.1920928955078125E-7;
    double iq_gain = p2_iq_sample_gain(rx);
    leftsampledouble *= iq_gain;
    rightsampledouble *= iq_gain;
    rx_add_iq_samples(rx, leftsampledouble, rightsampledouble);
  }
}

//
// This is the same as process_ps_iq_data except that add_div_iq_samples is called
// at the end
//
static void process_div_iq_data(const unsigned char *buffer) {
  int b;
  int leftsample0;
  int rightsample0;
  double leftsampledouble0;
  double rightsampledouble0;
  int leftsample1;
  int rightsample1;
  double leftsampledouble1;
  double rightsampledouble1;
  int samplesperframe = ((buffer[14] & 0xFF) << 8) + (buffer[15] & 0xFF);
#ifdef P2IQDEBUG
  long long timestamp =
          ((long long)(buffer[4] & 0xFF) << 56)
          + ((long long)(buffer[5] & 0xFF) << 48)
          + ((long long)(buffer[6] & 0xFF) << 40)
          + ((long long)(buffer[7] & 0xFF) << 32)
          + ((long long)(buffer[8] & 0xFF) << 24)
          + ((long long)(buffer[9] & 0xFF) << 16)
          + ((long long)(buffer[10] & 0xFF) << 8)
          + ((long long)(buffer[11] & 0xFF));
  int bitspersample = ((buffer[12] & 0xFF) << 8) + (buffer[13] & 0xFF);
  t_print("%s: rx=%d bitspersample=%d samplesperframe=%d\n", __func__, rx->id, bitspersample, samplesperframe);
#endif
  b = 16;
  int i;
  for (i = 0; i < samplesperframe; i += 2) {
    leftsample0   = ((int)(buffer[b++] ^ 0x80) - 0x80) * 65536;
    leftsample0  += (int)((((unsigned char) buffer[b++]) << 8) & 0xFF00);
    leftsample0  += (int)((unsigned char) buffer[b++] & 0xFF);
    rightsample0  = ((int)(buffer[b++] ^ 0x80) - 0x80) * 65536;
    rightsample0 += (int)((((unsigned char) buffer[b++]) << 8) & 0xFF00);
    rightsample0 += (int)((unsigned char) buffer[b++] & 0xFF);
    if (leftsample0 >= P2_SOFT_ADC_OVF_POS_THRESHOLD ||
        leftsample0 <= P2_SOFT_ADC_OVF_NEG_THRESHOLD ||
        rightsample0 >= P2_SOFT_ADC_OVF_POS_THRESHOLD ||
        rightsample0 <= P2_SOFT_ADC_OVF_NEG_THRESHOLD) {
      adc0_fs_ovl = 1;
    }
    leftsampledouble0 = (double) leftsample0 * 1.1920928955078125E-7;
    rightsampledouble0 = (double) rightsample0 * 1.1920928955078125E-7;
    leftsample1   = ((int)(buffer[b++] ^ 0x80) - 0x80) * 65536;
    leftsample1  += (int)((((unsigned char) buffer[b++]) << 8) & 0xFF00);
    leftsample1  += (int)((unsigned char) buffer[b++] & 0xFF);
    rightsample1  = ((int)(buffer[b++] ^ 0x80) - 0x80) * 65536;
    rightsample1 += (int)((((unsigned char) buffer[b++]) << 8) & 0xFF00);
    rightsample1 += (int)((unsigned char) buffer[b++] & 0xFF);
    if (leftsample1 >= P2_SOFT_ADC_OVF_POS_THRESHOLD ||
        leftsample1 <= P2_SOFT_ADC_OVF_NEG_THRESHOLD ||
        rightsample1 >= P2_SOFT_ADC_OVF_POS_THRESHOLD ||
        rightsample1 <= P2_SOFT_ADC_OVF_NEG_THRESHOLD) {
      adc1_fs_ovl = 1;
    }
    leftsampledouble1 = (double) leftsample1 * 1.1920928955078125E-7;
    rightsampledouble1 = (double) rightsample1 * 1.1920928955078125E-7;
    double iq_gain = p2_iq_sample_gain(receiver[0]);
    leftsampledouble0 *= iq_gain;
    rightsampledouble0 *= iq_gain;
    leftsampledouble1 *= iq_gain;
    rightsampledouble1 *= iq_gain;
    rx_add_div_iq_samples(receiver[0], leftsampledouble0, rightsampledouble0, leftsampledouble1, rightsampledouble1);
    //
    // if both receivers share the sample rate, we can feed data to RX2
    //
    if (receivers > 1 && (receiver[0]->sample_rate == receiver[1]->sample_rate)) {
      rx_add_iq_samples(receiver[1], leftsampledouble1, rightsampledouble1);
    }
  }
}

static void process_ps_iq_data(const unsigned char *buffer) {
  int samplesperframe;
  int b;
  int leftsample0;
  int rightsample0;
  double leftsampledouble0;
  double rightsampledouble0;
  int leftsample1;
  int rightsample1;
  double leftsampledouble1;
  double rightsampledouble1;
  samplesperframe = ((buffer[14] & 0xFF) << 8) + (buffer[15] & 0xFF);
#ifdef P2IQDEBUG
  long long timestamp =
          ((long long)(buffer[4] & 0xFF) << 56)
          + ((long long)(buffer[5] & 0xFF) << 48)
          + ((long long)(buffer[6] & 0xFF) << 40)
          + ((long long)(buffer[7] & 0xFF) << 32)
          + ((long long)(buffer[8] & 0xFF) << 24)
          + ((long long)(buffer[9] & 0xFF) << 16)
          + ((long long)(buffer[10] & 0xFF) << 8)
          + ((long long)(buffer[11] & 0xFF));
  int bitspersample = ((buffer[12] & 0xFF) << 8) + (buffer[13] & 0xFF);
  t_print("%s: rx=%d bitspersample=%d samplesperframe=%d\n", __func__, rx->id, bitspersample, samplesperframe);
#endif
  b = 16;
  int i;
  for (i = 0; i < samplesperframe; i += 2) {
    leftsample0   = ((int)(buffer[b++] ^ 0x80) - 0x80) * 65536;
    leftsample0  += (int)((((unsigned char) buffer[b++]) << 8) & 0xFF00);
    leftsample0  += (int)((unsigned char) buffer[b++] & 0xFF);
    rightsample0  = ((int)(buffer[b++] ^ 0x80) - 0x80) * 65536;
    rightsample0 += (int)((((unsigned char) buffer[b++]) << 8) & 0xFF00);
    rightsample0 += (int)((unsigned char) buffer[b++] & 0xFF);
    leftsampledouble0 = (double) leftsample0 * 1.1920928955078125E-7;
    rightsampledouble0 = (double) rightsample0 * 1.1920928955078125E-7;
    leftsample1   = ((int)(buffer[b++] ^ 0x80) - 0x80) * 65536;
    leftsample1  += (int)((((unsigned char) buffer[b++]) << 8) & 0xFF00);
    leftsample1  += (int)((unsigned char) buffer[b++] & 0xFF);
    rightsample1  = ((int)(buffer[b++] ^ 0x80) - 0x80) * 65536;
    rightsample1 += (int)((((unsigned char) buffer[b++]) << 8) & 0xFF00);
    rightsample1 += (int)((unsigned char) buffer[b++] & 0xFF);
    leftsampledouble1 = (double) leftsample1 * 1.1920928955078125E-7;
    rightsampledouble1 = (double) rightsample1 * 1.1920928955078125E-7;
    tx_add_ps_iq_samples(transmitter, leftsampledouble1, rightsampledouble1, leftsampledouble0, rightsampledouble0);
    //t_print("%06x,%06x %06x,%06x\n",leftsample0,rightsample0,leftsample1,rightsample1);
#if defined(DUMP_TX_DATA)
    if ((DUMP_TX_DATA == DUMP_TXFDBK) && (rxiq_count < 1000000)) {
      rxiqi[rxiq_count] = leftsample1;
      rxiqq[rxiq_count] = rightsample1;
      rxiq_count++;
    }
    if ((DUMP_TX_DATA == DUMP_RXFDBK) && (rxiq_count < 1000000)) {
      rxiqi[rxiq_count] = leftsample0;
      rxiqq[rxiq_count] = rightsample0;
      rxiq_count++;
    }
#endif
  }
}

// Only the high-priority consumer owns this sequence state. The buffer
// generation changes on a protocol restart, so accept the first status
// of each session regardless of its initial sequence number.
static int p2_high_priority_accept_sequence(uint32_t sequence, uint32_t generation, int owner) {
  static int last_owner = -1;
  static uint32_t last_generation;
  static uint32_t expected;
  if (owner == last_owner && generation == last_generation) {
    if (sequence != expected) {
      t_print("HighPrio SeqErr Expected=%lu Seen=%lu\n",
              (unsigned long)expected, (unsigned long)sequence);
      // UDP loss is counted once at socket ingress. Do not apply an old
      // status packet to PTT, paddles, TX inhibit or auto-tune.
      if (sequence - expected >= UINT32_C(0x80000000)) {
        return 0;
      }
    }
  } else {
    last_owner = owner;
    last_generation = generation;
  }
  expected = sequence + 1;
  return 1;
}

static void process_high_priority(void) {
  unsigned long sequence;
  int previous_ptt;
  int previous_dot;
  int previous_dash;
  unsigned int val;
  int data;
  int radio_cw;
  //
  // variable used to manage analog inputs. The accumulators
  // record the value*16
  //
  static unsigned int fwd_acc = 0;
  static unsigned int rev_acc = 0;
  static unsigned int ex_acc = 0;
  static unsigned int adc0_acc = 0;
  static unsigned int adc1_acc = 0;
  const unsigned char *buffer = high_priority_buffer->buffer;
  sequence = ((uint32_t)buffer[0] << 24) | ((uint32_t)buffer[1] << 16) |
             ((uint32_t)buffer[2] << 8) | (uint32_t)buffer[3];
  if (!p2_high_priority_accept_sequence((uint32_t)sequence,
                                        high_priority_buffer->generation,
                                        high_priority_buffer->owner)) {
    return;
  }
  previous_ptt = radio_ptt;
  previous_dot = radio_dot;
  previous_dash = radio_dash;
  radio_ptt  = (buffer[4]) & 0x01;
  radio_dot  = (buffer[4] >> 1) & 0x01;
  radio_dash = (buffer[4] >> 2) & 0x01;
  if (previous_ptt != radio_ptt) {
    t_print("%s: P2 PTT change prev=%d new=%d byte4=0x%02X seq=%lu dot=%d dash=%d\n",
            __func__,
            previous_ptt,
            radio_ptt,
            buffer[4],
            sequence,
            radio_dot,
            radio_dash);
  }
  //
  // Do this as fast as possible in case of a RX/TX  transition
  // induced by the radio (in case different RX/TX settings
  // are valid for Ant1/2/3). With the latest (Jan. 2024) protocol
  // and firmware update, there is a 'real' solution to this problem,
  // the this mechanism is kept for all those radios which do not yet
  // have an updated firmware.
  //
  if (previous_ptt == 0 && radio_ptt == 1) {
    // Reasserted hardware PTT must stop a pending graceful OFF before
    // the next microphone samples enter the TX audio pipeline.
    tx_off_cancel();
    new_protocol_high_priority();
  }
  /*
   * The P2 DUC reports underflow while its TX FIFO is initially filling.
   * Ignore that expected transition state and arm underflow reporting only
   * after a TX status packet has shown a filled/non-underflowing FIFO.
   */
  int xmit = radio_is_transmitting() | radio_ptt;
  int fifo_underrun = (buffer[4] & 0x20) != 0;
  int fifo_overrun = (buffer[4] & 0x40) != 0;
  if (!xmit) {
    p2_tx_fifo_armed = 0;
    p2_tx_fifo_underrun_reported = 0;
    p2_tx_fifo_overrun_reported = 0;
  } else {
    if (!fifo_underrun) {
      p2_tx_fifo_armed = 1;
    } else if (p2_tx_fifo_armed) {
      tx_fifo_underrun = 1;
      if (!p2_tx_fifo_underrun_reported) {
        uint64_t queued = atomic_load_explicit(&txiq_blocks_queued, memory_order_acquire);
        uint64_t sent = atomic_load_explicit(&txiq_blocks_sent, memory_order_acquire);
        t_print("%s: P2 TX FIFO underrun byte4=0x%02X seq=%lu queued=%llu sent=%llu pending=%llu txiq_count=%d\n",
                __func__, buffer[4], sequence,
                (unsigned long long) queued,
                (unsigned long long) sent,
                (unsigned long long)(queued - sent),
                atomic_load_explicit(&txiq_count, memory_order_acquire));
        p2_tx_fifo_underrun_reported = 1;
      }
    }
    if (fifo_overrun) {
      tx_fifo_overrun = 1;
      if (!p2_tx_fifo_overrun_reported) {
        uint64_t queued = atomic_load_explicit(&txiq_blocks_queued, memory_order_acquire);
        uint64_t sent = atomic_load_explicit(&txiq_blocks_sent, memory_order_acquire);
        t_print("%s: P2 TX FIFO overrun byte4=0x%02X seq=%lu queued=%llu sent=%llu pending=%llu txiq_count=%d\n",
                __func__, buffer[4], sequence,
                (unsigned long long) queued,
                (unsigned long long) sent,
                (unsigned long long)(queued - sent),
                atomic_load_explicit(&txiq_count, memory_order_acquire));
        p2_tx_fifo_overrun_reported = 1;
      }
    }
  }
  adc0_p_ovl |= buffer[5] & 0x01;
  adc1_p_ovl |= ((buffer[5] & 0x02) >> 1);
  if ((buffer[5] & 0x03) != 0) {
    t_print("%s: ADC overload flags buffer[5]=0x%02X adc0=%d adc1=%d\n",
            __func__,
            buffer[5],
            buffer[5] & 0x01,
            (buffer[5] & 0x02) >> 1);
  }
  //
  // During RX, HighPrio packets arrive every 50 msec
  // During TX, HighPrio packets arrive every    msec
  //
  // Since the analog data is used during TX only, we
  // can make a moving average with 16 values, and
  // take a max value with 100 values.
  //
  val = ((buffer[6] & 0xFF) << 8) | (buffer[7] & 0xFF);
  ex_acc = (15 * ex_acc) / 16  + val;
  val = ((buffer[14] & 0xFF) << 8) | (buffer[15] & 0xFF);
  fwd_acc = (15 * fwd_acc) / 16 + val;
  val = ((buffer[22] & 0xFF) << 8) | (buffer[23] & 0xFF);
  rev_acc = (15 * rev_acc) / 16 + val;
  val = ((buffer[55] & 0xFF) << 8) | (buffer[56] & 0xFF);
  adc1_acc = (15 * adc1_acc) / 16 + val;
  val = ((buffer[57] & 0xFF) << 8) | (buffer[58] & 0xFF);
  adc0_acc = (15 * adc0_acc) / 16 + val;
  exciter_power = ex_acc / 16;
  alex_forward_power = fwd_acc / 16;
  alex_reverse_power = rev_acc / 16;
  ADC0 = adc0_acc / 16;
  ADC1 = adc1_acc / 16;
  //
  // Stops CAT cw transmission if radio reports "CW action"
  //
  radio_cw = 0;
  if (device == NEW_DEVICE_ORION2 || device == NEW_DEVICE_SATURN) {
    //
    // These devices reflect a "keyer CW input" in bit 3 of byte59
    // and this is active-high (!)
    radio_cw = buffer[59] & 0x08;
  }
  if (radio_dash || radio_dot || radio_cw) {
    //
    // If currently a CAT or Keyer CW transmission is running,
    // clear CAT/MIDI_cw_is_active to re-enable "CW handled in radio"
    //
    if (atomic_load_explicit(&CAT_cw_is_active, memory_order_acquire) ||
        atomic_load_explicit(&MIDI_cw_is_active, memory_order_acquire)) {
      atomic_store_explicit(&CAT_cw_is_active, 0, memory_order_release);
      atomic_store_explicit(&MIDI_cw_is_active, 0, memory_order_release);
      new_protocol_transmit_specific();
    }
    cw_key_hit = 1;
  }
  if (!cw_keyer_internal) {
    if (radio_dash != previous_dash) { keyer_event(0, radio_dash); }
    if (radio_dot  != previous_dot) { keyer_event(1, radio_dot); }
  }
  if (previous_ptt != radio_ptt) {
    t_print("%s: queue ext_mox_update(%d) from P2 PTT\n",
            __func__,
            radio_ptt);
    g_idle_add(ext_mox_update, GINT_TO_POINTER(radio_ptt));
  }
  if (enable_tx_inhibit) {
    if (device == NEW_DEVICE_ORION2  || device == NEW_DEVICE_SATURN) {
      data = (buffer[59] >> 1) & 0x01;   // use IO5 (active=0) on Anan-7000/8000/G2
    } else {
      data = buffer[59] & 0x01;          // use IO4 (active=0) on all other gear
    }
    radio_set_hardware_tx_inhibit(data == 0);
  } else {
    radio_set_hardware_tx_inhibit(0);
  }
  if (enable_auto_tune) {
    data = (buffer[59] >> 2) & 0x01;  // use IO6 (active=0)
    atomic_store_explicit(&auto_tune_end, data, memory_order_release);
    if (data == 0 && !atomic_load_explicit(&auto_tune_flag, memory_order_acquire)) {
      radio_start_auto_tune();
    }
  } else {
    atomic_store_explicit(&auto_tune_end, 1, memory_order_release);
  }
}

static void process_mic_data(const unsigned char *buffer) {
  uint32_t sequence;
  int b;
  int i;
  float fsample;
  sequence = ((uint32_t)buffer[0] << 24) | ((uint32_t)buffer[1] << 16) |
             ((uint32_t)buffer[2] << 8) | (uint32_t)buffer[3];
  if (sequence != micsamples_sequence) {
    t_print("MicSample SeqErr Expected=%lu Seen=%lu\n",
            (unsigned long) micsamples_sequence, (unsigned long) sequence);
    // UDP loss is counted once at socket ingress.
    if ((uint32_t)(sequence - micsamples_sequence) < UINT32_C(0x80000000)) {
      micsamples_sequence = sequence + 1;
    }
  } else {
    micsamples_sequence = sequence + 1;
  }
  b = 4;
  for (i = 0; i < MIC_SAMPLES; i++) {
    short sample = (short)(buffer[b++] << 8);
    sample |= (short)(buffer[b++] & 0xFF);
    //
    // If PTT comes from the radio, possibly use audio from BOTH sources
    // we just add on since in most cases, only one souce will be "active"
    //
    if (radio_ptt) {
      fsample = (float) sample * 0.00003051;
      if (transmitter->local_microphone) { fsample +=  audio_get_next_mic_sample(); }
    } else {
      fsample = transmitter->local_microphone ? audio_get_next_mic_sample() : (float) sample * 0.00003051;
    }
    tx_add_mic_sample(transmitter, fsample);
  }
}

void new_protocol_cw_audio_samples(short left_audio_sample, short right_audio_sample) {
  int txmode = vfo_get_tx_mode();
  if (radio_is_transmitting() && (txmode == modeCWU || txmode == modeCWL)) {
    //
    // Only process samples if transmitting in CW
    //
    pthread_mutex_lock(&send_rxaudio_mutex);
    if (rxaudio_count < 0) {
      rxaudio_count++;
      pthread_mutex_unlock(&send_rxaudio_mutex);
      return;
    }
    if (!rxaudio_flag) {
      //
      // First time we arrive here after a RX->TX(CW) transition:
      // set the "drain" flag, wait until buffer is drained,
      // then clear the flag.
      // This is done to start CW TX with an "empty" buffer in order
      // to minimize CW side tone latency (17 msec measured on my ANAN-7000).
      //
      atomic_store_explicit(&rxaudio_drain, 1, memory_order_release);
      while (atomic_load_explicit(&P2running, memory_order_acquire) &&
             atomic_load_explicit(&rxaudio_inptr, memory_order_acquire) !=
             atomic_load_explicit(&rxaudio_outptr, memory_order_acquire)) { usleep(1000); }
      atomic_store_explicit(&rxaudio_drain, 0, memory_order_release);
      if (!atomic_load_explicit(&P2running, memory_order_acquire)) {
        pthread_mutex_unlock(&send_rxaudio_mutex);
        return;
      }
      rxaudio_flag = 1;
    }
    int inptr = atomic_load_explicit(&rxaudio_inptr, memory_order_relaxed);
    int iptr = inptr + 4 * rxaudio_count;
    RXAUDIORINGBUF[iptr++] = (left_audio_sample  >> 8) & 0xFF;
    RXAUDIORINGBUF[iptr++] = (left_audio_sample) & 0xFF;
    RXAUDIORINGBUF[iptr++] = (right_audio_sample >> 8) & 0xFF;
    RXAUDIORINGBUF[iptr++] = (right_audio_sample) & 0xFF;
    rxaudio_count++;
    if (rxaudio_count >= 64) {
      int nptr = inptr + 256;
      if (nptr >= RXAUDIORINGBUFLEN) { nptr = 0; }
      if (nptr != atomic_load_explicit(&rxaudio_outptr, memory_order_acquire)) {
        atomic_store_explicit(&rxaudio_inptr, nptr, memory_order_release);
#ifdef __APPLE__
        sem_post(rxaudio_sem);
#else
        sem_post(&rxaudio_sem);
#endif
        rxaudio_count = 0;
      } else {
        t_print("%s: buffer overflow\n", __func__);
        // skip some audio samples
        rxaudio_count = -4096;
      }
    }
    pthread_mutex_unlock(&send_rxaudio_mutex);
  }
}

void new_protocol_audio_samples(short left_audio_sample, short right_audio_sample) {
  int txmode = vfo_get_tx_mode();
  //
  // Only process samples if NOT transmitting in CW
  //
  if (radio_is_transmitting() && (txmode == modeCWU || txmode == modeCWL)) { return; }
  pthread_mutex_lock(&send_rxaudio_mutex);
  if (rxaudio_count < 0) {
    rxaudio_count++;
    pthread_mutex_unlock(&send_rxaudio_mutex);
    return;
  }
  if (rxaudio_flag) {
    //
    // First time we arrive here after a TX(CW)->RX transition:
    // no need to drain the audio buffer since it should not
    // be overly full, and low latency does not matter that
    // much when RX-ing.
    //
    rxaudio_flag = 0;
  }
  int inptr = atomic_load_explicit(&rxaudio_inptr, memory_order_relaxed);
  int iptr = inptr + 4 * rxaudio_count;
  RXAUDIORINGBUF[iptr++] = (left_audio_sample  >> 8) & 0xFF;
  RXAUDIORINGBUF[iptr++] = (left_audio_sample) & 0xFF;
  RXAUDIORINGBUF[iptr++] = (right_audio_sample >> 8) & 0xFF;
  RXAUDIORINGBUF[iptr++] = (right_audio_sample) & 0xFF;
  rxaudio_count++;
  if (rxaudio_count >= 64) {
    int nptr = inptr + 256;
    if (nptr >= RXAUDIORINGBUFLEN) { nptr = 0; }
    if (nptr != atomic_load_explicit(&rxaudio_outptr, memory_order_acquire)) {
      atomic_store_explicit(&rxaudio_inptr, nptr, memory_order_release);
#ifdef __APPLE__
      sem_post(rxaudio_sem);
#else
      sem_post(&rxaudio_sem);
#endif
      rxaudio_count = 0;
    } else {
      t_print("%s: buffer overflow\n", __func__);
      // skip some audio samples
      rxaudio_count = -4096;
    }
  }
  pthread_mutex_unlock(&send_rxaudio_mutex);
}

void new_protocol_iq_samples(int isample, int qsample) {
  int count = atomic_load_explicit(&txiq_count, memory_order_relaxed);
  if (count < 0) {
    atomic_store_explicit(&txiq_count, count + 1, memory_order_relaxed);
    return;
  }
#if defined(DUMP_TX_DATA)
  if ((DUMP_TX_DATA == DUMP_TXIQ) && (rxiq_count < 1000000)) {
    rxiqi[rxiq_count] = isample;
    rxiqq[rxiq_count] = qsample;
    rxiq_count++;
  }
#endif
  int inptr = atomic_load_explicit(&txiq_inptr, memory_order_relaxed);
  int iptr = inptr + 6 * count;
  TXIQRINGBUF[iptr++] = (isample >> 16) & 0xFF;
  TXIQRINGBUF[iptr++] = (isample >>  8) & 0xFF;
  TXIQRINGBUF[iptr++] = (isample) & 0xFF;
  TXIQRINGBUF[iptr++] = (qsample >> 16) & 0xFF;
  TXIQRINGBUF[iptr++] = (qsample >>  8) & 0xFF;
  TXIQRINGBUF[iptr++] = (qsample) & 0xFF;
  count++;
  atomic_store_explicit(&txiq_count, count, memory_order_relaxed);
  if (count >= 240) {
    int nptr = inptr + 1440;
    if (nptr >= TXIQRINGBUFLEN) { nptr = 0; }
    if (nptr != atomic_load_explicit(&txiq_outptr, memory_order_acquire)) {
      atomic_store_explicit(&txiq_inptr, nptr, memory_order_release);
      atomic_store_explicit(&txiq_count, 0, memory_order_relaxed);
      (void) atomic_fetch_add_explicit(&txiq_blocks_queued, 1, memory_order_release);
#ifdef __APPLE__
      sem_post(txiq_sem);
#else
      sem_post(&txiq_sem);
#endif
    } else {
      t_print("%s: output buffer overflow\n", __func__);
      // skip 4800 samples ( 25 msec @ 192k )
      atomic_store_explicit(&txiq_count, -4800, memory_order_relaxed);
    }
  }
}

uint64_t new_protocol_tx_fence_begin(void) {
  if (!atomic_load_explicit(&P2running, memory_order_acquire) || !radio_is_transmitting() ||
      atomic_load_explicit(&txiq_count, memory_order_acquire) < 0) {
    return 0;
  }
  // First close a partially filled packet, then append one complete
  // zero packet. The returned fence therefore follows every speech
  // sample and leaves no partial packet behind in the host ring.
  int count = atomic_load_explicit(&txiq_count, memory_order_acquire);
  int zeros = count == 0 ? 0 : 240 - count;
  zeros += 240;
  for (int i = 0; i < zeros; i++) {
    new_protocol_iq_samples(0, 0);
    if (atomic_load_explicit(&txiq_count, memory_order_acquire) < 0) {
      return 0;
    }
  }
  if (atomic_load_explicit(&txiq_count, memory_order_acquire) != 0) {
    return 0;
  }
  return atomic_load_explicit(&txiq_blocks_queued, memory_order_acquire);
}

int new_protocol_tx_fence_complete(uint64_t fence) {
  if (fence == 0) {
    return 0;
  }
  return atomic_load_explicit(&txiq_blocks_sent, memory_order_acquire) >= fence;
}

// cppcheck-suppress constParameterCallback
void *new_protocol_timer_thread(void *arg) {
  //
  // Periodically send HighPriority as well as General packets.
  // A general packet is, for example,
  // required if the band changes (band->disblePA), and HighPrio
  // packets are necessary at very many instances when changing
  // something in the menus, and then a small delay does no harm
  //
  // Of course, in time-critical situations (RX-TX transition etc.)
  // it is still possible to explicitly send a packet.
  //
  // We send high prio packets every 100 msec
  //         RX spec   packets every 200 msec
  //         TX spec   packets every 200 msec
  //         General   packets every 800 msec
  //
  // This function is to be made obsolete by calling
  // schedule_XXXXX() whenever a state variable has changed
  //
  int cycling = 0;
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  ts.tv_nsec += 100000000;                      // wait for things to settle down
  if (ts.tv_nsec >= 1000000000) {
    ts.tv_nsec -= 1000000000;
    ts.tv_sec++;
  }
  clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
  while (atomic_load_explicit(&P2running, memory_order_acquire)) {
    cycling++;
    switch (cycling) {
    case 1:
    case 3:
    case 5:
    case 7:
      new_protocol_transmit_specific();       // every 200 msec
      new_protocol_high_priority();           // every 100 msec
      break;
    case 2:
    case 4:
    case 6:
      new_protocol_receive_specific();        // every 200 msec
      new_protocol_high_priority();           // every 100 msec
      break;
    case 8:
      new_protocol_general();                 // every 800 msec
      new_protocol_receive_specific();        // every 200 msec
      new_protocol_high_priority();           // every 100 msec
      cycling = 0;
      break;
    }
    ts.tv_nsec += 100000000;
    if (ts.tv_nsec >= 1000000000) {
      ts.tv_nsec -= 1000000000;
      ts.tv_sec++;
    }
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
  }
  return NULL;
}
