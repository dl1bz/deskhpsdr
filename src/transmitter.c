/* Copyright (C)
* 2017 - John Melton, G0ORX/N6LYT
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
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wdsp.h>

#include "wdsp_analyzer_modes.h"

#include "band.h"
#include "bandstack.h"
#include "channel.h"
#include "main.h"
#include "receiver.h"
#include "meter.h"
#include "filter.h"
#include "mode.h"
#include "property.h"
#include "radio.h"
#include "vfo.h"
#include "vox.h"
#include "meter.h"
#include "toolbar.h"
#include "tx_off.h"
#include "tx_panadapter.h"
#include "appearance.h"
#include "waterfall.h"
#include "receiver.h"
#include "transmitter.h"
#include "new_protocol.h"
#include "old_protocol.h"
#include "ps_menu.h"
#include "audio.h"
#include "tci_audio.h"
#include "ext.h"
#include "sliders.h"
#ifdef USBOZY
  #include "ozyio.h"
#endif
#include "sintab.h"
#include "message.h"
#include "toolset.h"
#include "voice_keyer.h"
#include "rtty_engine.h"

#define min(x,y) (x<y?x:y)
#define max(x,y) (x<y?y:x)

// #define WDSPTXDEBUG

//
// CW pulses are timed by the heart-beat of the mic samples.
// Other parts of the program may produce CW RF pulses by manipulating
// these global variables:
//
// cw_key_up/cw_key_down: set number of samples for next key-down/key-up sequence
//                        Any of these variable will only be set from outside if
//                        both have value 0.
// cw_not_ready:          set to 0 if transmitting in CW mode. This is used to
//                        abort pending CAT CW messages if MOX or MODE is switched
//                        manually.
int cw_key_up = 0;
int cw_key_down = 0;
int cw_not_ready = 1;

// Monitor the TX audio locally. POST monitors the processed WDSP TX output;
// PRE monitors the effective WDSP input after Mic PreAmp and Mic Gain.
static _Atomic int mon_enabled = 0;
static _Atomic int tx_monitor_post = 1;
static _Atomic double tx_monitor_gain = 0.5;
static _Atomic int rtty_sidetone_level = 0; // 0..100 percent, 0 = off

double ctcss_frequencies[CTCSS_FREQUENCIES] = {
  67.0,  71.9,  74.4,  77.0,  79.7,  82.5,  85.4,  88.5,  91.5,  94.8,
  97.4, 100.0, 103.5, 107.2, 110.9, 114.8, 118.8, 123.0, 127.3, 131.8,
  136.5, 141.3, 146.2, 151.4, 156.7, 162.2, 167.9, 173.8, 179.9, 186.2,
  192.8, 203.5, 210.7, 218.1, 225.7, 233.6, 241.8, 250.3
};

//
// static variables for the sine tone generators
//
static int p1radio = 0, p2radio = 0; // sine tone to the radio
static int p1local = 0, p2local = 0; // sine tone to local audio

static gboolean close_cb(GtkWidget *widget, GdkEvent *event, gpointer data) {
  (void)widget;
  (void)event;
  (void)data;
  // there is nothing to clean up
  return TRUE;
}

static void tx_dialog_destroy_cb(GtkWidget *widget, gpointer data) {
  TRANSMITTER *tx = (TRANSMITTER *)data;
  if (tx != NULL && tx->dialog == widget) {
    tx->dialog = NULL;
  }
}

static void tx_levels_destroy_cb(GtkWidget *widget, gpointer data) {
  TRANSMITTER *tx = (TRANSMITTER *)data;
  if (tx != NULL && tx->levels_dialog == widget) {
    tx->levels_dialog = NULL;
  }
}

#if defined (__clang__)
static inline long q_round(double x, double gain) {
  return __builtin_lrint(x * gain);
}
#endif

static int clear_out_of_band_warning(gpointer data) {
  //
  // One-shot timer for clearing the "Out of band" message
  // in the VFO bar
  //
  TRANSMITTER *tx = (TRANSMITTER *) data;
  tx->out_of_band = 0;
  g_idle_add(ext_vfo_update, NULL);
  return G_SOURCE_REMOVE;
}

///////////////////////////////////////////////////////////////////////////
// Sine tone generator based on phase words that are
// passed as an argument. The phase (value 0-256) is encoded in
// two integers (in the range 0-255) as
//
// phase = p1 + p2/256
//
// and the sine value is obtained from the table by linear
// interpolateion
//
// sine := sintab[p1] + p2*(sintab(p1+1)-sintab(p2))/256.0
//
// and the phase word is updated, depending on the frequency f, as
//
// p1 := p1 + (256*f)/48000
// p2 := p2 + (256*f)%48000
//
///////////////////////////////////////////////////////////////////////////
// The idea of this sine generator is
// - it does not depend on an external sin function
// - it does not do much floating point
// - many sine generators can run in parallel, with their "own"
//   phase words and frequencies
// - the phase is always continuous, even if there are frequency jumps
///////////////////////////////////////////////////////////////////////////

static float sine_generator(int *phase1, int *phase2, int freq) {
  register float val, s, d;
  register int p1 = *phase1;
  register int p2 = *phase2;
  register int32_t f256 = freq * 256; // so we know 256*freq won't overflow
  s = sintab[p1];
  d = sintab[p1 + 1] - s;
  val = s + p2 * d * 0.00390625; // 1/256
  p1 += f256 / 48000;
  p2 += ((f256 % 48000) * 256) / 48000;
  // correct overflows in fractional and integer phase to keep
  // p1,p2 within bounds
  if (p2 > 255) {
    p2 -= 256;
    p1++;
  }
  if (p1 > 255) {
    p1 -= 256;
  }
  *phase1 = p1;
  *phase2 = p2;
  return val;
}

void tx_set_out_of_band(TRANSMITTER *tx) {
  //
  // Print "Out of band" warning message in the VFO bar
  // and clear it after 1 second.
  //
  tx->out_of_band = 1;
  g_idle_add(ext_vfo_update, NULL);
  tx->out_of_band_timer_id = gdk_threads_add_timeout_full(G_PRIORITY_HIGH_IDLE, 1000,
    clear_out_of_band_warning, tx, NULL);
}

static void init_audio_ramp(double *ramp, int width) {
  //
  // This is for the sidetone, we use a raised cosine ramp
  //
  for (int i = 0; i <= width; i++) {
    double y = (double) i * 3.1415926535897932 / ((double) width);  // between 0 and Pi
    ramp[i] = 0.5 * (1.0 - cos(y));
  }
}

static void init_dl1ycf_ramp(double *ramp, int width) {
  //
  // ========================================================================
  //
  // Calculate a "DL1YCF" ramp
  // -------------------------
  //
  // The "black magic" in the coefficients comes from optimizing them
  // against the spectral pollution of a string of dots,
  // namely with ramp width 7 msec for CW speed  5 - 15 wpm
  //        and  ramp width 8 msec for CW speed 16 - 32 wpm
  //        and  ramp width 9 msec for CW speed 33 - 40 wpm
  //
  // such that the spectra meet ARRL's "clean signal initiative" requirement
  // for the maximum peak strength at frequencies with a distance to the
  // carrier that is larger than an offset, namely
  //
  //  -20 dBc for offsets >   90 Hz
  //  -40 dBc for offsets >  150 Hz
  //  -60 dBc for offsets >  338 Hz
  //
  // and is also meets the extended DL1YCF criteria which restrict spectral
  // pollution at larger offsets, namely
  //
  //  -80 dBc for offsets >  600 Hz
  // -100 dBc for offsets >  900 Hz
  // -120 dBc for offsets > 1200 Hz
  //
  // ========================================================================
  //
  // Output: ramp[0] ... ramp[width] contain numbers
  // that smoothly grow from zero to one.
  // (yes, the length of the ramp is width+1)
  //
  for (int i = 0; i <= width; i++) {
    double y = (double) i / ((double) width);           // between 0 and 1
    double y2  = y * 6.2831853071795864769252867665590;  //  2 Pi y
    double y4  = y2 + y2;                                //  4 Pi y
    double y6  = y4 + y2;                                //  6 Pi y
    double y8  = y4 + y4;                                //  8 Pi y
    double y10 = y4 + y6;                                // 10 Pi y
    ramp[i] = y - 0.12182865361171612    * sin(y2)
              - 0.018557469249199286   * sin(y4)
              - 0.0009378783245428506  * sin(y6)
              + 0.0008567571519403228  * sin(y8)
              + 0.00018706912431472442 * sin(y10);
  }
}

void tx_set_ramps(TRANSMITTER *tx) {
  //t_print("%s: new width=%d\n", __func__, cw_ramp_width);
  //
  // Calculate a new CW ramp. This may be called from the CW menu
  // if the ramp width changes.
  //
  g_mutex_lock(&tx->cw_ramp_mutex);
  //
  // For the side tone, a RaisedCosine profile with a width of 5 msec
  // seems to be standard.
  //
  if (tx->cw_ramp_audio) { g_free(tx->cw_ramp_audio); }
  tx->cw_ramp_audio_ptr = 0;
  tx->cw_ramp_audio_len = 240;
  tx->cw_ramp_audio = g_new(double, tx->cw_ramp_audio_len + 1);
  init_audio_ramp(tx->cw_ramp_audio, tx->cw_ramp_audio_len);
  //
  // For the RF pulse envelope, use a BlackmanHarris ramp with a
  // user-specified width
  //
  if (tx->cw_ramp_rf) { g_free(tx->cw_ramp_rf); }
  tx->cw_ramp_rf_ptr = 0;
  tx->cw_ramp_rf_len = 48 * tx->ratio * cw_ramp_width;
  tx->cw_ramp_rf = g_new(double, tx->cw_ramp_rf_len + 1);
  init_dl1ycf_ramp(tx->cw_ramp_rf, tx->cw_ramp_rf_len);
  g_mutex_unlock(&tx->cw_ramp_mutex);
}

void tx_reconfigure(TRANSMITTER *tx, int pixels, int width, int height) {
  if (width != tx->width || height != tx->height) {
    g_mutex_lock(&tx->display_mutex);
    t_print("%s: width=%d height=%d\n", __func__, width, height);
    tx->width = width;
    tx->height = height;
    gtk_widget_set_size_request(tx->panel, width, height);
    //
    // In duplex mode, pixels = 4*width, else pixels equals width
    tx->pixels = pixels;
    g_free(tx->pixel_samples);
    tx->pixel_samples = g_new(float, tx->pixels);
    tx_set_analyzer(tx);
    g_mutex_unlock(&tx->display_mutex);
    if (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL) {
      RECEIVER *rx = receiver[PS_RX_FEEDBACK];
      g_mutex_lock(&rx->display_mutex);
      rx->pixels = pixels;
      g_free(rx->pixel_samples);
      rx->pixel_samples = g_new(float, rx->pixels);
      rx_set_analyzer(rx);
      g_mutex_unlock(&rx->display_mutex);
    }
  }
  gtk_widget_set_size_request(tx->panadapter, width, height);
}

void tx_save_state(const TRANSMITTER *tx) {
  SetPropI1("transmitter.%d.alcmode",           tx->id,               tx->alcmode);
  SetPropI1("transmitter.%d.low_latency",       tx->id,               tx->low_latency);
  SetPropI1("transmitter.%d.fft_size",          tx->id,               tx->fft_size);
  SetPropI1("transmitter.%d.fps",               tx->id,               tx->fps);
  SetPropI1("transmitter.%d.filter_low",        tx->id,               tx->filter_low);
  SetPropI1("transmitter.%d.filter_high",       tx->id,               tx->filter_high);
  SetPropI1("transmitter.%d.use_rx_filter",     tx->id,               tx->use_rx_filter);
  SetPropI1("transmitter.%d.alex_antenna",      tx->id,               tx->alex_antenna);
  SetPropI1("transmitter.%d.panadapter_low",    tx->id,               tx->panadapter_low);
  SetPropI1("transmitter.%d.panadapter_high",   tx->id,               tx->panadapter_high);
  SetPropI1("transmitter.%d.panadapter_peaks_on", tx->id,             tx->panadapter_peaks_on);
  SetPropI1("transmitter.%d.panadapter_num_peaks", tx->id,            tx->panadapter_num_peaks);
  SetPropI1("transmitter.%d.panadapter_ignore_range_divider", tx->id, tx->panadapter_ignore_range_divider);
  SetPropI1("transmitter.%d.panadapter_ignore_noise_percentile", tx->id, tx->panadapter_ignore_noise_percentile);
  SetPropI1("transmitter.%d.panadapter_hide_noise_filled", tx->id,    tx->panadapter_hide_noise_filled);
  SetPropI1("transmitter.%d.panadapter_peaks_in_passband_filled", tx->id, tx->panadapter_peaks_in_passband_filled);
  SetPropI1("transmitter.%d.local_microphone",  tx->id,               tx->local_microphone);
  SetPropS1("transmitter.%d.microphone_name",   tx->id,               tx->microphone_name);
  SetPropI1("transmitter.%d.puresignal",        tx->id,               tx->puresignal);
  SetPropI1("transmitter.%d.auto_on",           tx->id,               tx->auto_on);
  SetPropI1("transmitter.%d.noise_level_db",    tx->id,               tx->noise_level_db);
  SetPropI1("transmitter.%d.tci_tx_audio_gain_db", tx->id,            tx->tci_tx_audio_gain_db);
  SetPropI1("transmitter.%d.feedback",          tx->id,               tx->feedback);
  SetPropF1("transmitter.%d.ps_ampdelay",       tx->id,               tx->ps_ampdelay);
  SetPropI1("transmitter.%d.ps_oneshot",        tx->id,               tx->ps_oneshot);
  SetPropI1("transmitter.%d.ps_tolerance_mode", tx->id,               tx->ps_tolerance_mode);
  SetPropF1("transmitter.%d.ps_moxdelay",       tx->id,               tx->ps_moxdelay);
  SetPropF1("transmitter.%d.ps_loopdelay",      tx->id,               tx->ps_loopdelay);
  SetPropF1("transmitter.%d.ps_setpk",          tx->id,               tx->ps_setpk);
  SetPropI1("transmitter.%d.attenuation",       tx->id,               tx->attenuation);
  SetPropI1("transmitter.%d.ctcss_enabled",     tx->id,               tx->ctcss_enabled);
  SetPropI1("transmitter.%d.ctcss",             tx->id,               tx->ctcss);
  SetPropI1("transmitter.%d.deviation",         tx->id,               tx->deviation);
  SetPropI1("transmitter.%d.pre_emphasize",     tx->id,               tx->pre_emphasize);
  SetPropF1("transmitter.%d.am_carrier_level",  tx->id,               tx->am_carrier_level);
  SetPropI1("transmitter.%d.drive",             tx->id,               tx->drive);
  SetPropF1("transmitter.%d.mic_gain",          tx->id,               tx->mic_gain);
  SetPropI1("transmitter.%d.monitor_post",      tx->id,               atomic_load_explicit(&tx_monitor_post,
      memory_order_relaxed));
  SetPropI1("transmitter.%d.tune_drive",        tx->id,               tx->tune_drive);
  SetPropI1("transmitter.%d.tune_drive_step",   tx->id,               tx->tune_drive_step);
  SetPropI1("transmitter.%d.tune_drive_reset_on_band_change", tx->id, tx->tune_drive_reset_on_band_change);
  SetPropI1("transmitter.%d.tune_use_drive",    tx->id,               tx->tune_use_drive);
  SetPropI1("transmitter.%d.drive_per_band",    tx->id,               tx->drive_per_band);
  SetPropI1("transmitter.%d.swr_protection",    tx->id,               tx->swr_protection);
  SetPropF1("transmitter.%d.swr_alarm",         tx->id,               tx->swr_alarm);
  SetPropI1("transmitter.%d.drive_level",       tx->id,               tx->drive_level);
  SetPropF1("transmitter.%d.drive_scale",       tx->id,               tx->drive_scale);
  SetPropF1("transmitter.%d.drive_iscal",       tx->id,               tx->drive_iscal);
  SetPropI1("transmitter.%d.do_scale",          tx->id,               tx->do_scale);
  SetPropI1("transmitter.%d.compressor",        tx->id,               tx->compressor);
  SetPropF1("transmitter.%d.compressor_level",  tx->id,               tx->compressor_level);
  SetPropI1("transmitter.%d.cfc",               tx->id,               tx->cfc);
  SetPropI1("transmitter.%d.cfc_eq",            tx->id,               tx->cfc_eq);
  SetPropI1("transmitter.%d.cfc_comp_curve_degree", tx->id,            tx->cfc_comp_curve_degree);
  SetPropI1("transmitter.%d.cfc_comp_curve_r",      tx->id,            tx->cfc_comp_curve_r);
  SetPropI1("transmitter.%d.cfc_comp_curve_umethod", tx->id,           tx->cfc_comp_curve_umethod);
  SetPropI1("transmitter.%d.cfc_post_curve_degree", tx->id,            tx->cfc_post_curve_degree);
  SetPropI1("transmitter.%d.cfc_post_curve_r",      tx->id,            tx->cfc_post_curve_r);
  SetPropI1("transmitter.%d.cfc_post_curve_umethod", tx->id,           tx->cfc_post_curve_umethod);
  SetPropI1("transmitter.%d.dexp",              tx->id,               tx->dexp);
  SetPropI1("transmitter.%d.dexp_exp",          tx->id,               tx->dexp_exp);
  SetPropI1("transmitter.%d.dexp_filter",       tx->id,               tx->dexp_filter);
  SetPropI1("transmitter.%d.dexp_filter_low",   tx->id,               tx->dexp_filter_low);
  SetPropI1("transmitter.%d.dexp_filter_high",  tx->id,               tx->dexp_filter_high);
  SetPropI1("transmitter.%d.dexp_trigger",      tx->id,               tx->dexp_trigger);
  SetPropF1("transmitter.%d.dexp_hyst",         tx->id,               tx->dexp_hyst);
  SetPropF1("transmitter.%d.dexp_tau",          tx->id,               tx->dexp_tau);
  SetPropF1("transmitter.%d.dexp_attack",       tx->id,               tx->dexp_attack);
  SetPropF1("transmitter.%d.dexp_release",      tx->id,               tx->dexp_release);
  SetPropF1("transmitter.%d.dexp_hold",         tx->id,               tx->dexp_hold);
  SetPropI1("transmitter.%d.dialog_x",          tx->id,               tx->dialog_x);
  SetPropI1("transmitter.%d.dialog_y",          tx->id,               tx->dialog_y);
  SetPropI1("transmitter.%d.display_filled",    tx->id,               tx->display_filled);
  SetPropI1("transmitter.%d.eq_enable",         tx->id,               tx->eq_enable);
  SetPropI1("transmitter.%d.eq_ctfmode",        tx->id,               tx->eq_ctfmode);
  SetPropI1("transmitter.%d.eq_curve_degree",   tx->id,               tx->eq_curve_degree);
  SetPropI1("transmitter.%d.eq_curve_r",        tx->id,               tx->eq_curve_r);
  SetPropI1("transmitter.%d.eq_curve_umethod",  tx->id,               tx->eq_curve_umethod);
  for (int i = 0; i < 12; i++) {
    SetPropF2("transmitter.%d.eq_weight[%d]",   tx->id, i,            tx->eq_weight[i]);
  }
  for (int i = 0; i < 13; i++) {
    SetPropF2("transmitter.%d.eq_freq[%d]",     tx->id, i,            tx->eq_freq[i]);
    SetPropF2("transmitter.%d.eq_gain[%d]",     tx->id, i,            tx->eq_gain[i]);
    SetPropF2("transmitter.%d.cfc_freq[%d]",    tx->id, i,            tx->cfc_freq[i]);
    SetPropF2("transmitter.%d.cfc_lvl[%d]",     tx->id, i,            tx->cfc_lvl[i]);
    SetPropF2("transmitter.%d.cfc_post[%d]",    tx->id, i,            tx->cfc_post[i]);
    if (i < 12) {
      SetPropF2("transmitter.%d.cfc_comp_weight[%d]", tx->id, i,        tx->cfc_comp_weight[i]);
      SetPropF2("transmitter.%d.cfc_post_weight[%d]", tx->id, i,        tx->cfc_post_weight[i]);
    }
  }
  SetPropI1("transmitter.%d.lev_attack",        tx->id,               tx->lev_attack);
  SetPropI1("transmitter.%d.lev_decay",         tx->id,               tx->lev_decay);
  SetPropF1("transmitter.%d.lev_gain",          tx->id,               tx->lev_gain);
  SetPropI1("transmitter.%d.lev_enable",        tx->id,               tx->lev_enable);
  SetPropI1("transmitter.%d.phrot_enable",      tx->id,               tx->phrot_enable);
  SetPropI1("transmitter.%d.phrot_stage",       tx->id,               tx->phrot_stage);
  SetPropF1("transmitter.%d.phrot_freq",        tx->id,               tx->phrot_freq);
  SetPropI1("transmitter.%d.cessb_enable",      tx->id,               tx->cessb_enable);
  SetPropI1("transmitter.%d.addgain_enable",    tx->id,               tx->addgain_enable);
  SetPropF1("transmitter.%d.addgain_gain",      tx->id,               tx->addgain_gain);
  SetPropI1("transmitter.%d.levels_x_pos",      tx->id,               tx->levels_x_pos);
  SetPropI1("transmitter.%d.levels_y_pos",      tx->id,               tx->levels_y_pos);
  SetPropI1("transmitter.%d.show_levels",       tx->id,               tx->show_levels);
  SetPropI1("transmitter.%d.show_af_peak",      tx->id,               tx->show_af_peak);
  SetPropI1("transmitter.%d.use_levels_popup",  tx->id,               tx->use_levels_popup);
  SetPropI1("transmitter.%d.inner_levels_popup", tx->id,               tx->inner_levels_popup);
}

static void tx_restore_state(TRANSMITTER *tx) {
  int legacy_ps_relax_tolerance = -1;
  GetPropI1("transmitter.%d.alcmode",           tx->id,               tx->alcmode);
  GetPropI1("transmitter.%d.low_latency",       tx->id,               tx->low_latency);
  GetPropI1("transmitter.%d.fft_size",          tx->id,               tx->fft_size);
  if (tx->fft_size > 16384) { tx->fft_size = 16384; }
  GetPropI1("transmitter.%d.fps",               tx->id,               tx->fps);
  GetPropI1("transmitter.%d.filter_low",        tx->id,               tx->filter_low);
  GetPropI1("transmitter.%d.filter_high",       tx->id,               tx->filter_high);
  GetPropI1("transmitter.%d.use_rx_filter",     tx->id,               tx->use_rx_filter);
  GetPropI1("transmitter.%d.alex_antenna",      tx->id,               tx->alex_antenna);
  GetPropI1("transmitter.%d.panadapter_low",    tx->id,               tx->panadapter_low);
  GetPropI1("transmitter.%d.panadapter_high",   tx->id,               tx->panadapter_high);
  GetPropI1("transmitter.%d.panadapter_peaks_on", tx->id,             tx->panadapter_peaks_on);
  GetPropI1("transmitter.%d.panadapter_num_peaks", tx->id,            tx->panadapter_num_peaks);
  GetPropI1("transmitter.%d.panadapter_ignore_range_divider", tx->id, tx->panadapter_ignore_range_divider);
  GetPropI1("transmitter.%d.panadapter_ignore_noise_percentile", tx->id, tx->panadapter_ignore_noise_percentile);
  GetPropI1("transmitter.%d.panadapter_hide_noise_filled", tx->id,    tx->panadapter_hide_noise_filled);
  GetPropI1("transmitter.%d.panadapter_peaks_in_passband_filled", tx->id, tx->panadapter_peaks_in_passband_filled);
  GetPropI1("transmitter.%d.local_microphone",  tx->id,               tx->local_microphone);
  GetPropS1("transmitter.%d.microphone_name",   tx->id,               tx->microphone_name);
  GetPropI1("transmitter.%d.puresignal",        tx->id,               tx->puresignal);
  GetPropI1("transmitter.%d.auto_on",           tx->id,               tx->auto_on);
  GetPropI1("transmitter.%d.noise_level_db",    tx->id,               tx->noise_level_db);
  if (tx->noise_level_db < -12 || tx->noise_level_db > 3) {
    tx->noise_level_db = 0;
  }
  GetPropI1("transmitter.%d.tci_tx_audio_gain_db", tx->id,            tx->tci_tx_audio_gain_db);
  GetPropI1("transmitter.%d.feedback",          tx->id,               tx->feedback);
  GetPropF1("transmitter.%d.ps_ampdelay",       tx->id,               tx->ps_ampdelay);
  GetPropI1("transmitter.%d.ps_oneshot",        tx->id,               tx->ps_oneshot);
  GetPropI1("transmitter.%d.ps_relax_tolerance", tx->id,              legacy_ps_relax_tolerance);
  if (legacy_ps_relax_tolerance >= 0) {
    tx->ps_tolerance_mode = legacy_ps_relax_tolerance ? 2 : 0;
  }
  GetPropI1("transmitter.%d.ps_tolerance_mode", tx->id,               tx->ps_tolerance_mode);
  if (tx->ps_tolerance_mode < 0 || tx->ps_tolerance_mode > 2) {
    tx->ps_tolerance_mode = 2;
  }
  GetPropF1("transmitter.%d.ps_moxdelay",       tx->id,               tx->ps_moxdelay);
  GetPropF1("transmitter.%d.ps_loopdelay",      tx->id,               tx->ps_loopdelay);
  GetPropF1("transmitter.%d.ps_setpk",          tx->id,               tx->ps_setpk);
  GetPropI1("transmitter.%d.attenuation",       tx->id,               tx->attenuation);
  // Migrate the former global PS TX attenuation to bands which do not yet
  // have a per-band value, then activate the value for the current TX band.
  for (int b = 0; b < BANDS + XVTRS; b++) {
    BANDSETTINGS *bs = band_get_settings(b);
    if (bs != NULL && bs->ps_tx_att == PS_TX_ATT_UNSET) {
      bs->ps_tx_att = tx->attenuation;
    }
  }
  int tx_vfo = vfo_get_tx_vfo();
  BANDSETTINGS *tx_bs = band_get_settings(vfo[tx_vfo].band);
  if (tx_bs != NULL) {
    tx->attenuation = tx_bs->ps_tx_att;
  }
  GetPropI1("transmitter.%d.ctcss_enabled",     tx->id,               tx->ctcss_enabled);
  GetPropI1("transmitter.%d.ctcss",             tx->id,               tx->ctcss);
  GetPropI1("transmitter.%d.deviation",         tx->id,               tx->deviation);
  GetPropI1("transmitter.%d.pre_emphasize",     tx->id,               tx->pre_emphasize);
  GetPropF1("transmitter.%d.am_carrier_level",  tx->id,               tx->am_carrier_level);
  GetPropI1("transmitter.%d.drive",             tx->id,               tx->drive);
  GetPropF1("transmitter.%d.mic_gain",          tx->id,               tx->mic_gain);
  int monitor_post = 1;
  GetPropI1("transmitter.%d.monitor_post",      tx->id,               monitor_post);
  atomic_store_explicit(&tx_monitor_post, monitor_post ? 1 : 0, memory_order_relaxed);
  GetPropI1("transmitter.%d.tune_drive",        tx->id,               tx->tune_drive);
  GetPropI1("transmitter.%d.tune_drive_step",   tx->id,               tx->tune_drive_step);
  GetPropI1("transmitter.%d.tune_drive_reset_on_band_change", tx->id, tx->tune_drive_reset_on_band_change);
  GetPropI1("transmitter.%d.tune_use_drive",    tx->id,               tx->tune_use_drive);
  GetPropI1("transmitter.%d.drive_per_band",    tx->id,               tx->drive_per_band);
  GetPropI1("transmitter.%d.swr_protection",    tx->id,               tx->swr_protection);
  GetPropF1("transmitter.%d.swr_alarm",         tx->id,               tx->swr_alarm);
  GetPropI1("transmitter.%d.drive_level",       tx->id,               tx->drive_level);
  GetPropF1("transmitter.%d.drive_scale",       tx->id,               tx->drive_scale);
  GetPropF1("transmitter.%d.drive_iscal",       tx->id,               tx->drive_iscal);
  GetPropI1("transmitter.%d.do_scale",          tx->id,               tx->do_scale);
  GetPropI1("transmitter.%d.compressor",        tx->id,               tx->compressor);
  GetPropF1("transmitter.%d.compressor_level",  tx->id,               tx->compressor_level);
  GetPropI1("transmitter.%d.cfc",               tx->id,               tx->cfc);
  GetPropI1("transmitter.%d.cfc_eq",            tx->id,               tx->cfc_eq);
  GetPropI1("transmitter.%d.cfc_comp_curve_degree", tx->id,            tx->cfc_comp_curve_degree);
  GetPropI1("transmitter.%d.cfc_comp_curve_r",      tx->id,            tx->cfc_comp_curve_r);
  GetPropI1("transmitter.%d.cfc_comp_curve_umethod", tx->id,           tx->cfc_comp_curve_umethod);
  GetPropI1("transmitter.%d.cfc_post_curve_degree", tx->id,            tx->cfc_post_curve_degree);
  GetPropI1("transmitter.%d.cfc_post_curve_r",      tx->id,            tx->cfc_post_curve_r);
  GetPropI1("transmitter.%d.cfc_post_curve_umethod", tx->id,           tx->cfc_post_curve_umethod);
  GetPropI1("transmitter.%d.dexp",              tx->id,               tx->dexp);
  GetPropI1("transmitter.%d.dexp_exp",          tx->id,               tx->dexp_exp);
  GetPropI1("transmitter.%d.dexp_filter",       tx->id,               tx->dexp_filter);
  GetPropI1("transmitter.%d.dexp_filter_low",   tx->id,               tx->dexp_filter_low);
  GetPropI1("transmitter.%d.dexp_filter_high",  tx->id,               tx->dexp_filter_high);
  GetPropI1("transmitter.%d.dexp_trigger",      tx->id,               tx->dexp_trigger);
  GetPropF1("transmitter.%d.dexp_hyst",         tx->id,               tx->dexp_hyst);
  GetPropF1("transmitter.%d.dexp_tau",          tx->id,               tx->dexp_tau);
  GetPropF1("transmitter.%d.dexp_attack",       tx->id,               tx->dexp_attack);
  GetPropF1("transmitter.%d.dexp_release",      tx->id,               tx->dexp_release);
  GetPropF1("transmitter.%d.dexp_hold",         tx->id,               tx->dexp_hold);
  GetPropI1("transmitter.%d.dialog_x",          tx->id,               tx->dialog_x);
  GetPropI1("transmitter.%d.dialog_y",          tx->id,               tx->dialog_y);
  GetPropI1("transmitter.%d.display_filled",    tx->id,               tx->display_filled);
  GetPropI1("transmitter.%d.eq_enable",         tx->id,               tx->eq_enable);
  GetPropI1("transmitter.%d.eq_ctfmode",        tx->id,               tx->eq_ctfmode);
  GetPropI1("transmitter.%d.eq_curve_degree",   tx->id,               tx->eq_curve_degree);
  GetPropI1("transmitter.%d.eq_curve_r",        tx->id,               tx->eq_curve_r);
  GetPropI1("transmitter.%d.eq_curve_umethod",  tx->id,               tx->eq_curve_umethod);
  for (int i = 0; i < 12; i++) {
    GetPropF2("transmitter.%d.eq_weight[%d]",   tx->id, i,            tx->eq_weight[i]);
  }
  for (int i = 0; i < 13; i++) {
    GetPropF2("transmitter.%d.eq_freq[%d]",     tx->id, i,            tx->eq_freq[i]);
    GetPropF2("transmitter.%d.eq_gain[%d]",     tx->id, i,            tx->eq_gain[i]);
    GetPropF2("transmitter.%d.cfc_freq[%d]",    tx->id, i,            tx->cfc_freq[i]);
    GetPropF2("transmitter.%d.cfc_lvl[%d]",     tx->id, i,            tx->cfc_lvl[i]);
    GetPropF2("transmitter.%d.cfc_post[%d]",    tx->id, i,            tx->cfc_post[i]);
    if (i < 12) {
      GetPropF2("transmitter.%d.cfc_comp_weight[%d]", tx->id, i,        tx->cfc_comp_weight[i]);
      GetPropF2("transmitter.%d.cfc_post_weight[%d]", tx->id, i,        tx->cfc_post_weight[i]);
    }
  }
  /* Preserve complete control-point tuples when restoring old or
   * hand-edited profiles with unsorted frequencies. */
  sort_tx_eq(tx);
  sort_cfc(tx);
  GetPropI1("transmitter.%d.lev_attack",        tx->id,               tx->lev_attack);
  GetPropI1("transmitter.%d.lev_decay",         tx->id,               tx->lev_decay);
  GetPropF1("transmitter.%d.lev_gain",          tx->id,               tx->lev_gain);
  GetPropI1("transmitter.%d.lev_enable",        tx->id,               tx->lev_enable);
  GetPropI1("transmitter.%d.phrot_enable",      tx->id,               tx->phrot_enable);
  GetPropI1("transmitter.%d.phrot_stage",       tx->id,               tx->phrot_stage);
  GetPropF1("transmitter.%d.phrot_freq",        tx->id,               tx->phrot_freq);
  GetPropI1("transmitter.%d.cessb_enable",      tx->id,               tx->cessb_enable);
  GetPropI1("transmitter.%d.addgain_enable",    tx->id,               tx->addgain_enable);
  GetPropF1("transmitter.%d.addgain_gain",      tx->id,               tx->addgain_gain);
  GetPropI1("transmitter.%d.levels_x_pos",      tx->id,               tx->levels_x_pos);
  GetPropI1("transmitter.%d.levels_y_pos",      tx->id,               tx->levels_y_pos);
  GetPropI1("transmitter.%d.show_levels",       tx->id,               tx->show_levels);
  GetPropI1("transmitter.%d.show_af_peak",      tx->id,               tx->show_af_peak);
  GetPropI1("transmitter.%d.use_levels_popup",  tx->id,               tx->use_levels_popup);
  GetPropI1("transmitter.%d.inner_levels_popup", tx->id,               tx->inner_levels_popup);
}

static double compute_power(double p) {
  double interval = 0.1 * pa_power_list[pa_power];
  int i = 0;
  if (pa_enabled && (device == DEVICE_HERMES_LITE || device == DEVICE_HERMES_LITE2) &&
      !have_radioberry1 && !have_radioberry2 && !have_radioberry3) {
    reassign_pa_trim();
  }
  if (p > pa_trim[10]) {
    i = 9;
  } else {
    while (p > pa_trim[i]) {
      i++;
    }
    if (i > 0) { i--; }
  }
  double frac = (p - pa_trim[i]) / (pa_trim[i + 1] - pa_trim[i]);
  return interval * ((1.0 - frac) * (double) i + frac * (double)(i + 1));
}

typedef struct {
  gint64 window_start_us;
  guint calls;
  guint rendered;
  gint64 total_us;
  gint64 max_us;
  guint late;
} TX_DISPLAY_DEBUG_STATS;

static TX_DISPLAY_DEBUG_STATS tx_display_debug_stats;

static void tx_display_debug_update(TRANSMITTER *tx, gint64 elapsed_us, int rendered) {
  TX_DISPLAY_DEBUG_STATS *stats = &tx_display_debug_stats;
  gint64 now_us = g_get_monotonic_time();
  if (stats->window_start_us == 0) {
    stats->window_start_us = now_us;
  }
  stats->calls++;
  stats->rendered += rendered != 0;
  stats->total_us += elapsed_us;
  if (elapsed_us > stats->max_us) {
    stats->max_us = elapsed_us;
  }
  gint64 frame_budget_us = tx->fps > 0 ? 1000000LL / tx->fps : 0;
  if (frame_budget_us > 0 && elapsed_us > frame_budget_us) {
    stats->late++;
  }
  gint64 window_us = now_us - stats->window_start_us;
  if (window_us >= 5000000LL) {
    double seconds = (double) window_us / 1000000.0;
    double actual_fps = stats->calls / seconds;
    double rendered_fps = stats->rendered / seconds;
    double avg_ms = stats->calls > 0 ? (double) stats->total_us / (1000.0 * stats->calls) : 0.0;
    double max_ms = (double) stats->max_us / 1000.0;
    double load = frame_budget_us > 0 ? 100.0 * ((double) stats->total_us / stats->calls) / frame_budget_us : 0.0;
    double peak = frame_budget_us > 0 ? 100.0 * stats->max_us / frame_budget_us : 0.0;
    t_print("DISPLAY TX cfg=%d fps actual=%.1f rendered=%.1f avg=%.2f ms max=%.2f ms load=%.1f%% peak=%.1f%% late=%u/%u\n",
            tx->fps, actual_fps, rendered_fps, avg_ms, max_ms, load, peak, stats->late, stats->calls);
    *stats = (TX_DISPLAY_DEBUG_STATS) {0};
    stats->window_start_us = now_us;
  }
}

static gboolean tx_update_display(gpointer data) {
  TRANSMITTER *tx = (TRANSMITTER *) data;
  gint64 debug_start_us = display_debug ? g_get_monotonic_time() : 0;
  int rc;
  //t_print("tx_update_display: tx id=%d\n",tx->id);
  if (tx->displaying) {
    // if "MON" button is active (tx->feedback is TRUE),
    // then obtain spectrum pixels from PS_RX_FEEDBACK,
    // that is, display the (attenuated) TX signal from the "antenna"
    //
    g_mutex_lock(&tx->display_mutex);
    if (tx->puresignal && tx->feedback) {
      RECEIVER *rx_feedback = receiver[PS_RX_FEEDBACK];
      g_mutex_lock(&rx_feedback->display_mutex);
      rc = rx_get_pixels(rx_feedback);
      if (rc) {
        int full  = rx_feedback->pixels;  // number of pixels in the feedback spectrum
        int width = tx->pixels;           // number of pixels to copy from the feedback spectrum
        int start = (full - width) / 2;   // Copy from start ... (end-1)
        float *tfp = tx->pixel_samples;
        float *rfp = rx_feedback->pixel_samples + start;
        float offset;
        int i;
        //
        // The TX panadapter shows a RELATIVE signal strength. A CW or single-tone signal at
        // full drive appears at 0dBm, the two peaks of a full-drive two-tone signal appear
        // at -6 dBm each. THIS DOES NOT DEPEND ON THE POSITION OF THE DRIVE LEVEL SLIDER.
        // The strength of the feedback signal, however, depends on the drive, on the PA and
        // on the attenuation effective in the feedback path.
        // We try to shift the RX feeback signal such that is looks like a "normal" TX
        // panadapter if the feedback is optimal for PureSignal (that is, if the attenuation
        // is optimal). The correction (offset) depends on the FPGA software inside the radio
        // (diffent peak levels in the TX feedback channel).
        //
        // The (empirically) determined offset is 4.2 - 20*Log10(GetPk value), it is the larger
        // the smaller the amplitude of the RX feedback signal is.
        //
        switch (protocol) {
        case ORIGINAL_PROTOCOL:
          // TX dac feedback peak = 0.406, on HermesLite2 0.230
          offset = (device == DEVICE_HERMES_LITE2) ? 17.0 : 12.0;
          break;
        case NEW_PROTOCOL:
          // TX dac feedback peak = 0.2899, on SATURN 0.6121
          offset = (device == NEW_DEVICE_SATURN) ? 8.5 : 15.0;
          break;
        default:
          // we probably never come here
          offset = 0.0;
          break;
        }
        for (i = 0; i < width; i++) {
          *tfp++ = *rfp++ + offset;
        }
      }
      g_mutex_unlock(&rx_feedback->display_mutex);
    } else {
      rc = tx_get_pixels(tx);
    }
    if (rc) {
      tx_panadapter_update(tx);
    }
    g_mutex_unlock(&tx->display_mutex);
    tx->alc = tx_get_alc(tx);
    double constant1;
    double constant2;
    double rconstant2;  // allow different C2 values for calculating fwd and ref power
    int fwd_cal_offset;
    int rev_cal_offset;
    int fwd_power;
    int rev_power;
    double v1;
    rc = vfo_get_tx_vfo();
    int is6m = (vfo[rc].band == band8 || vfo[rc].band == band6);
    //
    // Updated values of constant1/2 throughout,
    // taking the values from the Thetis
    // repository.
    //
    fwd_power   = alex_forward_power;
    rev_power   = alex_reverse_power;
    switch (device) {
    default:
      //
      // This is meant to lead to tx->fwd = 0 and tx->rev = 0
      //
      constant1 = 1.0;
      constant2 = 1.0;
      rconstant2 = 1.0;
      rev_cal_offset = 0;
      fwd_cal_offset = 0;
      fwd_power = 0;
      rev_power = 0;
      break;
#ifdef USBOZY
    case DEVICE_OZY:
      if (filter_board == ALEX) {
        constant1 = 3.3;
        constant2 = 0.09;
        rconstant2 = 0.09;
        rev_cal_offset = 3;
        fwd_cal_offset = 6;
        fwd_power = penny_fp;
        rev_power = penny_rp;
      } else {
        constant1 = 3.3;
        constant2 = 18.0;
        rconstant2 = 18.0;
        rev_cal_offset = 0;
        fwd_cal_offset = 90;
        fwd_power = penny_alc;
        rev_power = 0;
      }
      break;
#endif
    case DEVICE_METIS:
    case DEVICE_HERMES:
    case DEVICE_ANGELIA:
    case NEW_DEVICE_HERMES:
    case NEW_DEVICE_HERMES2:
    case NEW_DEVICE_ANGELIA:
      constant1 = 3.3;
      constant2 = 0.095;
      rconstant2 = is6m ? 0.5 : 0.095;
      rev_cal_offset = 3;
      fwd_cal_offset = 6;
      break;
    case DEVICE_ORION:  // Anan200D
    case NEW_DEVICE_ORION:
      constant1 = 5.0;
      constant2 = 0.108;
      rconstant2 = is6m ? 0.5 : 0.108;
      rev_cal_offset = 2;
      fwd_cal_offset = 4;
      break;
    case DEVICE_G2E:
    case NEW_DEVICE_G2E:
      //
      // Measurements made by Larry P. with his G2E showed that 5.0 is
      // the right value for constant1.
      //
      constant1 = 5.0;
      constant2 = 0.12;
      rconstant2 = is6m ? 0.7 : 0.15;
      rev_cal_offset = 42;
      fwd_cal_offset = 48;
      break;
    case DEVICE_ORION2:  // Anan7000/8000/G2
    case NEW_DEVICE_ORION2:
    case NEW_DEVICE_SATURN:
      if (pa_power == PA_125W || pa_power == PA_100W || pa_power == PA_75W) {
        // ANAN-7000  values.
        constant1 = 5.0;
        constant2 = 0.12;
        rconstant2 = is6m ? 0.7 : 0.15;
        rev_cal_offset = 28;
        fwd_cal_offset = 32;
      } else {
        // Anan-8000 values
        constant1 = 5.0;
        constant2 = 0.08;
        rconstant2 = 0.08;
        rev_cal_offset = 16;
        fwd_cal_offset = 18;
      }
      break;
    case DEVICE_HERMES_LITE:
    case DEVICE_HERMES_LITE2:
      //
      // These values are a fit to the "HL2FilterE3" data in Quisk.
      // No difference in the Fwd and Rev formula.
      //
      constant1 = 3.3;
      constant2 = 1.52;
      rconstant2 = 1.52;
      rev_cal_offset = -34;
      fwd_cal_offset = -34;
      break;
    }
    //
    // Special hook for HL2s with an incorrectly wound current
    // sense transformer: Exchange fwd and rev readings
    //
    if (device == DEVICE_HERMES_LITE || device == DEVICE_HERMES_LITE2) {
      if (rev_power > fwd_power) {
        fwd_power   = alex_reverse_power;
        rev_power   = alex_forward_power;
      }
    }
    fwd_power = fwd_power - fwd_cal_offset;
    rev_power = rev_power - rev_cal_offset;
    if (fwd_power < 0) { fwd_power = 0; }
    if (rev_power < 0) { rev_power = 0; }
    v1 = ((double) fwd_power / 4095.0) * constant1;
    tx->fwd = (v1 * v1) / constant2;
    v1 = ((double) rev_power / 4095.0) * constant1;
    tx->rev = (v1 * v1) / rconstant2;
    //
    // compute_power does an interpolation is user-supplied pairs of
    // data points (measured by radio, measured by external watt meter)
    // are available.
    //
    tx->rev  = compute_power(tx->rev);
    tx->fwd = compute_power(tx->fwd);
    //
    // Calculate SWR and store as tx->swr.
    // tx->swr can be used in other parts of the program to
    // implement SWR protection etc.
    // The SWR is calculated from the (time-averaged) forward and reverse voltages.
    // Take care that no division by zero can happen, since otherwise the moving
    // exponential average cannot survive.
    //
    //
    if (tx->fwd > 0.25) {
      //
      // SWR means VSWR (voltage based) but we have the forward and
      // reflected power, so correct for that
      //
      double gamma = sqrt(tx->rev / tx->fwd);
      //
      // this prevents SWR going to infinity, from which the
      // moving average cannot recover
      //
      if (gamma > 0.95) { gamma = 0.95; }
      tx->swr = 0.7 * (1.0 + gamma) / (1.0 - gamma) + 0.3 * tx->swr;
    } else {
      //
      // During RX, move towards 1.0
      //
      tx->swr = 0.7 + 0.3 * tx->swr;
    }
    //
    //  If SWR is above threshold emit a waring.
    //  If additionally  SWR protection is enabled,
    //  set the drive slider to zero. Do not do this while tuning
    //  To be sure that we do not shut down upon an artifact,
    //  it is required high SWR is seen in to subsequent calls.
    //
    static int pre_high_swr = 0;
    if (tx->swr >= tx->swr_alarm) {
      if (pre_high_swr) {
        if (tx->swr_protection && !radio_get_tune()) {
          set_drive(0.0);
        }
        high_swr_seen = 1;
      }
      pre_high_swr = 1;
    } else {
      pre_high_swr = 0;
    }
    if (!duplex) {
      meter_update(active_receiver, POWER, tx->fwd, tx->alc, tx->swr);
    }
    if (display_debug) {
      tx_display_debug_update(tx, g_get_monotonic_time() - debug_start_us, rc);
    }
    return TRUE; // keep going
  }
  return FALSE; // no more timer events
}

void tx_create_dialog(TRANSMITTER *tx) {
  //
  // This creates a small separate window to hold a "small"
  // TX panadapter. This is done at start-up via
  // tx_create_visual() only if DUPLEX is set at startup, and
  // via setDuplex() whenever DUPLEX is engaged later.
  //
  if (tx->dialog != NULL) {
    gtk_widget_destroy(tx->dialog);
  }
  tx->dialog = gtk_dialog_new();
  gtk_window_set_transient_for(GTK_WINDOW(tx->dialog), GTK_WINDOW(top_window));
  // Resizing für das transient Fenster deaktivieren
  gtk_window_set_resizable(GTK_WINDOW(tx->dialog), FALSE);
  GtkWidget *headerbar = gtk_header_bar_new();
  gtk_window_set_titlebar(GTK_WINDOW(tx->dialog), headerbar);
  gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(headerbar), FALSE);
  gtk_header_bar_set_title(GTK_HEADER_BAR(headerbar), "TX [duplex]");
  g_signal_connect(tx->dialog, "delete_event", G_CALLBACK(close_cb), NULL);
  g_signal_connect(tx->dialog, "destroy", G_CALLBACK(tx_dialog_destroy_cb), tx);
  GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(tx->dialog));
  //t_print("create_dialog: add tx->panel\n");
  gtk_widget_set_size_request(tx->panel, tx_dialog_width, tx_dialog_height);
  gtk_container_add(GTK_CONTAINER(content), tx->panel);
  gtk_widget_add_events(tx->dialog, GDK_KEY_PRESS_MASK);
  g_signal_connect(tx->dialog, "key_press_event", G_CALLBACK(keypress_cb), NULL);
}

// -----------------------------------------------------------
// TX LEVELS WINDOW
// -----------------------------------------------------------
static gboolean tx_levels_configure_cb(GtkWidget *widget, GdkEventConfigure *event, gpointer data) {
  TRANSMITTER *tx = (TRANSMITTER *) data;
  int w = gtk_widget_get_allocated_width(widget);
  int h = gtk_widget_get_allocated_height(widget);
  if (tx->levels_surface) { cairo_surface_destroy(tx->levels_surface); }
  tx->levels_surface = gdk_window_create_similar_surface(
                               gtk_widget_get_window(widget),
                               CAIRO_CONTENT_COLOR,
                               w, h);
  cairo_t *cr = cairo_create(tx->levels_surface);
  cairo_set_source_rgba(cr, COLOUR_BG_BLACK);
  cairo_paint(cr);
  cairo_destroy(cr);
  return TRUE;
}

static gboolean tx_levels_draw_cb(GtkWidget *widget, cairo_t *cr, gpointer data) {
  TRANSMITTER *tx = (TRANSMITTER *) data;
  if (tx->levels_surface) {
    cairo_set_source_surface(cr, tx->levels_surface, 0, 0);
    cairo_paint(cr);
  }
  return FALSE;
}

/* Callback: Popover anzeigen, wenn Anchor gemappt */
static void levels_show_popover_cb(GtkWidget * anchor, gpointer popover_ptr) {
  int gap;
  GtkWidget *pop = GTK_WIDGET(popover_ptr);
  GtkAllocation a;
  gtk_widget_get_allocation(anchor, &a);
  /* Adwaita GTK3: ~12px Pfeil + ~6px Padding → -18 ist meist bündig */
  gap = -1;
  GdkRectangle rect = { a.width + gap, a.height / 2, 1, 1 };
  t_print("%s: full_screen = %d transmitter->inner_levels_popup = %d\n", __func__, full_screen,
          transmitter->inner_levels_popup);
#ifdef __linux__
  if (!full_screen && !transmitter->inner_levels_popup) {
    /* Popover darf außerhalb des Parentfensters erscheinen */
    gtk_popover_set_constrain_to(GTK_POPOVER(pop), GTK_POPOVER_CONSTRAINT_NONE);
  }
#endif
  gtk_popover_set_pointing_to(GTK_POPOVER(pop), &rect);
  gtk_widget_show_all(pop);
  gtk_window_present(GTK_WINDOW(top_window));    /* Fokus bleibt im Mainwindow */
}

void tx_create_levels_window(TRANSMITTER *tx) {
  if (tx->levels_dialog) {
    gtk_widget_destroy(tx->levels_dialog);
    tx->levels_dialog = NULL;
  }
  int w, h;
  // Content einmal bauen
  tx->levels_area = gtk_drawing_area_new();
  gtk_widget_set_size_request(tx->levels_area, tx->levels_width, tx->levels_height);
  g_signal_connect(tx->levels_area, "configure-event", G_CALLBACK(tx_levels_configure_cb), tx);
  g_signal_connect(tx->levels_area, "draw",            G_CALLBACK(tx_levels_draw_cb),      tx);
  if (use_wayland || full_screen || transmitter->use_levels_popup) {
    /* Anchor bestimmen: Child des Hauptfensters, NICHT das Fenster selbst */
    GtkWidget *anchor = NULL;
    if (GTK_IS_BIN(top_window)) {
      anchor = gtk_bin_get_child(GTK_BIN(top_window));
    }
    if (!anchor) {
      anchor = topgrid;   /* Fallback falls vorhanden */
    }
    if (!anchor) {
      /* Kein gültiger Anchor → sauberer Fallback in den X11-Dialogpfad unten */
      goto X11_FALLBACK;
    }
    /* <<< Debug-Ausgabe HIER einfügen >>> */
    t_print("%s: WAYLAND ANCHOR mapped=%d  visible=%d  realized=%d  type=%s  parent=%s\n",
            __func__,
            gtk_widget_get_mapped(anchor),
            gtk_widget_get_visible(anchor),
            gtk_widget_get_realized(anchor),
            G_OBJECT_TYPE_NAME(anchor),
            G_OBJECT_TYPE_NAME(gtk_widget_get_parent(anchor)));
    /* Popover erzeugen */
    GtkWidget *levels_popover = gtk_popover_new(anchor);
    gtk_popover_set_position(GTK_POPOVER(levels_popover), GTK_POS_RIGHT);
    gtk_popover_set_modal(GTK_POPOVER(levels_popover), FALSE);
    /* Inhalt */
    GtkWidget *levels_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(levels_popover), levels_box);
    gtk_box_pack_start(GTK_BOX(levels_box), tx->levels_area, TRUE, TRUE, 0);
    tx->levels_dialog = levels_popover;
    g_signal_connect(tx->levels_dialog, "destroy", G_CALLBACK(tx_levels_destroy_cb), tx);
    if (gtk_widget_get_mapped(anchor)) {
      levels_show_popover_cb(anchor, tx->levels_dialog);
    } else {
      g_signal_connect(anchor, "map", G_CALLBACK(levels_show_popover_cb), tx->levels_dialog);
    }
    return;  /* WICHTIG: NICHT weiter in den X11-Code laufen */
  } else {
X11_FALLBACK:
    // X11-Pfad unverändert
    // X11: klassischer Dialog mit fixer Position
    get_screen_size(&w, &h);
    if (tx->levels_x_pos <= 0) { tx->levels_x_pos = w - tx->levels_width - 100; }
    if (tx->levels_y_pos <= 0) { tx->levels_y_pos = 100; }
    GtkWidget *dlg = gtk_dialog_new();
    gtk_window_set_transient_for(GTK_WINDOW(dlg), GTK_WINDOW(top_window));
    gtk_window_set_resizable(GTK_WINDOW(dlg), FALSE);
    gtk_window_set_accept_focus(GTK_WINDOW(dlg), FALSE);
    gtk_widget_set_can_focus(dlg, FALSE);
    GtkWidget *hb = gtk_header_bar_new();
    gtk_window_set_titlebar(GTK_WINDOW(dlg), hb);
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hb), FALSE);
    gtk_header_bar_set_title(GTK_HEADER_BAR(hb),
                             tx->show_af_peak ? "TX Audio Levels [Peak]" : "TX Audio Levels [Avg]");
    gtk_window_set_default_size(GTK_WINDOW(dlg), tx->levels_width, tx->levels_height);
    gtk_window_set_position(GTK_WINDOW(dlg), GTK_WIN_POS_NONE);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    gtk_container_add(GTK_CONTAINER(content), tx->levels_area);
    tx->levels_dialog = dlg;                           // einheitliches Handle
    g_signal_connect(tx->levels_dialog, "destroy", G_CALLBACK(tx_levels_destroy_cb), tx);
    gtk_widget_show_all(tx->levels_dialog);
    gtk_window_move(GTK_WINDOW(tx->levels_dialog), tx->levels_x_pos, tx->levels_y_pos);
    gtk_window_present(GTK_WINDOW(top_window));        // Fokus im Main-Window
  }
}

static void tx_create_visual(TRANSMITTER *tx) {
  //
  // This creates a panadapter within the main window
  //
  t_print("%s: id=%d width=%d height=%d\n", __func__, tx->id, tx->width, tx->height);
  if (tx->dialog != NULL) {
    gtk_widget_destroy(tx->dialog);
    tx->dialog = NULL;
  }
  tx->panel = gtk_fixed_new();
  gtk_widget_set_size_request(tx->panel, tx->width, tx->height);
  if (tx->display_panadapter) {
    tx_panadapter_init(tx, tx->width, tx->height);
    gtk_fixed_put(GTK_FIXED(tx->panel), tx->panadapter, 0, 0);
  }
  gtk_widget_show_all(tx->panel);
  g_object_ref((gpointer) tx->panel);
  if (duplex) {
    tx_create_dialog(tx);
  }
}

TRANSMITTER *tx_create_transmitter(int id, int pixels, int width, int height) {
  TRANSMITTER *tx = g_new(TRANSMITTER, 1);
  //
  // This is to guard against programming errors
  // (missing initializations)
  //
  memset(tx, 0, sizeof(TRANSMITTER));
  //
  tx->id = id;
  tx->dac = 0;
#ifdef __APPLE__
  tx->fps = 30;
#else
  tx->fps = 10;
#endif
  tx->display_filled = 0;
  tx->dsp_size = 2048;
  tx->fft_size = 2048;
  tx->low_latency = 0;
  tx->alcmode = ALC_PEAK;
  g_mutex_init(&tx->display_mutex);
  g_mutex_init(&tx->analyzer_mutex);
  tx->update_timer_id = 0;
  tx->out_of_band_timer_id = 0;
  switch (protocol) {
  case ORIGINAL_PROTOCOL:
    tx->iq_output_rate = 48000;
    break;
  case NEW_PROTOCOL:
    tx->iq_output_rate = 192000;
    break;
  }
  //
  // Further cases may be added to the switch statement below, but the
  // following rule must be obeyed:
  //
  // iq_output_rate must be a power-of-two-multiple of dsp_rate
  // dsp_rate       must be a power-of-two-multiple of 48000
  //
  // This means the radio sample rate must be a power-of-two multiple of 48k
  // which is our (fixed) input microphone sample rate
  //
  // We also use different (input) buffer sizes for these cases,
  // since for large values of tx->ratio the (output) buffer may
  // become so large that the radio's TX FIFO buffer overflows
  //
  switch (tx->iq_output_rate) {
  case 48000:  // 48k:48k:48k
    tx->buffer_size = 1024;
    tx->dsp_rate = 48000;
    tx->ratio = 1;
    break;
  case 96000: // 48k:96k:96k
    tx->buffer_size = 1024;
    tx->dsp_rate = 96000;
    tx->ratio = 2;
    break;
  case 192000: // 48k:96k:192k
    tx->buffer_size = 512;
    tx->dsp_rate = 96000;
    tx->ratio = 4;
    break;
  case 384000: // 48k:96k:384k
    tx->buffer_size = 512;
    tx->dsp_rate = 96000;
    tx->ratio = 8;
    break;
  case 768000: // 48k:96k:768k
    tx->buffer_size = 256;
    tx->dsp_rate = 96000;
    tx->ratio = 16;
    break;
  case 1536000: // 48k:92k:1536k
    tx->buffer_size = 128;
    tx->dsp_rate = 96000;
    tx->ratio = 32;
    break;
  default:
    tx->buffer_size = 128;
    tx->dsp_rate = 96000;
    tx->ratio = tx->iq_output_rate / 96000;
    g_idle_add(fatal_error, "FATAL: Radio sample rate not supported for TX");
    break;
  }
  tx->output_samples = tx->buffer_size * tx->ratio;
  tx->pixels = pixels;
  tx->width = width;
  tx->height = height;
  tx->display_panadapter = 1;
  tx->display_waterfall = 0;
  tx->panadapter_high = 0;
  tx->panadapter_low = -70;
  tx->panadapter_step = 10;
  tx->panadapter_peaks_on = 0;
  tx->panadapter_num_peaks = 4;
  tx->panadapter_ignore_range_divider = 24;
  tx->panadapter_ignore_noise_percentile = 50;
  tx->panadapter_hide_noise_filled = 1;
  tx->panadapter_peaks_in_passband_filled = 0;
  tx->displaying = 0;
  tx->alex_antenna = 0; // default: ANT1
  t_print("%s: id=%d buffer_size=%d dsp_rate=%d iq_output_rate=%d output_samples=%d width=%d height=%d\n",
          __func__,
          tx->id, tx->buffer_size, tx->dsp_rate, tx->iq_output_rate, tx->output_samples,
          tx->width, tx->height);
  tx->filter_low = tx_filter_low;
  tx->filter_high = tx_filter_high;
  tx->use_rx_filter = FALSE;
  tx->out_of_band = 0;
  tx->twotone = 0;
  tx->noise = 0;
  tx->noise_level_db = 0;
  tx->puresignal = 0;
  //
  // PS 2.0 default parameters
  //
  tx->ps_ampdelay = 150;      // ATTENTION: this value is in nano-seconds
  tx->ps_oneshot = 0;
  tx->ps_tolerance_mode = 2; // relaxed PS3 compression check (0.02)
  tx->ps_moxdelay = 0.2;      // "MOX Wait" 0.2 sec
  tx->ps_loopdelay = 0.0;     // "CAL Wait" 0.0 sec
  tx->feedback = 0;
  tx->auto_on = 0;
  tx->tci_tx_audio_gain_db = -3;  // default: -3db, property may override
  tx->attenuation = 0;
  tx->ctcss = 11;
  tx->ctcss_enabled = FALSE;
  tx->deviation = 2500;
  tx->pre_emphasize = 0;
  tx->am_carrier_level = 0.5;
  tx->drive = 50;
  tx->tune_drive = 2;
  tx->tune_drive_step = 1;
  tx->tune_drive_reset_on_band_change = 0;
  tx->is_tuned = 0;
  tx->drive_per_band = 1;
  tx->mic_gain = 0.0;
  tx->tune_use_drive = 0;
  tx->drive_level = 0;
  tx->drive_scale = 1.0;
  tx->drive_iscal = 1.0;
  tx->do_scale = 0;
  tx->compressor = 1;
  tx->compressor_level = 4.0;
  tx->cfc              =       0;
  tx->cfc_eq           =       0;
  tx->cfc_comp_curve_degree = 0;
  tx->cfc_comp_curve_r = 0;
  tx->cfc_comp_curve_umethod = 0;
  tx->cfc_post_curve_degree = 0;
  tx->cfc_post_curve_r = 0;
  tx->cfc_post_curve_umethod = 0;
  for (int i = 0; i < 12; i++) {
    tx->cfc_comp_weight[i] = 1.0;
    tx->cfc_post_weight[i] = 1.0;
  }
  tx->cfc_freq[ 0]     =     0.0;  // Not used
  tx->cfc_freq[ 1]     =    50.0;
  tx->cfc_freq[ 2]     =   150.0;
  tx->cfc_freq[ 3]     =   300.0;
  tx->cfc_freq[ 4]     =   500.0;
  tx->cfc_freq[ 5]     =   750.0;
  tx->cfc_freq[ 6]     =  1250.0;
  tx->cfc_freq[ 7]     =  1750.0;
  tx->cfc_freq[ 8]     =  2300.0;
  tx->cfc_freq[ 9]     =  2800.0;
  tx->cfc_freq[10]     =  3100.0;
  tx->cfc_freq[11]     =  6000.0;
  tx->cfc_freq[12]     =  8000.0;
  tx->cfc_lvl [ 0]     =     3.0;    // freq independent part
  tx->cfc_lvl [ 1]     =     0.0;
  tx->cfc_lvl [ 2]     =     0.0;
  tx->cfc_lvl [ 3]     =     3.0;
  tx->cfc_lvl [ 4]     =     3.0;
  tx->cfc_lvl [ 5]     =     3.0;
  tx->cfc_lvl [ 6]     =     6.0;
  tx->cfc_lvl [ 7]     =     6.0;
  tx->cfc_lvl [ 8]     =     6.0;
  tx->cfc_lvl [ 9]     =     9.0;
  tx->cfc_lvl [10]     =     9.0;
  tx->cfc_lvl [11]     =     0.0;
  tx->cfc_lvl [12]     =     0.0;
  tx->cfc_post[ 0]     =    -9.0;    // freq independent part
  tx->cfc_post[ 1]     =     0.0;
  tx->cfc_post[ 2]     =     0.0;
  tx->cfc_post[ 3]     =     0.0;
  tx->cfc_post[ 4]     =     0.0;
  tx->cfc_post[ 5]     =     0.0;
  tx->cfc_post[ 6]     =     0.0;
  tx->cfc_post[ 7]     =     0.0;
  tx->cfc_post[ 8]     =     0.0;
  tx->cfc_post[ 9]     =     0.0;
  tx->cfc_post[10]     =     0.0;
  tx->cfc_post[11]     =     0.0;
  tx->cfc_post[12]     =     0.0;
  tx->dexp             =       0;
  tx->dexp_tau         =    0.01;
  tx->dexp_attack      =   0.025;
  tx->dexp_release     =   0.100;
  tx->dexp_hold        =   0.800;
  tx->dexp_exp         =      20;  // in dB
  tx->dexp_hyst        =   0.750;
  tx->dexp_trigger     =     -25;  // in dB
  tx->dexp_filter      =       0;
  tx->dexp_filter_low  =    1000;
  tx->dexp_filter_high =    2000;
  tx->lev_gain         =     5.0;
  tx->lev_attack       =       1;
  tx->lev_decay        =     500;
  tx->lev_enable       =       1;
  tx->phrot_enable     =       0;
  tx->phrot_stage      =       8;
  tx->phrot_freq       =   338.0;
  tx->cessb_enable     =       1;
  tx->addgain_enable   =       0;
  tx->addgain_gain     =    10.0;
  tx->local_microphone = 0;
  g_strlcpy(tx->microphone_name, "NOMIC", sizeof(tx->microphone_name));
  tx->dialog_x = -1;
  tx->dialog_y = -1;
  tx->dialog = NULL;
  tx->swr = 1.0;
  tx->swr_protection = FALSE;
  tx->swr_alarm = 3.0;     // default value for SWR protection
  tx->alc = 0.0;
  tx->eq_enable = 0;
  tx->eq_ctfmode = 0;
  tx->eq_curve_degree = 0;
  tx->eq_curve_r = 0;
  tx->eq_curve_umethod = 0;
  for (int i = 0; i < 12; i++) {
    tx->eq_weight[i] = 1.0;
  }
  tx->eq_freq[0]  =     0.0; // not used
  tx->eq_freq[1]  =    70.0;
  tx->eq_freq[2]  =   150.0;
  tx->eq_freq[3]  =   300.0;
  tx->eq_freq[4]  =   500.0;
  tx->eq_freq[5]  =  1000.0;
  tx->eq_freq[6]  =  1500.0;
  tx->eq_freq[7]  =  2000.0;
  tx->eq_freq[8]  =  2500.0;
  tx->eq_freq[9]  =  3000.0;
  tx->eq_freq[10] =  3500.0;
  tx->eq_freq[11] =  6000.0;
  tx->eq_freq[12] =  8000.0;
  tx->eq_gain[0]  = 0.0;
  tx->eq_gain[1]  = -9.0;
  tx->eq_gain[2]  = -6.0;
  tx->eq_gain[3]  = -6.0;
  tx->eq_gain[4]  = -9.0;
  tx->eq_gain[5]  = 0.0;
  tx->eq_gain[6]  = 0.0;
  tx->eq_gain[7]  = 3.0;
  tx->eq_gain[8]  = 3.0;
  tx->eq_gain[9]  = 3.0;
  tx->eq_gain[10] = 3.0;
  tx->eq_gain[11] = 0.0;
  tx->eq_gain[12] = 0.0;
  // --- Defaults für TX-Level-Fenster ---
  tx->levels_dialog  = NULL;
  tx->levels_area    = NULL;
  tx->levels_surface = NULL;
  tx->levels_width   = 260;
  tx->levels_height  = 220;
  tx->show_levels    = 1;   // per Property/Code später aktivieren
  tx->use_levels_popup = 0;
  tx->inner_levels_popup = 1;
  tx->show_af_peak   = 0;
  tx->levels_x_pos   = 0;
  tx->levels_y_pos   = 0;
  //
  // Some of these values cannot be changed.
  // If using PURESIGNAL and displaying the feedback signal,
  // these settings (including fps) should be the same in
  // the PS feedback receiver.
  //
  tx->display_detector_mode = DET_PEAK;
  tx->display_average_time  = 120.0;
  tx->display_average_mode  = AVG_LOGRECURSIVE;
  //
  // If the pk value is slightly too large, this does no harm, but
  // if it is slightly too small, very strange things can happen.
  // Therefore it is good to "measure" this value and then slightly
  // increase it.
  //
  switch (protocol) {
  case NEW_PROTOCOL:
    switch (device) {
    case NEW_DEVICE_SATURN:
      tx->ps_setpk = 0.6121;
      break;
    default:
      // recommended "new protocol value"
      tx->ps_setpk = 0.2899;
      break;
    }
    break;
  case ORIGINAL_PROTOCOL:
    switch (device) {
    case DEVICE_HERMES_LITE2:
      // measured value: 0.2386
      tx->ps_setpk = 0.2400;
      break;
    case DEVICE_STEMLAB:
      // measured value: 0.4155
      tx->ps_setpk = 0.4160;
      break;
    default:
      // recommended "old protocol" value
      tx->ps_setpk = 0.4067;
      break;
    }
    break;
  default:
    // NOTREACHED
    tx->ps_setpk = 1.000;
    break;
  }
  //
  // Modify these values from the props file
  //
  tx_restore_state(tx);
  //
  // RX is the single source of truth for the display frame rate.
  // Keep the separate TX field because the TX analyzer and timer use it,
  // but always initialize it from the active receiver.
  //
  if (active_receiver != NULL) {
    tx->fps = active_receiver->fps;
  }
  //
  // allocate buffers
  //
  tx->mic_input_buffer = g_new(double, 2 * tx->buffer_size);
  tx->iq_output_buffer = g_new(double, 2 * tx->output_samples);
  tx->monitor_input_i = g_new(float, tx->output_samples);
  tx->monitor_input_q = g_new(float, tx->output_samples);
  tx->monitor_output_i = g_new(float, tx->output_samples);
  tx->monitor_output_q = g_new(float, tx->output_samples);
  if (tx->iq_output_rate != 48000) {
    tx->monitor_resampler_i = create_resampleFV(tx->iq_output_rate, 48000);
    tx->monitor_resampler_q = create_resampleFV(tx->iq_output_rate, 48000);
  }
  tx->cw_sig_rf = g_new(double, tx->output_samples);
  tx->samples = 0;
  tx->pixel_samples = g_new(float, tx->pixels);
  g_mutex_init(&tx->cw_ramp_mutex);
  tx->cw_ramp_audio = NULL;
  tx->cw_ramp_rf    = NULL;
  tx_set_ramps(tx);
  create_dexp(0,                     // dexp channel, BETWEEN 0 and 3
              0,                     // run flag (to be switched on later)
              tx->buffer_size,       // TX input buffer size (number of complex samples)
              tx->mic_input_buffer,  // input buffer for DEXP
              tx->mic_input_buffer,  // output buffer for DEXP
              48000,                 // mic sample rate
              0.01,                  // tau
              0.025,                 // attack
              0.100,                 // release
              0.800,                 // hold
              10.0,                  // Expansion ratio, 20 dB
              0.75,                  // Hysteresis ratio
              0.05,                  // Trigger level, about -25 dB
              tx->buffer_size,       // filter size for the side filter
              0,                     // window type for side filter
              1000.0,                // low-cut of side filter
              2000.0,                // high-cut of side filter
              0,                     // side filter run flag (to be switched on later)
              0,                     // vox OFF (not yet implemented)
              0,                     // delay OFF
              0.050,                 // 50 msec delay (if used)
              NULL,                  // function to call upon VOX status change
              0,                     // anti-vox OFF (not yet implemented)
              1,                     // chunk size of antivox data
              1,                     // sample rate of antivox data
              1.0,                   // antivox gain
              1.0);                  // antivox tau
  t_print("%s: OpenChannel id=%d buffer_size=%d dsp_size=%d fft_size=%d dspRate=%d outputRate=%d\n",
          __func__,
          tx->id,
          tx->buffer_size,
          tx->dsp_size,
          tx->fft_size,
          tx->dsp_rate,                  // WDSP TX baseband sample rate (48k or 96k)
          tx->iq_output_rate);           // WDSP TX output sample rate
  OpenChannel(tx->id,                    // channel
              tx->buffer_size,           // in_size
              tx->dsp_size,              // dsp_size
              48000,                     // input_samplerate
              tx->dsp_rate,              // dsp_rate
              tx->iq_output_rate,        // output_samplerate
              1,                         // type (1=transmit)
              0,                         // state (do not run yet)
              0.010, 0.025, 0.0, 0.010,  // DelayUp, SlewUp, DelayDown, SlewDown
              1);                        // Wait for data in fexchange0
  //
  // Some WDSP settings that are never changed.
  // Most of these are the default anyway.
  // The "pre" generator is not used in this program anyway
  // ... and switch off "post" generator (this should not be necessary)
  //
  SetTXABandpassWindow(tx->id, 1);                      // 7-term Blackman-Harris
  SetTXABandpassRun(tx->id, 1);                         // enable TX bandpass
  SetTXACFIRRun(tx->id, SET(protocol == NEW_PROTOCOL));    // P2 firmware requires this
  SetTXAAMSQRun(tx->id, 0);                             // disable microphone noise gate
  SetTXAALCAttack(tx->id, 1);                           // ALC attac time-constant 1 msec
  SetTXAALCDecay(tx->id, 10);                           // ALC decay time-constant 10 msec
  SetTXAALCMaxGain(tx->id, 0);                          // ALC MaxGain set to 0db
  SetTXAALCSt(tx->id, 1);                               // TX ALC on (never switch it off!)
  SetTXAPreGenMode(tx->id, 0);                          // PreGen mode is "tone"
  SetTXAPreGenToneMag(tx->id, 0.0);                     // PreGen tone amplitude
  SetTXAPreGenToneFreq(tx->id, 0.0);                    // PreGen tone frequency
  SetTXAPreGenRun(tx->id, 0);                           // disable "pre" generator
  SetTXAPanelRun(tx->id, 1);                            // activate TX patch panel
  SetTXAPanelSelect(tx->id, 2);                         // use Mic I sample
  SetTXAPostGenRun(tx->id, 0);                          // Switch off "post" generator
  //
  // Now we have set up the transmitter, apply the
  // parameters stored in tx
  //
  tx_set_bandpass(tx);
  tx_set_deviation(tx);
  tx_set_equalizer(tx);
  tx_set_ctcss(tx);
  tx_set_am_carrier_level(tx);
  tx_set_ctcss(tx);
  tx_set_fft_size(tx);
  tx_set_latency(tx);
  tx_set_pre_emphasize(tx);
  tx_set_mic_gain(tx);
  tx_set_compressor(tx);
  tx_set_dexp(tx);
  tx_set_eq_ctfmode(tx);
  tx_set_mode(tx, vfo_get_tx_mode());
  tx_create_analyzer(tx);
  tx_set_detector(tx);
  tx_set_average(tx);
  tx_create_visual(tx);
  if (protocol == NEW_PROTOCOL || protocol == ORIGINAL_PROTOCOL) {
    tx_ps_setparams(tx);
  }
  return tx;
}

void tx_set_monitor(int state) {
  atomic_store_explicit(&mon_enabled, state ? 1 : 0, memory_order_relaxed);
}

int tx_get_monitor(void) {
  return atomic_load_explicit(&mon_enabled, memory_order_relaxed);
}

void tx_set_monitor_gain_db(double gain_db) {
  atomic_store_explicit(&tx_monitor_gain, pow(10.0, 0.05 * gain_db), memory_order_relaxed);
}

double tx_get_monitor_gain_db(void) {
  double monitor_gain = atomic_load_explicit(&tx_monitor_gain, memory_order_relaxed);
  return 20.0 * log10(monitor_gain);
}

void tx_set_monitor_post(int state) {
  atomic_store_explicit(&tx_monitor_post, state ? 1 : 0, memory_order_relaxed);
}

int tx_get_monitor_post(void) {
  return atomic_load_explicit(&tx_monitor_post, memory_order_relaxed);
}

void tx_set_rtty_sidetone_level(int percent) {
  atomic_store_explicit(&rtty_sidetone_level, CLAMP(percent, 0, 100), memory_order_relaxed);
}

int tx_get_rtty_sidetone_level(void) {
  return atomic_load_explicit(&rtty_sidetone_level, memory_order_relaxed);
}

static void tx_rtty_sidetone(TRANSMITTER *tx, int txmode) {
  RECEIVER *rx = active_receiver;
  int level = tx_get_rtty_sidetone_level();
  if (level == 0 || rx == NULL || !rx->local_audio ||
      (txmode != modeDIGL && txmode != modeDIGU) || !rtty_engine_is_active()) {
    tx->rtty_sidetone_started = 0;
    return;
  }
  // P1 is already 48 kHz; P2 IQ is 192 kHz. The RTTY tones are well
  // below Nyquist at 48 kHz. Match HPSDRmobile's direct I-component tap.
  int ratio = tx->ratio;
  int frames = tx->output_samples / ratio;
  if (!tx->rtty_sidetone_started) {
    tx->rtty_sidetone_prev_input = (float)tx->iq_output_buffer[0];
    tx->rtty_sidetone_prev_output = 0.0f;
    tx->rtty_sidetone_started = 1;
  }
  for (int i = 0; i < frames; i++) {
    float input = (float)tx->iq_output_buffer[2 * i * ratio];
    // 20 Hz one-pole DC blocker at 48 kHz, as in HPSDRmobile.
    float sample = input - tx->rtty_sidetone_prev_input +
                   0.9973854f * tx->rtty_sidetone_prev_output;
    tx->rtty_sidetone_prev_input = input;
    tx->rtty_sidetone_prev_output = sample;
    tx->monitor_input_i[i] = CLAMP(sample * (0.01f * level), -1.0f, 1.0f);
  }
  audio_write_rtty_sidetone(rx, tx->monitor_input_i, frames);
}

static int tx_monitor_allowed(TRANSMITTER *tx, int txmode) {
  return atomic_load_explicit(&mon_enabled, memory_order_relaxed) &&
         radio_is_transmitting() && !tune && !tx->twotone && !tx->noise &&
         txmode != modeCWU && txmode != modeCWL && !atomic_load_explicit(&CAT_rtty_is_active, memory_order_acquire) &&
         !tci_audio_tx_enabled();
}

int tx_monitor_audio_active(void) {
  if (transmitter == NULL) {
    return 0;
  }
  int txmode = vfo_get_tx_mode();
  if (!tx_monitor_allowed(transmitter, txmode)) {
    return 0;
  }
  return 1;
}

static void tx_monitor_write(float left, float right) {
  audio_write_monitor(active_receiver, left, right);
  // Protocol 2 has a dedicated RX-audio stream back to the radio. While the
  // TX monitor owns the active receiver audio sink, mirror the same monitor
  // samples to that stream so the radio headphones/speaker follow the host.
  if (protocol == NEW_PROTOCOL) {
    if (left > 1.0f) { left = 1.0f; }
    if (left < -1.0f) { left = -1.0f; }
    if (right > 1.0f) { right = 1.0f; }
    if (right < -1.0f) { right = -1.0f; }
    new_protocol_audio_samples((short)(left * 32767.0f),
                               (short)(right * 32767.0f));
  }
}

static void tx_monitor_p1_samples(TRANSMITTER *tx, int txmode, int index,
                                  short *left, short *right) {
  *left = 0;
  *right = 0;
  if (protocol != ORIGINAL_PROTOCOL || !tx_monitor_allowed(tx, txmode)) {
    return;
  }
  double monitor_gain = atomic_load_explicit(&tx_monitor_gain, memory_order_relaxed);
  double l;
  double r;
  if (atomic_load_explicit(&tx_monitor_post, memory_order_relaxed)) {
    l = monitor_gain * tx->iq_output_buffer[2 * index];
    r = monitor_gain * tx->iq_output_buffer[2 * index + 1];
  } else {
    double panel_gain = (txmode == modeDIGL || txmode == modeDIGU ||
                         capture_state == CAP_XMIT || capture_state == CAP_XMIT_DONE)
                        ? 1.0
                        : pow(10.0, tx->mic_gain * 0.05);
    l = r = monitor_gain * panel_gain * tx->mic_input_buffer[2 * index];
  }
  if (l > 1.0) { l = 1.0; }
  if (l < -1.0) { l = -1.0; }
  if (r > 1.0) { r = 1.0; }
  if (r < -1.0) { r = -1.0; }
  *left = (short)(l * 32767.0);
  *right = (short)(r * 32767.0);
}

static void tx_monitor_pre_input(TRANSMITTER *tx, int txmode) {
  if (atomic_load_explicit(&tx_monitor_post, memory_order_relaxed) ||
      !tx_monitor_allowed(tx, txmode)) {
    return;
  }
  // Mic PreAmp is already present in mic_input_buffer for physical microphone
  // sources. Mic Gain itself is the WDSP PanelGain, so apply the same gain to
  // the monitor copy only. DIGL/DIGU and captured/voice-keyer TX deliberately
  // use 0 dB PanelGain in the real TX path and must do so here too.
  double monitor_gain = atomic_load_explicit(&tx_monitor_gain, memory_order_relaxed);
  double panel_gain = (txmode == modeDIGL || txmode == modeDIGU ||
                       capture_state == CAP_XMIT || capture_state == CAP_XMIT_DONE)
                      ? 1.0
                      : pow(10.0, tx->mic_gain * 0.05);
  for (int i = 0; i < tx->samples; i++) {
    double sample = monitor_gain * panel_gain * tx->mic_input_buffer[2 * i];
    tx_monitor_write(sample, sample);
  }
}

static void tx_monitor_processed_output(TRANSMITTER *tx, int txmode) {
  if (!atomic_load_explicit(&tx_monitor_post, memory_order_relaxed) ||
      !tx_monitor_allowed(tx, txmode)) {
    return;
  }
  double monitor_gain = atomic_load_explicit(&tx_monitor_gain, memory_order_relaxed);
  for (int i = 0; i < tx->output_samples; i++) {
    tx->monitor_input_i[i] = (float)tx->iq_output_buffer[2 * i];
    tx->monitor_input_q[i] = (float)tx->iq_output_buffer[2 * i + 1];
  }
  if (tx->iq_output_rate == 48000) {
    for (int i = 0; i < tx->output_samples; i++) {
      tx_monitor_write(monitor_gain * tx->monitor_input_i[i],
                       monitor_gain * tx->monitor_input_q[i]);
    }
    return;
  }
  int out_i = 0;
  int out_q = 0;
  if (tx->monitor_resampler_i == NULL || tx->monitor_resampler_q == NULL) {
    return;
  }
  xresampleFV(tx->monitor_input_i, tx->monitor_output_i, tx->output_samples,
              &out_i, tx->monitor_resampler_i);
  xresampleFV(tx->monitor_input_q, tx->monitor_output_q, tx->output_samples,
              &out_q, tx->monitor_resampler_q);
  int frames = min(out_i, out_q);
  for (int i = 0; i < frames; i++) {
    tx_monitor_write(monitor_gain * tx->monitor_output_i[i],
                     monitor_gain * tx->monitor_output_q[i]);
  }
}

//////////////////////////////////////////////////////////////////////////
//
// tx_add_mic_sample, tx_full_buffer,  tx_add_ps_iq_samples form the
// "TX engine"
//
//////////////////////////////////////////////////////////////////////////

static void tx_full_buffer(TRANSMITTER *tx) {
  long isample;
  long qsample;
  double gain;
  double *dp;
  int j;
  int error;
  int cwmode;
  int sidetone = 0;
  static int txflag = 0;
  // It is important to query the TX mode and tune only *once* within this function, to assure that
  // the two "if (cwmode)" clauses give the same result.
  // cwmode only valid in the old protocol, in the new protocol we use a different mechanism
  int txmode = vfo_get_tx_mode();
  if (!radio_is_transmitting() || !rtty_engine_is_active()) {
    tx->rtty_sidetone_started = 0;
  }
  cwmode = (txmode == modeCWL || txmode == modeCWU) && !tune && !tx->twotone && !tx->noise;
  switch (protocol) {
  case ORIGINAL_PROTOCOL:
    gain = 32767.0; // 16 bit
    break;
  case NEW_PROTOCOL:
    gain = 8388607.0; // 24 bit
    break;
  default:
    // gain is not used, since samples are floating point
    gain = 1.0;
    break;
  }
  if (cwmode) {
    //
    // clear VOX peak level in case is it non-zero.
    //
    clear_vox();
    //
    // Note that WDSP is not needed, but we still call it (and discard the
    // results) since this  may help in correct slew-up and slew-down
    // of the TX engine. The mic input buffer is zeroed out in CW mode.
    //
    // The main reason why we do NOT constructe an artificial microphone
    // signal to generate the RF pulse is that we do not want MicGain
    // and equalizer settings to interfere.
    //
    fexchange0(tx->id, tx->mic_input_buffer, tx->iq_output_buffer, &error);
    //
    // Construct our CW TX signal in tx->iq_output_buffer for the sole
    // purpose of displaying them in the TX panadapter
    //
    dp = tx->iq_output_buffer;
    // These are the I/Q samples that describe our CW signal
    // The only use we make of it is displaying the spectrum.
    for (j = 0; j < tx->output_samples; j++) {
      *dp++ = 0.0;
      *dp++ = tx->cw_sig_rf[j];
    }
  } else {
    //
    // DEXP supplies the frequency-selective detector level used by VOX.
    // VOX itself retains its own threshold, hang time and PTT delay.
    //
    // DL1YCF:
    // The FM pre-emphasis filter in WDSP has maximum unit
    // gain at about 3000 Hz, so that it attenuates at 300 Hz
    // by about 20 dB and at 1000 Hz by about 10 dB.
    // Natural speech has much energy at frequencies below 1000 Hz
    // which will therefore aquire only little energy, such that
    // FM sounds rather "thin".
    //
    // At the expense of having some distortion for the highest
    // frequencies, we amplify the mic samples here by 15 dB
    // when doing FM, such that enough "punch" remains after the
    // FM pre-emphasis filter.
    //
    // If ALC happens before FM pre-emphasis, this has little effect
    // since the additional gain applied here will most likely be
    // compensated by ALC, so it is important to have FM pre-emphasis
    // before ALC (checkbox in tx_menu checked, that is, pre_emphasis==0).
    //
    if (txmode == modeFMN && !tune) {
      for (int i = 0; i < 2 * tx->samples; i += 2) {
        tx->mic_input_buffer[i] *= 5.6234;  // 20*Log(5.6234) is 15
      }
    }
    //
    // The DownwardExpander is used *outside* WDSP channels. We use a single
    // DEXP with id=0. GetDEXPPeakSignal() returns its detector envelope; it
    // does not use the DEXP attack/hold/release state as the VOX decision.
    //
    xdexp(0);
    double dexp_peak = 0.0;
    GetDEXPPeakSignal(0, &dexp_peak);
    update_vox(dexp_peak);
    // VOX must inspect the DEXP detector before a pending VOX-owned TX OFF
    // replaces this block with zeroes. Renewed speech can therefore cancel
    // the drain and the complete first resumed block reaches WDSP.
    if (tx_off_zero_input_block()) {
      memset(tx->mic_input_buffer, 0,
             (size_t) 2 * tx->buffer_size * sizeof *tx->mic_input_buffer);
    }
    tx_monitor_pre_input(tx, txmode);
    fexchange0(tx->id, tx->mic_input_buffer, tx->iq_output_buffer, &error);
    if (error != 0) {
      t_print("tx_full_buffer: id=%d fexchange0: error=%d\n", tx->id, error);
    } else {
      tx_monitor_processed_output(tx, txmode);
    }
  }
  if (tx->displaying && !(tx->puresignal && tx->feedback) &&
      !atomic_load_explicit(&CAT_rtty_is_active, memory_order_acquire)) {
    g_mutex_lock(&tx->display_mutex);
    g_mutex_lock(&tx->analyzer_mutex);
    Spectrum0(1, tx->id, 0, 0, tx->iq_output_buffer);
    g_mutex_unlock(&tx->analyzer_mutex);
    g_mutex_unlock(&tx->display_mutex);
  }
  if (radio_is_transmitting()) {
    if (!tx_off_output_enabled()) {
      goto tx_off_output_done;
    }
    if (tx->do_scale) {
      gain = gain * tx->drive_scale;
    }
    if (txflag == 0 && protocol == NEW_PROTOCOL) {
      //
      // this is the first time (after a pause) that we send TX samples
      // so send some "silence" to pre-fill the sample buffer to
      // suppress underflows if one of the following buckets comes
      // a little late.
      //
      for (j = 0; j < 1024; j++) {
        new_protocol_iq_samples(0, 0);
      }
    }
    txflag = 1;
    //
    //  When doing CW, we do not need WDSP since Q(t) = cw_sig_rf(t) and I(t)=0
    //  For the old protocol where the IQ and audio samples are tied together, we can
    //  easily generate a synchronous side tone
    //
    //  Note that the CW shape buffer is tied to the mic sample rate (48 kHz).
    //
    if (atomic_load_explicit(&CAT_rtty_is_active, memory_order_acquire)) {
      /*
       * Native RTTY: ITA2 timing and continuous-phase MARK/SPACE FSK are
       * generated sample-accurately in rtty_engine, bypassing WDSP audio.
       */
      int txmode = vfo_get_tx_mode();
      rtty_engine_render_iq(tx->iq_output_buffer, tx->output_samples, tx->iq_output_rate, txmode);
      /*
       * Feed the TX analyzer with the actual native-RTTY I/Q block.  The
       * normal Spectrum0() call above sees the WDSP output, which native
       * RTTY deliberately replaces only here.
       */
      if (tx->displaying && !(tx->puresignal && tx->feedback)) {
        g_mutex_lock(&tx->display_mutex);
        g_mutex_lock(&tx->analyzer_mutex);
        Spectrum0(1, tx->id, 0, 0, tx->iq_output_buffer);
        g_mutex_unlock(&tx->analyzer_mutex);
        g_mutex_unlock(&tx->display_mutex);
      }
      for (j = 0; j < tx->output_samples; j++) {
        double is = tx->iq_output_buffer[j * 2];
        double qs = tx->iq_output_buffer[(j * 2) + 1];
        double rtty_gain = (protocol == NEW_PROTOCOL) ? (0.896 * gain) : gain;
#if defined(__clang__)
        isample = q_round(is, rtty_gain);
        qsample = q_round(qs, rtty_gain);
#else
        isample = (long)(is * rtty_gain + (is >= 0.0 ? 0.5 : -0.5));
        qsample = (long)(qs * rtty_gain + (qs >= 0.0 ? 0.5 : -0.5));
#endif
        switch (protocol) {
        case ORIGINAL_PROTOCOL:
          old_protocol_iq_samples(isample, qsample, 0);
          break;
        case NEW_PROTOCOL:
          new_protocol_iq_samples(isample, qsample);
          break;
        }
      }
      // Monitor only after this native IQ block has been handed to the protocol.
      tx_rtty_sidetone(tx, txmode);
    } else if (cwmode) {
      //
      // "pulse shape case":
      // directly produce the I/Q samples. For a continuous zero-frequency
      // carrier (as needed for CW) I(t)=1 and Q(t)=0 everywhere. We shape I(t)
      // with the pulse envelope. We also produce a side tone with same shape.
      // Note that tx->iq_output_buffer is not used. Therefore, all the
      // SetTXAPostGen functions are not needed for CW!
      //
      // "Side tone to radio" treatment:
      // old protocol: done HERE
      // new protocol: already done in tx_add_mic_sample
      //
      switch (protocol) {
      case ORIGINAL_PROTOCOL: {
        //
        // An inspection of the IQ samples produced by WDSP when TUNEing shows
        // that the amplitude of the pulse is in I (in the range 0.0 - 1.0)
        // and Q should be zero
        // Note that we re-cycle the TXIQ pulse shape here to generate the
        // side tone sent to the radio.
        // Apply a minimum side tone volume for CAT CW messages.
        //
        int vol = cw_keyer_sidetone_volume;
        if (vol == 0 && atomic_load_explicit(&CAT_cw_is_active, memory_order_acquire)) { vol = 12; }
        double sidevol = 64.0 * vol; // between 0.0 and 8128.0
        for (j = 0; j < tx->output_samples; j++) {
          double ramp = tx->cw_sig_rf[j];       // between 0.0 and 1.0
          // isample = floor(gain * ramp + 0.5);   // always non-negative, isample is just the pulse envelope
          // replacement
          isample = (long)(gain * ramp + 0.5);  // always non-negative, isample is just the pulse envelope
          sidetone = sidevol * ramp * sine_generator(&p1radio, &p2radio, cw_keyer_sidetone_frequency);
          old_protocol_iq_samples(isample, 0, sidetone);
        }
      }
      break;
      case NEW_PROTOCOL:
        //
        // An inspection of the IQ samples produced by WDSP when TUNEing shows
        // that the amplitude of the pulse is in I (in the range 0.0 - 0.896)
        // and Q should be zero:
        // In the P2 WDSP TXA chain, there is a compensating FIR filter at the very end
        // that reduces the amplitude of a full-amplitude zero-frequency signal.
        //
        // This is why we apply the factor 0.896 HERE.
        //
        for (j = 0; j < tx->output_samples; j++) {
          double ramp = tx->cw_sig_rf[j];                  // between 0.0 and 1.0
          // isample = floor(0.896 * gain * ramp + 0.5);      // always non-negative, isample is just the pulse envelope
          // replacement
          isample = (long)(0.896 * gain * ramp + 0.5);     // always non-negative, isample is just the pulse envelope
          new_protocol_iq_samples(isample, 0);
        }
        break;
      }
    } else {
      //
      // Original code without pulse shaping and without side tone
      //
      for (j = 0; j < tx->output_samples; j++) {
        double is, qs;
        is = tx->iq_output_buffer[j * 2];
        qs = tx->iq_output_buffer[(j * 2) + 1];
        // isample = is >= 0.0 ? (long)floor(is * gain + 0.5) : (long)ceil(is * gain - 0.5);
        // qsample = qs >= 0.0 ? (long)floor(qs * gain + 0.5) : (long)ceil(qs * gain - 0.5);
        // replacement
#if defined(__clang__)
        isample = q_round(is, gain);
        qsample = q_round(qs, gain);
#else
        isample = (long)(is * gain + (is >= 0.0 ? 0.5 : -0.5));
        qsample = (long)(qs * gain + (qs >= 0.0 ? 0.5 : -0.5));
#endif
        switch (protocol) {
        case ORIGINAL_PROTOCOL: {
          short monitor_left;
          short monitor_right;
          tx_monitor_p1_samples(tx, txmode, j, &monitor_left, &monitor_right);
          old_protocol_iq_audio_samples(isample, qsample, monitor_left, monitor_right);
        }
        break;
        case NEW_PROTOCOL:
          new_protocol_iq_samples(isample, qsample);
          break;
        }
      }
    }
tx_off_output_done:
    // This is the last producer-visible point at which the WDSP tail
    // can be inspected and a P1/P2 sequence fence placed.
    tx_off_output_block(tx);
  } else {   // radio_is_transmitting()
    if (txflag == 1 && protocol == NEW_PROTOCOL) {
      //
      // We arrive here ONCE after a TX -> RX transition
      // and send 240 zero samples to make sure the the
      // 0...239 samples that remain in the ring buffer
      // after stopping the TX are zero and won't produce
      // an unwanted signal after the next RX -> TX transition.
      //
      for (j = 0; j < 240; j++) {
        new_protocol_iq_samples(0, 0);
      }
    }
    txflag = 0;
  }
}

void tx_add_mic_sample(TRANSMITTER *tx, float mic_sample) {
  int txmode = vfo_get_tx_mode();
  double mic_sample_double;
  int i, j;
  mic_sample_double = (double) mic_sample;
  //
  // Mic PreA belongs to the physical microphone sources.  At this point
  // mic_sample contains the radio microphone, the local computer microphone,
  // or their sum.  Apply the extra gain before DEXP/VOX so their detector sees
  // the same microphone level that enters the TX audio chain.
  //
  // TCI TX audio and captured/voice-keyer replay replace this value below and
  // therefore deliberately do not inherit Mic PreA.  Digital modes retain
  // their fixed 0 dB input path.
  //
  if (tx->addgain_enable && txmode != modeDIGL && txmode != modeDIGU) {
    mic_sample_double *= pow(10.0, tx->addgain_gain * 0.05);
  }
  tci_get_next_mic_sample(&mic_sample_double);
  //
  // If there is captured data to re-play, replace incoming
  // mic samples by captured data.
  //
  if (capture_state == CAP_XMIT) {
    if (capture_replay_pointer < capture_record_pointer) {
      mic_sample_double = capture_data[capture_replay_pointer++];
    } else {
      // switching the state to XMIT_DONE takes care that the
      // originating action is "pressed" only once
      capture_state = CAP_XMIT_DONE;
      schedule_action(capture_trigger_action, PRESSED, 0);
    }
  }
  //
  // silence TX audio if tuning or when doing CW,
  // to prevent firing VOX
  // (perhaps not really necessary, but can do no harm)
  //
  if (tune || txmode == modeCWL || txmode == modeCWU) {
    mic_sample_double = 0.0;
  }
  // A normal MOX/PTT OFF keeps the already collected part of the current
  // WDSP block, but rejects every new sample arriving after PTT release.
  if (tx_off_zero_input_samples()) {
    mic_sample_double = 0.0;
  }
  //
  // shape CW pulses when doing CW and transmitting, else nullify them
  //
  if ((txmode == modeCWL || txmode == modeCWU) && radio_is_transmitting()) {
    int updown;
    float cwsample;
    //
    //  'deskHPSDR' CW sets the variables cw_key_up and cw_key_down
    //  to the number of samples for the next down/up sequence.
    //  cw_key_down can be zero, for inserting some space
    //
    //  We HAVE TO shape the signal to avoid hard clicks to be
    //  heard way beside our frequency. The envelope (ramp function)
    //  is stored in cw_ramp_rf[0::cw_ramp_rf_len], so we "move" the
    //  pointer cw_ramp_rf_ptr between the edges.
    //
    //  In the same way, cw_ramp_audio, cw_ramp_audio_len,
    //  and cw_ramp_audio_ptr are used to shape the envelope of
    //  the side tone pulse.
    //
    //  Note that usually, the pulse is much broader than the ramp,
    //  that is, cw_key_down and cw_key_up are much larger than
    //  the ramp length.
    //
    //  We arrive here once per microphone sample. This means, that
    //  we have to produce tx->ratio RF samples and one sidetone
    //  sample.
    //
    cw_not_ready = 0;
    if (cw_key_down > 0) {
      cw_key_down--;            // decrement key-up counter
      updown = 1;
    } else {
      if (cw_key_up > 0) {
        cw_key_up--;  // decrement key-down counter
      }
      updown = 0;
    }
    //
    // Shape RF pulse and side tone.
    //
    j = tx->ratio * tx->samples; // pointer into cw_rf_sig
    if (g_mutex_trylock(&tx->cw_ramp_mutex)) {
      double val;
      if (updown) {
        if (tx->cw_ramp_audio_ptr < tx->cw_ramp_audio_len) {
          tx->cw_ramp_audio_ptr++;
        }
        val = tx->cw_ramp_audio[tx->cw_ramp_audio_ptr];
        for (i = 0; i < tx->ratio; i++) {
          if (tx->cw_ramp_rf_ptr < tx->cw_ramp_rf_len) {
            tx->cw_ramp_rf_ptr++;
          }
          tx->cw_sig_rf[j++] = tx->cw_ramp_rf[tx->cw_ramp_rf_ptr];
        }
      } else {
        if (tx->cw_ramp_audio_ptr > 0) {
          tx->cw_ramp_audio_ptr--;
        }
        val = tx->cw_ramp_audio[tx->cw_ramp_audio_ptr];
        for (i = 0; i < tx->ratio; i++) {
          if (tx->cw_ramp_rf_ptr > 0) {
            tx->cw_ramp_rf_ptr--;
          }
          tx->cw_sig_rf[j++] = tx->cw_ramp_rf[tx->cw_ramp_rf_ptr];
        }
      }
      // Apply a minimum side tone volume for CAT CW messages.
      int vol = cw_keyer_sidetone_volume;
      if (vol == 0 && atomic_load_explicit(&CAT_cw_is_active, memory_order_acquire)) { vol = 12; }
      cwsample = 0.00196 * vol * val * sine_generator(&p1local, &p2local, cw_keyer_sidetone_frequency);
      g_mutex_unlock(&tx->cw_ramp_mutex);
    } else {
      //
      // This can happen if the CW ramp width is changed while transmitting
      // Simply insert a "hard zero".
      //
      cwsample = 0.0;
      for (i = 0; i < tx->ratio; i++) {
        tx->cw_sig_rf[j++] = 0.0;
      }
    }
    //
    // cw_keyer_sidetone_volume is in the range 0...127 so cwsample is 0.00 ... 0.25
    //
    if (active_receiver->local_audio) {
      cw_audio_write(active_receiver, cwsample);
    }
    //
    // In the new protocol, we MUST maintain a constant flow of audio samples to the radio
    // (at least for ANAN-200D and ANAN-7000 internal side tone generation)
    // So we ship out audio: silence if CW is internal, side tone if CW is local.
    //
    // Furthermore, for each audio sample we have to create four TX samples. If we are at
    // the beginning of the ramp, these are four zero samples, if we are at the, it is
    // four unit samples, and in-between, we use the values from cwramp192.
    // Note that this ramp has been extended a little, such that it begins with four zeros
    // and ends with four times 1.0.
    //
    if (protocol == NEW_PROTOCOL) {
      int s = 0;
      //
      // The scaling should ensure that a deskHPSDR-generated side tone
      // has the same volume than a FGPA-generated one.
      // Note cwsample = 0.00196 * level = 0.0 ... 0.25
      //
      if (!cw_keyer_internal || atomic_load_explicit(&CAT_cw_is_active, memory_order_acquire)) {
        if (device == NEW_DEVICE_SATURN) {
          //
          // This comes from an analysis of the G2 sidetone
          // data path:
          // level 0...127 ==> amplitude 0...32767
          //
          s = (int)(cwsample * 131000.0);
        } else {
          //
          // This factor has been measured on my ANAN-7000 and implies
          // level 0...127 ==> amplitude 0...8191
          //
          s = (int)(cwsample * 32768.0);
        }
      }
      new_protocol_cw_audio_samples(s, s);
    }
  } else {
    //
    //  If no longer transmitting, or no longer doing CW: reset pulse shaper.
    //  This will also swallow any pending CW and wipe out the buffers
    //  In order to tell rigctl etc. that CW should be aborted, we also use the cw_not_ready flag.
    //
    cw_not_ready = 1;
    cw_key_up = 0;
    if (cw_key_down > 0) { cw_key_down--; }  // in case it occured before the RX/TX transition
    tx->cw_ramp_audio_ptr = 0;
    tx->cw_ramp_rf_ptr = 0;
    // insert "silence" in CW audio and TX IQ buffers
    j = tx->ratio * tx->samples;
    for (i = 0; i < tx->ratio; i++) {
      tx->cw_sig_rf[j++] = 0.0;
    }
  }
  tx->mic_input_buffer[tx->samples * 2] = mic_sample_double;
  tx->mic_input_buffer[(tx->samples * 2) + 1] = 0.0;  //mic_sample_double;
  tx->samples++;
  if (tx->samples == tx->buffer_size) {
    tx_full_buffer(tx);
    tx->samples = 0;
  }
}

void tx_add_ps_iq_samples(const TRANSMITTER *tx, double i_sample_tx, double q_sample_tx, double i_sample_rx,
                          double q_sample_rx) {
  RECEIVER *tx_feedback = receiver[PS_TX_FEEDBACK];
  RECEIVER *rx_feedback = receiver[PS_RX_FEEDBACK];
  //t_print("add_ps_iq_samples: samples=%d i_rx=%f q_rx=%f i_tx=%f q_tx=%f\n",rx_feedback->samples, i_sample_rx,q_sample_rx,i_sample_tx,q_sample_tx);
  if (tx->do_scale) {
    tx_feedback->iq_input_buffer[tx_feedback->samples * 2] = i_sample_tx * tx->drive_iscal;
    tx_feedback->iq_input_buffer[(tx_feedback->samples * 2) + 1] = q_sample_tx * tx->drive_iscal;
  } else {
    tx_feedback->iq_input_buffer[tx_feedback->samples * 2] = i_sample_tx;
    tx_feedback->iq_input_buffer[(tx_feedback->samples * 2) + 1] = q_sample_tx;
  }
  rx_feedback->iq_input_buffer[rx_feedback->samples * 2] = i_sample_rx;
  rx_feedback->iq_input_buffer[(rx_feedback->samples * 2) + 1] = q_sample_rx;
  tx_feedback->samples = tx_feedback->samples + 1;
  rx_feedback->samples = rx_feedback->samples + 1;
  if (rx_feedback->samples >= rx_feedback->buffer_size) {
    if (radio_is_transmitting()) {
      int txmode = vfo_get_tx_mode();
      int cwmode = (txmode == modeCWL || txmode == modeCWU) && !tune && !tx->twotone && !tx->noise;
      if (!cwmode) {
        //
        // Since we are not using WDSP in CW transmit, it also makes little sense to
        // deliver feedback samples
        //
        pscc(tx->id, rx_feedback->buffer_size, tx_feedback->iq_input_buffer, rx_feedback->iq_input_buffer);
      }
      if (tx->displaying && tx->feedback) {
        g_mutex_lock(&rx_feedback->display_mutex);
        g_mutex_lock(&rx_feedback->analyzer_mutex);
        Spectrum0(1, rx_feedback->id, 0, 0, rx_feedback->iq_input_buffer);
        g_mutex_unlock(&rx_feedback->analyzer_mutex);
        g_mutex_unlock(&rx_feedback->display_mutex);
      }
    }
    rx_feedback->samples = 0;
    tx_feedback->samples = 0;
  }
}

void tx_set_displaying(TRANSMITTER *tx) {
  if (tx->displaying) {
    if (tx->update_timer_id > 0) {
      g_source_remove(tx->update_timer_id);
    }
    tx->update_timer_id = gdk_threads_add_timeout_full(G_PRIORITY_HIGH_IDLE, 1000 / tx->fps, tx_update_display,
      (gpointer) tx, NULL);
  } else {
    if (tx->update_timer_id > 0) {
      g_source_remove(tx->update_timer_id);
      tx->update_timer_id = 0;
    }
  }
}

void tx_set_filter(TRANSMITTER *tx) {
  double old_display_span = tx_display_span_hz(tx);
  int txmode = vfo_get_tx_mode();
  // load default values (0 < low < high), defaults: low=150, high=2850
  int low  = tx_filter_low;
  int high = tx_filter_high;
  int txvfo = vfo_get_tx_vfo();
  int rxvfo = active_receiver->id;
  tx->deviation = vfo[txvfo].deviation;
  if (tx->use_rx_filter) {
    //
    // Use only 'compatible' parts of RX filter settings
    // to change TX values
    // (important for split operation with different modes)
    //
    int rxmode = vfo[rxvfo].mode;
    FILTER *mode_filters = filters[rxmode];
    const FILTER *filter = &mode_filters[vfo[rxvfo].filter];
    switch (rxmode) {
    case modeDSB:
    case modeAM:
    case modeSAM:
    case modeSPEC:
    case modeFMN:
      high =  filter->high;
      break;
    case modeLSB:
    case modeDIGL:
      high = -filter->low;   // always positive, high audio end
      low  = -filter->high;  // always positive, low audio end
      break;
    case modeUSB:
    case modeDIGU:
      high = filter->high;
      low  = filter->low;
      break;
    }
    t_print("%s: tx->use_rx_filter: %d, set RX filter high %d, set RX filter low %d\n", __func__, tx->use_rx_filter,
            high, low);
  }
  switch (txmode) {
  case modeCWL:
  case modeCWU:
    // Our CW signal is always at zero in IQ space, but note
    // WDSP is by-passed anyway.
    tx->filter_low  = -150;
    tx->filter_high = 150;
    break;
  case modeDSB:
  case modeAM:
  case modeSAM:
  case modeSPEC:
    // disregard the "low" value and use (-high, high)
    // FMN: filtering is applied to the  signal *before* the FM modulator
    tx->filter_low = -high;
    tx->filter_high = high;
    break;
  case modeFMN:
    //
    // FMN: the TX bandpass is applied to the signal *before* the FM modulator.
    //      While WDSP is (meanwhile) more flexible here, deskHPSDR still assumes
    //      that the max audio frequency used in FMN is 3000 Hz.
    //      BTW, the FM modulator then contains an additional bandpass filter
    //      with corner frequencies from Carsons's rule, +/-(Deviation + AudioHighCut)
    //
    tx->filter_low = -3000;
    tx->filter_high = 3000;
    break;
  case modeLSB:
  case modeDIGL:
    // in IQ space, the filter edges are (-high, -low)
    tx->filter_low = -high;
    tx->filter_high = -low;
    break;
  case modeUSB:
  case modeDIGU:
    // in IQ space, the filter edges are (low, high)
    tx->filter_low = low;
    tx->filter_high = high;
    break;
  case modeDRM:
    // I have no idea  what this is good for
    tx->filter_low = 7000;
    tx->filter_high = 17000;
    break;
    t_print("%s: set TX filter high %d, set TX filter low %d\n", __func__, tx->filter_high, tx->filter_low);
  }
  tx_set_bandpass(tx);
  tx_set_deviation(tx);
  /* Reconfigure only when the filter change crosses a display-span tier. */
  if (tx->analyzer_created && tx_display_span_hz(tx) != old_display_span) {
    tx_set_analyzer(tx);
  }
}

void tx_set_framerate(TRANSMITTER *tx) {
  //
  // When changing the TX display frame rate, the TX display update timer
  // has to be restarted, as well as the initializer
  //
  tx_set_analyzer(tx);
  tx_set_displaying(tx);
}

///////////////////////////////////////////////////////
//
// WDSP wrappers.
// Calls to WDSP functions above this line should be
// kept to a minimum, and in general a call to a WDSP
// function should only occur *once* in the program,
// at best in a wrapper.
//
////////////////////////////////////////////////////////

void tx_close(const TRANSMITTER *tx) {
  if (tx->monitor_resampler_i != NULL) {
    destroy_resampleFV(tx->monitor_resampler_i);
  }
  if (tx->monitor_resampler_q != NULL) {
    destroy_resampleFV(tx->monitor_resampler_q);
  }
  g_free(tx->monitor_input_i);
  g_free(tx->monitor_input_q);
  g_free(tx->monitor_output_i);
  g_free(tx->monitor_output_q);
  CloseChannel(tx->id);
}

void tx_create_analyzer(TRANSMITTER *tx) {
  int rc;
  XCreateAnalyzer(tx->id, &rc, 262144, 1, 1, NULL);
  if (rc != 0) {
    t_print("CreateAnalyzer failed for TXid=%d\n", tx->id);
  } else {
    tx->analyzer_created = 1;
    tx_set_analyzer(tx);
  }
}

double tx_get_alc(const TRANSMITTER *tx) {
  double alc;
  switch (tx->alcmode) {
  case ALC_PEAK:
  default:
    alc = GetTXAMeter(tx->id, TXA_ALC_PK);
    break;
  case ALC_AVERAGE:
    alc = GetTXAMeter(tx->id, TXA_ALC_AV);
    break;
  case ALC_GAIN:
    alc = GetTXAMeter(tx->id, TXA_ALC_GAIN);
    break;
  }
  return alc;
}

int tx_get_pixels(TRANSMITTER *tx) {
  int rc;
  g_mutex_lock(&tx->analyzer_mutex);
  GetPixels(tx->id, 0, tx->pixel_samples, &rc);
  g_mutex_unlock(&tx->analyzer_mutex);
  return rc;
}

double tx_display_span_hz(const TRANSMITTER *tx) {
  int mode = vfo_get_tx_mode();
  /*
   * Adapt the normal TX panadapter span to the actual sideband filter
   * width. This keeps standard SSB easy to assess while retaining enough
   * room for ESSB. The duplex/dialog display keeps its existing 24 kHz
   * analyzer span; it already displays only the centre quarter through
   * its 4x pixel count.
   */
  if (tx != NULL && tx->dialog == NULL &&
      (mode == modeLSB || mode == modeUSB || mode == modeDIGL || mode == modeDIGU)) {
    int filter_width = abs(tx->filter_high - tx->filter_low);
    if (filter_width < 3000) {
      return 6000.0;
    }
    if (filter_width <= 4500) {
      return 12000.0;
    }
  }
  return 24000.0;
}

void tx_set_analyzer(TRANSMITTER *tx) {
  int flp[] = {0};
  const double keep_time = 0.1;
  const int n_pixout = 1;
  const int spur_elimination_ffts = 1;
  const int data_type = 1;
  const double kaiser_pi = 14.0;
  // const double fscLin = 0;
  // const double fscHin = 0;
  //
  // The normal TX spectrum uses a filter-dependent span in sideband modes
  // and 24 kHz otherwise. The duplex/dialog analyzer remains 24 kHz wide. This fraction
  // determines how much to clip from both sides.
  //
  // The display resolution is (span / pixels), so the minimum afft size such
  // that the FFT resolution reaches this value is sample_rate * pixels / span.
  // Some examples for the needed FFT size (rounded up to the next power of two
  // and no lower than 16386):
  //
  // Measurements on a RaspPi5 indicate that using analyzer FFT sizes up to 65536
  // does not significantly increase the CPU demand.
  //
  // TX display width         TX sample rate         Analyzer FFT
  // --------------------------------------------------------------
  //    1536                    48k                   3072 --> 16384
  //    1536                   192k                            16384
  //    1024                   768k                            32768
  //    1536                   768k                  49152 --> 65536
  //    1024                  1536k                            65536
  //
  const double display_span = tx_display_span_hz(tx);
  const double display_half_span = 0.5 * display_span;
  int mode = vfo_get_tx_mode();
  int afft_size;
  /*
   * CW is a single keyed carrier. A large display FFT makes the TX
   * panadapter rise visibly long after RF is already present, especially
   * with Protocol 2 at 192 kHz (65536 samples are about 341 ms).
   * Keep CW at the existing 16384 minimum; other modes retain the
   * span/pixel-derived FFT sizing.
   */
  if (mode == modeCWL || mode == modeCWU) {
    afft_size = 16384;
  } else {
    afft_size = (int)(((double) tx->iq_output_rate * (double) tx->pixels) / display_span);
    if (afft_size <= 16384) {
      afft_size = 16384;       // our previous fixed value
    } else if (afft_size <= 32768) {
      afft_size = 32768;       // next step
    } else {
      afft_size = 65536;       // this shall be the maximum
    }
  }
  const double fscLin = afft_size * (0.5 - display_half_span / tx->iq_output_rate);
  const double fscHin = afft_size * (0.5 - display_half_span / tx->iq_output_rate);
  const int stitches = 1;
  const int calibration_data_set = 0;
  const double span_min_freq = 0.0;
  const double span_max_freq = 0.0;
  const int clip = 0;
  const int window_type = 5;
  const int pixels = tx->pixels;
  int overlap;
  int max_w = afft_size + (int) min(keep_time * (double) tx->iq_output_rate,
                                    keep_time * (double) afft_size * (double) tx->fps);
  overlap = (int) max(0.0, ceil(afft_size - (double) tx->iq_output_rate / (double) tx->fps));
  t_print("TX SetAnalyzer fft_size=%d overlap=%d pixels=%d\n", afft_size, overlap, tx->pixels);
  g_mutex_lock(&tx->analyzer_mutex);
  SetAnalyzer(tx->id,                // id of the TXA channel
              n_pixout,              // 1 = "use same data for scope and waterfall"
              spur_elimination_ffts, // 1 = "no spur elimination"
              data_type,             // 1 = complex input data (I & Q)
              flp,                   // vector with one elt for each LO frequency, 1 if high-side LO, 0 otherwise
              afft_size,             // size of the fft, i.e., number of input samples
              tx->output_samples,    // number of samples transferred for each OpenBuffer()/CloseBuffer()
              window_type,           // 4 = Hamming
              kaiser_pi,             // PiAlpha parameter for Kaiser window
              overlap,               // number of samples each fft (other than the first) is to re-use from the previous
              clip,                  // number of fft output bins to be clipped from EACH side of each sub-span
              fscLin,                // number of bins to clip from low end of entire span
              fscHin,                // number of bins to clip from high end of entire span
              pixels,                // number of pixel values to return.  may be either <= or > number of bins
              stitches,              // number of sub-spans to concatenate to form a complete span
              calibration_data_set,  // identifier of which set of calibration data to use
              span_min_freq,         // frequency at first pixel value8192
              span_max_freq,         // frequency at last pixel value
              max_w                  // max samples to hold in input ring buffers
             );
  g_mutex_unlock(&tx->analyzer_mutex);
  if (receiver[PS_RX_FEEDBACK] != NULL) {
    rx_set_analyzer(receiver[PS_RX_FEEDBACK]);
  }
}

// --- TX Levels: Fenster steuern ---
static inline void tx_levels_show(TRANSMITTER *tx) {
  int txmode = vfo_get_tx_mode();
  if (!tx || !tx->show_levels || tune) { return; }
  if (tx->levels_dialog) { return; }                 // schon offen
  if (txmode == modeCWU || txmode == modeCWL || txmode == modeDIGU || txmode == modeDIGL) { return; } // nicht bei CW
  tx_create_levels_window(tx);                   // erstellt Dialog+Area
  tx_panadapter_update(tx);                      // sofort erster Frame
}

static inline void tx_levels_hide(TRANSMITTER *tx) {
  if (!tx) { return; }
  if (tx->levels_surface) { cairo_surface_destroy(tx->levels_surface); tx->levels_surface = NULL; }
  if (tx->levels_dialog)  {
    if (GTK_IS_WINDOW(tx->levels_dialog)) {
      gtk_window_get_position(GTK_WINDOW(tx->levels_dialog), &tx->levels_x_pos, &tx->levels_y_pos);
    }
    gtk_widget_destroy(tx->levels_dialog);
    tx->levels_dialog  = NULL;
  }
  tx->levels_area = NULL;
}

void tx_off(const TRANSMITTER *tx) {
  // switch TX OFF, wait until slew-down completed
  SetChannelState(tx->id, 0, 1);
  tx_levels_hide((TRANSMITTER *) tx);
}

void tx_on(const TRANSMITTER *tx) {
  // switch TX ON
  SetChannelState(tx->id, 1, 0);
  tx_levels_show((TRANSMITTER *) tx);
}

void tx_ps_getinfo(const TRANSMITTER *tx, int *info) {
  GetPSInfo(tx->id, info);
}

double tx_ps_getmx(const TRANSMITTER *tx) {
  double mx;
  GetPSMaxTX(tx->id, &mx);
  return mx;
}

double tx_ps_getpk(const TRANSMITTER *tx) {
  double pk;
  GetPSHWPeak(tx->id, &pk);
  return pk;
}

void tx_ps_getdisp(const TRANSMITTER *tx, double *x, double *ym, double *yc, double *ys,
                   double *xm_cor, double *ym_cor, double *xa_cor, double *ya_cor,
                   int *nsamps, int *cpts, double *phs_ref_deg) {
  GetPSDisp(tx->id, x, ym, yc, ys, xm_cor, ym_cor, xa_cor, ya_cor,
            nsamps, cpts, phs_ref_deg);
}

void tx_ps_mox(const TRANSMITTER *tx, int state) {
  t_print("PS CTRL: SetPSMox tx=%d state=%d\n", tx->id, state);
  SetPSMox(tx->id, state);
}

void tx_ps_onoff(TRANSMITTER *tx, int state) {
  //
  // Switch PureSignal on (state !=0) or off (state==0)
  //
  // The following rules must be taken into account:
  //
  // a.) The PS RESET call only becomes effective
  //     if feedback samples continue to flow, otherwise
  //     there will be no state change in pscc
  //     (experimental observation)
  //
  // b.) This means when switching OFF PureSignal, we
  //     have to feed several bunches feedback samples
  //     otherwise the correction part will not be
  //     switched off.
  //
  // c.) Switching off PS while TXing: just wait 100 msec
  //     before proceeding.
  //
  // d.) Switching off PS while RXing: feed some dumm
  //     feedback samples into pscc to induce the state
  //     change.
  //
  // e.) in the old protocol, do not change the value of
  //     tx->puresignal unless the protocol is stopped.
  //     (to have a safe re-configuration of the number of
  //     RX streams)
  //
  if (!state) {
    // see above. Ensure some feedback samples still flow into
    // pscc after resetting.
    tx_ps_reset(tx);
    if (radio_is_transmitting()) {
      usleep(100000);
    } else {
      RECEIVER *rx_feedback = receiver[PS_RX_FEEDBACK];
      if (rx_feedback) {
        // memset(rx_feedback->iq_input_buffer, 0, rx_feedback->buffer_size * sizeof(double));
        memset(rx_feedback->iq_input_buffer, 0,
               (size_t) 2 * rx_feedback->buffer_size * sizeof *rx_feedback->iq_input_buffer);
        //
        // In principle we could call pscc and GetPSINfo and repeat this until
        // info[15] becomes zero (LRESET)
        //
        for (int i = 0; i < 7; i++) {
          pscc(tx->id, rx_feedback->buffer_size, rx_feedback->iq_input_buffer, rx_feedback->iq_input_buffer);
        }
      }
    }
  }
  switch (protocol) {
  case ORIGINAL_PROTOCOL:
    // stop protocol, change PS state, restart protocol
    old_protocol_stop();
    usleep(100000);
    tx->puresignal = SET(state);
    old_protocol_run();
    break;
  case NEW_PROTOCOL:
    // change PS state and tell radio about it
    tx->puresignal = SET(state);
    schedule_high_priority();
    schedule_receive_specific();
  }
  if (state) {
    // if switching on: wait a while to get the feedback
    // streams flowing, then start PS engine
    usleep(100000);
    tx_ps_resume(tx);
    tx_ps_setparams(tx);
  }
  g_idle_add(ext_vfo_update, NULL);
}

void tx_ps_reset(const TRANSMITTER *tx) {
  t_print("PS CTRL: SetPSControl tx=%d reset=1 mancal=0 automode=0 turnon=0\n", tx->id);
  SetPSControl(tx->id, 1, 0, 0, 0);
}

void tx_ps_resume(const TRANSMITTER *tx) {
  if (tx->ps_oneshot) {
    t_print("PS CTRL: SetPSControl tx=%d reset=0 mancal=1 automode=0 turnon=0\n", tx->id);
    SetPSControl(tx->id, 0, 1, 0, 0);
  } else {
    t_print("PS CTRL: SetPSControl tx=%d reset=0 mancal=0 automode=1 turnon=0\n", tx->id);
    SetPSControl(tx->id, 0, 0, 1, 0);
  }
}

void tx_ps_set_sample_rate(const TRANSMITTER *tx, int rate) {
  t_print("PS CTRL: SetPSFeedbackRate tx=%d rate=%d\n", tx->id, rate);
  SetPSFeedbackRate(tx->id, rate);
}

void tx_ps_setparams(const TRANSMITTER *tx) {
  SetPSHWPeak(tx->id, tx->ps_setpk);
  t_print("%s: TX id=%d PS tx->ps_setpk=%g\n", __func__, tx->id, tx->ps_setpk);
  SetPSMoxDelay(tx->id, tx->ps_moxdelay);
  static const double ps_deadlock_min_frac[] = {0.06, 0.04, 0.02};
  int tolerance_mode = tx->ps_tolerance_mode;
  if (tolerance_mode < 0 || tolerance_mode > 2) {
    tolerance_mode = 2;
  }
  SetPSDeadlockMinFrac(tx->id, ps_deadlock_min_frac[tolerance_mode]);
  // Note that the TXDelay is internally stored in NanoSeconds
  SetPSTXDelay(tx->id, 1E-9 * tx->ps_ampdelay);
  SetPSLoopDelay(tx->id, tx->ps_loopdelay);
}

void tx_ps_setpk(const TRANSMITTER *tx, double peak) {
  SetPSHWPeak(tx->id, peak);
}

void tx_set_am_carrier_level(const TRANSMITTER *tx) {
  SetTXAAMCarrierLevel(tx->id, tx->am_carrier_level);
}

void tx_set_average(const TRANSMITTER *tx) {
  //
  // avgmode refers to the _display_enum, while
  // wdspmode reflects the internal encoding in WDSP
  //
  int wdspmode;
  double t = 0.001 * tx->display_average_time;
  double display_avb = exp(-1.0 / ((double) tx->fps * t));
  int display_average = max(2, (int) fmin(60, (double) tx->fps * t));
  SetDisplayAvBackmult(tx->id, 0, display_avb);
  SetDisplayNumAverage(tx->id, 0, display_average);
  int mode = vfo_get_tx_mode();
  /*
   * CW is a keyed single-carrier signal. Display averaging makes the TX
   * panadapter rise and decay visibly later than the actual RF envelope.
   * Disable averaging only for CW; all other modes keep the operator's
   * configured averaging mode and time unchanged.
   */
  if (mode == modeCWL || mode == modeCWU) {
    wdspmode = DESKHPSDR_WDSP_AVERAGE_MODE_NONE;
  } else {
    switch (tx->display_average_mode) {
    case AVG_NONE:
      wdspmode = DESKHPSDR_WDSP_AVERAGE_MODE_NONE;
      break;
    case AVG_RECURSIVE:
      wdspmode = DESKHPSDR_WDSP_AVERAGE_MODE_RECURSIVE;
      break;
    case AVG_LOGRECURSIVE:
    default:
      wdspmode = DESKHPSDR_WDSP_AVERAGE_MODE_LOG_RECURSIVE;
      break;
    case AVG_TIMEWINDOW:
      wdspmode = DESKHPSDR_WDSP_AVERAGE_MODE_TIME_WINDOW;
      break;
    }
  }
  //
  // I observed artifacts when changing the mode from "Log Recursive"
  // to "Time Window", so I generally switch to NONE first, and then
  // to the target averaging mode
  //
  SetDisplayAverageMode(tx->id, 0, DESKHPSDR_WDSP_AVERAGE_MODE_NONE);
  usleep(50000);
  SetDisplayAverageMode(tx->id, 0, wdspmode);
}

void tx_set_bandpass(const TRANSMITTER *tx) {
  SetTXABandpassFreqs(tx->id, (double) tx->filter_low, (double) tx->filter_high);
}

void tx_set_compressor(TRANSMITTER *tx) {
  //
  // - Although I see not much juice therein, the
  //   usage of CFC alongside with the speech processor
  //   is allowed.
  //
  // - with COMP or CFC (or both) automatically (dis)engage
  //   the auto-leveler and the phase rotator
  //
  // - if using COMP: engage CESSB overshoot control
  //
  // Run phase rotator and auto-leveler with both COMP and CRC
  //
  // SetTXAPHROTRun(tx->id, tx->compressor || tx->cfc);
  // SetTXALevelerSt(tx->id, tx->compressor || tx->cfc);
  // SetTXALevelerAttack(tx->id, 1);
  // SetTXALevelerDecay(tx->id, 500);
  // SetTXALevelerTop(tx->id, 6.0);
  SetTXALevelerAttack(tx->id, tx->lev_attack);
  SetTXALevelerDecay(tx->id, tx->lev_decay);
  SetTXALevelerTop(tx->id, tx->lev_gain);
  SetTXALevelerSt(tx->id, tx->lev_enable);  // Leveler on/off
  t_print("%s: Leveler state %d , gain %.1fdb, attack %dms, decay %dms\n",
          __func__, tx->lev_enable, tx->lev_gain, tx->lev_attack, tx->lev_decay);
  SetTXAPHROTCorner(tx->id, tx->phrot_freq);   // Phase Rotator corner frequency in Hz
  SetTXAPHROTNstages(tx->id, tx->phrot_stage);  // Phase Rotator stages
  SetTXAPHROTRun(tx->id, tx->phrot_enable);    // Phase Rotator on/off
  t_print("%s: PH-ROT state %d, stages %d, freq %.1fHz\n",
          __func__, tx->phrot_enable, tx->phrot_stage, tx->phrot_freq);
  SetTXACFCOMPprofile(tx->id, 12, tx->cfc_freq + 1, tx->cfc_lvl + 1, tx->cfc_post + 1);
  SetTXACFCOMPCompCurve(tx->id, tx->cfc_comp_curve_degree, tx->cfc_comp_curve_r, tx->cfc_comp_curve_umethod);
  SetTXACFCOMPCompWeights(tx->id, 12, tx->cfc_comp_weight);
  SetTXACFCOMPPeqCurve(tx->id, tx->cfc_post_curve_degree, tx->cfc_post_curve_r, tx->cfc_post_curve_umethod);
  SetTXACFCOMPPeqWeights(tx->id, 12, tx->cfc_post_weight);
  SetTXACFCOMPPrecomp(tx->id, tx->cfc_lvl[0]);
  SetTXACFCOMPRun(tx->id, tx->cfc);  // Pre CFC on/off
  SetTXACFCOMPPrePeq(tx->id, tx->cfc_post[0]);
  // SetTXACFCOMPRun(tx->id, tx->cfc);
  SetTXACFCOMPPeqRun(tx->id, tx->cfc_eq);  // Post CFC on/off
  t_print("%s: pre CFC state %d with Level %.1fdb, post CFC state: %d with Level %.1fdb\n",
          __func__, tx->cfc, tx->cfc_lvl[0], tx->cfc_eq, tx->cfc_post[0]);
  // CESSB overshoot control used only with COMP
  // SetTXAosctrlRun(tx->id, tx->compressor);
  SetTXACompressorGain(tx->id, tx->compressor_level);
  SetTXACompressorRun(tx->id, tx->compressor);  // PROC on/off
  if (tx->compressor && tx->cessb_enable && tx->compressor_level > 0 && !tx->low_latency) {
    SetTXAosctrlRun(tx->id, tx->compressor);  // CESSB on
    t_print("%s: CESSB enabled\n", __func__);
  } else {
    SetTXAosctrlRun(tx->id, 0);  // CESSB off
    t_print("%s: CESSB disabled\n", __func__);
  }
  t_print("%s: Baseband-Compr state %d, level %.1f\n",
          __func__, tx->compressor, tx->compressor_level);
  if (can_transmit && display_sliders) {
    update_slider_lev_scale(TRUE);
    update_slider_lev_button(TRUE);
    update_slider_bbcompr_scale(TRUE);
    update_slider_bbcompr_button(TRUE);
  }
}

void tx_set_eq_ctfmode(const TRANSMITTER *tx) {
  SetTXAEQCtfmode(tx->id, tx->eq_ctfmode);
  t_print("%s: TX-EQ Ctfmode: %d\n", __func__, tx->eq_ctfmode);
}

void tx_set_ctcss(const TRANSMITTER *tx) {
  //
  // Apply CTCSS settings stored in tx
  //
  SetTXACTCSSFreq(tx->id, ctcss_frequencies[tx->ctcss]);
  SetTXACTCSSRun(tx->id, tx->ctcss_enabled);
}

void tx_set_detector(const TRANSMITTER *tx) {
  //
  // Apply display detector mode stored in tx
  //
  int wdspmode;
  switch (tx->display_detector_mode) {
  case DET_PEAK:
  default:
    wdspmode = DESKHPSDR_WDSP_DETECTOR_MODE_PEAK;
    break;
  case DET_AVERAGE:
    wdspmode = DESKHPSDR_WDSP_DETECTOR_MODE_AVERAGE;
    break;
  case DET_ROSENFELL:
    wdspmode = DESKHPSDR_WDSP_DETECTOR_MODE_ROSENFELL;
    break;
  case DET_SAMPLEHOLD:
    wdspmode = DESKHPSDR_WDSP_DETECTOR_MODE_SAMPLE;
    break;
  }
  SetDisplayDetectorMode(tx->id, 0, wdspmode);
}

void tx_set_deviation(const TRANSMITTER *tx) {
  SetTXAFMDeviation(tx->id, (double) tx->deviation);
}

void tx_set_dexp(const TRANSMITTER *tx) {
  //
  // Set all the parameters of the Downward Expander
  // Note the DEXP number must be between 0 and 3, so
  // we cannot use tx->id!
  // Note the ExpansionRatio and the Trigger level are in dB
  //
  // DEXP and its side-channel detector are speech processing.  They must
  // never be active in DIGL/DIGU, where the TX audio can occupy the complete
  // configured digital passband.  Keep the stored per-mode settings intact;
  // they become effective again when returning to a speech mode.
  //
  const int mode = vfo_get_tx_mode();
  const int digi = mode == modeDIGL || mode == modeDIGU;
  SetDEXPDetectorTau(0, tx->dexp_tau);
  SetDEXPAttackTime(0, tx->dexp_attack);
  SetDEXPReleaseTime(0, tx->dexp_release);
  SetDEXPHoldTime(0, tx->dexp_hold);
  SetDEXPExpansionRatio(0, pow(10.0, 0.05 * tx->dexp_exp));
  SetDEXPHysteresisRatio(0, tx->dexp_hyst);
  SetDEXPAttackThreshold(0, pow(10.0, 0.05 * tx->dexp_trigger));
  SetDEXPLowCut(0, (double) tx->dexp_filter_low);
  SetDEXPHighCut(0, (double) tx->dexp_filter_high);
  SetDEXPRunSideChannelFilter(0, digi ? 0 : tx->dexp_filter);
  SetDEXPRun(0, digi ? 0 : tx->dexp);
}

void tx_xmit_captured_data_start(const TRANSMITTER *tx) {
  t_print("%s is_vk=%d is_cap=%d\n", __func__, is_vk, is_cap);
  //
  // Turn OFF compression etc. without affecting the mode_settings
  // and without changing the TX data
  //
  if (is_cap) {
    SetTXAEQRun(tx->id, 0);
    SetTXAPanelGain1(tx->id, 1.0);
    SetTXALevelerSt(tx->id, 0);
    SetTXACFCOMPPeqRun(tx->id, 0);
    SetTXACFCOMPRun(tx->id, 0);
    SetTXAosctrlRun(tx->id, 0);
    SetTXACompressorRun(tx->id, 0);
    SetDEXPRun(0, 0);
  } else if (is_vk) {
    if (use_tx_audiochain) {
      SetTXAPanelGain1(tx->id, 1.0);
      SetDEXPRun(0, 0);
    } else {
      SetTXAEQRun(tx->id, 0);
      SetTXAPanelGain1(tx->id, 1.0);
      SetTXALevelerSt(tx->id, 0);
      SetTXACFCOMPPeqRun(tx->id, 0);
      SetTXACFCOMPRun(tx->id, 0);
      SetTXAosctrlRun(tx->id, 0);
      SetTXACompressorRun(tx->id, 0);
      SetDEXPRun(0, 0);
    }
  }
}

void tx_xmit_captured_data_end(const TRANSMITTER *tx) {
  t_print("%s is_vk=%d is_cap=%d use_tx_audiochain=%d\n", __func__, is_vk, is_cap, use_tx_audiochain);
  //
  // Restore compression, mic gain etc. (without affecting the mode_settings)
  // from the TX data
  //
  if (is_cap) {
    SetTXAEQRun(tx->id, tx->eq_enable);
    tx_set_mic_gain(tx);
    SetTXALevelerSt(tx->id, tx->lev_enable);
    SetTXACFCOMPPrePeq(tx->id, tx->cfc_post[0]);
    SetTXACFCOMPRun(tx->id, tx->cfc);
    SetTXACFCOMPPeqRun(tx->id, tx->cfc_eq);
    SetTXAosctrlRun(tx->id, tx->compressor && tx->cessb_enable &&
                    tx->compressor_level > 0.0 && !tx->low_latency);
    SetTXACompressorRun(tx->id, tx->compressor);
  } else if (is_vk) {
    if (use_tx_audiochain) {
      tx_set_mic_gain(tx);
    } else {
      SetTXAEQRun(tx->id, tx->eq_enable);
      tx_set_mic_gain(tx);
      SetTXALevelerSt(tx->id, tx->lev_enable);
      SetTXACFCOMPPrePeq(tx->id, tx->cfc_post[0]);
      SetTXACFCOMPRun(tx->id, tx->cfc);
      SetTXACFCOMPPeqRun(tx->id, tx->cfc_eq);
      SetTXAosctrlRun(tx->id, tx->compressor && tx->cessb_enable &&
                      tx->compressor_level > 0.0 && !tx->low_latency);
      SetTXACompressorRun(tx->id, tx->compressor);
    }
  }
  // DEXP was disabled for capture and for both voice-keyer paths.
  // Restore it through the normal mode-aware configuration (DIGL/DIGU).
  if (is_cap || is_vk) {
    tx_set_dexp(tx);
  }
}

void tx_set_equalizer(TRANSMITTER *tx) {
  SetTXAEQProfile(tx->id, 12, tx->eq_freq, tx->eq_gain);
  SetTXAEQCurve(tx->id, tx->eq_curve_degree, tx->eq_curve_r, tx->eq_curve_umethod);
  SetTXAEQWeights(tx->id, 12, tx->eq_weight);
  SetTXAEQRun(tx->id, tx->eq_enable);
  t_print("%s: TX-EQ state: %d, Gain: %.1fdb\n", __func__, tx->eq_enable, tx->eq_gain[0]);
}

void tx_set_fft_size(const TRANSMITTER *tx) {
  TXASetNC(tx->id, tx->fft_size);
  t_print("%s: Set TX fft_size = %d\n", __func__, tx->fft_size);
}

void tx_set_latency(TRANSMITTER *tx) {
  if (tx->low_latency && tx->cessb_enable) {
    tx->cessb_enable = 0;
  }
  TXASetMP(tx->id, tx->low_latency);
  t_print("%s: Set TX low_latency = %d\n", __func__, tx->low_latency);
}

void tx_set_mic_gain(const TRANSMITTER *tx) {
  double _gain;
  int _mode;
  _gain = tx->mic_gain;
  _mode = vfo_get_tx_mode();
  if (_mode == modeDIGL || _mode == modeDIGU) {
    SetTXAPanelGain1(tx->id, 1.0);
    t_print("%s: DIGIMODE -> set input gain fix to 0db\n", __func__);
  } else {
    SetTXAPanelGain1(tx->id, pow(10.0, _gain * 0.05));
    t_print("%s: set WDSP Mic Gain to %.1fdb\n", __func__, _gain);
  }
  t_print("TX id=%d MicGain(dB)=%g, MicPreA(dB)=%g/%s, calc TXAPanel: %g Mode: %d\n",
          tx->id, _gain, tx->addgain_gain, tx->addgain_enable ? "on" : "off",
          pow(10.0, _gain * 0.05), vfo_get_tx_mode());
  if (can_transmit && display_sliders) {
    update_slider_preamp_button(TRUE);
  }
}

void tx_set_mode(TRANSMITTER* tx, int mode) {
  if (tx != NULL) {
    double _gain;
    if (mode == modeDIGU || mode == modeDIGL) {
      if (tx->drive > drive_digi_max + 0.5) {
        set_drive(drive_digi_max);
      }
      SetTXAPanelGain1(tx->id, 1.0);
      t_print("%s: DIGIMODE -> set input gain fix to 0db\n", __func__);
    } else {
      _gain = tx->mic_gain;
      SetTXAPanelGain1(tx->id, pow(10.0, _gain * 0.05));
      t_print("%s: Restore WDSP Mic Gain: %.1fdb\n", __func__, _gain);
    }
    SetTXAMode(tx->id, mode);
    tx_set_filter(tx);
    /*
     * tx_set_mode() is also called while tx_create_transmitter() is still
     * initializing, before XCreateAnalyzer(). Reconfigure only after the
     * analyzer exists; later mode changes then switch CW/non-CW FFT sizing
     * safely.
     */
    if (tx->analyzer_created) {
      tx_set_analyzer(tx);
      tx_set_average(tx);
    }
  }
}

void tx_set_pre_emphasize(const TRANSMITTER *tx) {
  SetTXAFMEmphPosition(tx->id, tx->pre_emphasize);
}

void tx_set_singletone(const TRANSMITTER *tx, int state, double freq) {
  //
  // Produce the TX signal for TUNEing
  //
  if (state) {
    SetTXAPostGenToneFreq(tx->id, freq);
    SetTXAPostGenToneMag(tx->id, protocol == NEW_PROTOCOL ? 0.90000 : 0.99999);
    SetTXAPostGenMode(tx->id, 0);
    SetTXAPostGenRun(tx->id, 1);
  } else {
    //
    // These radios show "tails" of the TX signal after a TX/RX transition,
    // so wait after the SingleTone signal has been removed, before
    // removing MOX.
    // The wait time required is rather long, since we must fill the TX IQ
    // FIFO completely with zeroes. 100 msec was measured on a HermesLite-2
    // to be OK.
    //
    //
    SetTXAPostGenRun(tx->id, 0);
    if (device == DEVICE_HERMES_LITE2 || device == DEVICE_HERMES_LITE ||
        device == DEVICE_HERMES || device == DEVICE_STEMLAB || device == DEVICE_STEMLAB_Z20) {
      usleep(100000);
    }
  }
}

static guint ps_calibration_timer_id = 0;

static void start_ps_calibration_timer(void) {
  if (ps_calibration_timer_id == 0) {
    ps_calibration_timer_id = g_timeout_add((guint) 100, ps_calibration_timer, &ps_calibration_timer_id);
  }
}

void tx_set_twotone(TRANSMITTER *tx, int state) {
  //
  // While a PS calibration source is active, call a function periodically
  // (every 100 msec) that calibrates the TX attenuation value if PureSignal
  // is running with Auto Attenuate. The timer removes itself when neither
  // Two Tone nor Noise is active.
  //
  int was_active = tx->twotone || tx->noise;
  if (state == tx->twotone) { return; }
  if (state && tx->noise) {
    SetTXAPreGenRun(tx->id, 0);
    tx->noise = 0;
  }
  tx->twotone = state;
  if (state) {
    // set frequencies and levels
    switch (vfo_get_tx_mode()) {
    case modeCWL:
    case modeLSB:
    case modeDIGL:
      SetTXAPostGenTTFreq(tx->id, -700.0, -1900.0);
      break;
    default:
      SetTXAPostGenTTFreq(tx->id, 700.0, 1900.0);
      break;
    }
    SetTXAPostGenTTMag(tx->id, 0.49999, 0.49999);
    SetTXAPostGenMode(tx->id, 1);
    SetTXAPostGenRun(tx->id, 1);
    start_ps_calibration_timer();
  } else {
    SetTXAPostGenRun(tx->id, 0);
    //
    // These radios show "tails" of the TX signal after a TX/RX transition,
    // so wait after the TwoTone signal has been removed, before
    // removing MOX.
    //
    if (!tx->noise &&
        (device == DEVICE_HERMES_LITE2 || device == DEVICE_HERMES_LITE ||
         device == DEVICE_HERMES || device == DEVICE_STEMLAB || device == DEVICE_STEMLAB_Z20)) {
      usleep(100000);
    }
  }
  if (was_active != (tx->twotone || tx->noise)) {
    g_idle_add(ext_mox_update, GINT_TO_POINTER(state));
  }
}

void tx_set_noise_level(TRANSMITTER *tx, int level_db) {
  if (level_db < -12) { level_db = -12; }
  if (level_db > 3) { level_db = 3; }
  tx->noise_level_db = level_db;
  if (tx->noise) {
    SetTXAPreGenNoiseMag(tx->id, pow(10.0, 0.05 * (double) level_db));
  }
}

void tx_set_noise(TRANSMITTER *tx, int state) {
  //
  // Generate Gaussian noise before the TX processing chain. The normal TX
  // band-pass therefore limits the noise to the selected transmit passband.
  //
  int was_active = tx->twotone || tx->noise;
  if (state == tx->noise) { return; }
  if (state && tx->twotone) {
    SetTXAPostGenRun(tx->id, 0);
    tx->twotone = 0;
  }
  tx->noise = state;
  if (state) {
    SetTXAPreGenNoiseMag(tx->id, pow(10.0, 0.05 * (double) tx->noise_level_db));
    SetTXAPreGenMode(tx->id, 2);
    SetTXAPreGenRun(tx->id, 1);
    start_ps_calibration_timer();
  } else {
    SetTXAPreGenRun(tx->id, 0);
    if (!tx->twotone &&
        (device == DEVICE_HERMES_LITE2 || device == DEVICE_HERMES_LITE ||
         device == DEVICE_HERMES || device == DEVICE_STEMLAB || device == DEVICE_STEMLAB_Z20)) {
      usleep(100000);
    }
  }
  if (was_active != (tx->twotone || tx->noise)) {
    g_idle_add(ext_mox_update, GINT_TO_POINTER(state));
  }
}
