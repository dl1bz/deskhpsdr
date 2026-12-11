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

#ifndef _TRANSMITTER_H
#define _TRANSMITTER_H

#include <gtk/gtk.h>

#define CTCSS_FREQUENCIES 38
extern double ctcss_frequencies[CTCSS_FREQUENCIES];

typedef struct _transmitter {
  int id;
  int dac;
  int fps;
  int displaying;
  int dsp_rate;
  int iq_output_rate;
  int buffer_size;
  int dsp_size;
  int fft_size;
  int low_latency;
  int pixels;
  int samples;
  int output_samples;
  int ratio;
  double *mic_input_buffer;
  double *iq_output_buffer;

  // Processed TX monitor (WDSP TX output -> local 48 kHz audio)
  void *monitor_resampler_i;
  void *monitor_resampler_q;
  float *monitor_input_i;
  float *monitor_input_q;
  float *monitor_output_i;
  float *monitor_output_q;

  // Native RTTY local monitor, owned by the TX sample producer.
  int rtty_sidetone_started;
  float rtty_sidetone_prev_input;
  float rtty_sidetone_prev_output;

  float *pixel_samples;
  int display_panadapter;
  int display_waterfall;
  guint update_timer_id;
  GMutex display_mutex;
  GMutex analyzer_mutex;
  int display_detector_mode;
  int display_average_mode;
  double display_average_time;

  int filter_low;
  int filter_high;
  int use_rx_filter;

  int alex_antenna;

  int width;
  int height;

  GtkWidget *dialog;
  GtkWidget *panel;
  GtkWidget *panadapter;

  int panadapter_low;
  int panadapter_high;
  int panadapter_step;
  int panadapter_peaks_on;
  int panadapter_num_peaks;
  int panadapter_ignore_range_divider;
  int panadapter_ignore_noise_percentile;
  int panadapter_hide_noise_filled;
  int panadapter_peaks_in_passband_filled;

  cairo_surface_t *panadapter_surface;

  int local_microphone;
  gchar microphone_name[512];

  int out_of_band;
  guint out_of_band_timer_id;

  int twotone;
  int noise;
  int noise_level_db;
  int puresignal;
  int feedback;
  int auto_on;

  int tci_tx_audio_gain_db;

  double ps_setpk;
  // PureSignal parameters
  double ps_ampdelay;
  double ps_moxdelay;
  double ps_loopdelay;
  int    ps_oneshot;
  int    ps_tolerance_mode;

  int ctcss_enabled;
  int ctcss;

  int deviation;
  int pre_emphasize;

  double am_carrier_level;

  int attenuation;      // Attenuation in the RX ADC0 chain (!) if TX is active

  int drive;            // value of the drive slider
  int tune_use_drive;
  int tune_drive;
  int tune_drive_step;
  int tune_drive_reset_on_band_change;
  int is_tuned;
  int drive_level;      // amplitude (0-255) corresponding to "drive"
  int drive_per_band;   // save drive per band
  int do_scale;         // apply TX iq scaling
  double drive_scale;   // additional TX iq scaling required
  double drive_iscal;   // inverse of drive_scale
  double mic_gain;

  int compressor;
  double compressor_level;

  int cfc;                  // use Continuous Frequency Compressor (CFC)
  int cfc_eq;               // use post-equalizer of the CFC
  //
  // cfc_freq[0] is NOT USED
  // cfc_lvl [0] contains the added frequency-independent compression
  // cfc_post[0] contains the added frequency-independent gain
  //
  double cfc_freq[13];      // CFC corner frequencies
  double cfc_lvl[13];       // compression level for corner frequencies
  double cfc_post[13];      // EQ gain for corner frequencies
  int cfc_comp_curve_degree;
  int cfc_comp_curve_r;
  int cfc_comp_curve_umethod;
  double cfc_comp_weight[12];
  int cfc_post_curve_degree;
  int cfc_post_curve_r;
  int cfc_post_curve_umethod;
  double cfc_post_weight[12];

  int dexp;                 // use downward expander (DEXP)
  int    dexp_trigger;      // threshold for the "noise gate" in dB (!)
  double dexp_tau;          // time constant for low-pass filtering
  double dexp_attack;       // DEXP attack time
  double dexp_release;      // DEXP decay  time
  double dexp_hold;         // DEXP hold time
  int    dexp_exp;          // DEXP expansion ratio in dB (!)
  double dexp_hyst;         // DEXP hysteresis ratio
  int    dexp_filter;       // Do side channel filtering
  int    dexp_filter_low;   // low-cut of side channel filter
  int    dexp_filter_high;  // high-cut of side channel filter

  double lev_gain;          // Leveler Gain
  int    lev_attack;        // Leveler Attack
  int    lev_decay;         // Leveler Decay
  int    lev_enable;        // Leveler on/off
  int    phrot_enable;      // Phase Rotator on/off
  int    phrot_stage;       // Phase Rotator stages
  double phrot_freq;        // Phase Rotator corner frequency
  int    cessb_enable;      // enable CESSB
  int    addgain_enable;    // enable extra gain for physical microphone sources
  double addgain_gain;      // extra gain for radio/local microphone input

  double fwd;
  double rev;
  double alc;
  int    alcmode;
  double swr;
  int    swr_protection;
  double swr_alarm;

  int x;
  int y;

  int dialog_x;
  int dialog_y;

  int display_filled;
  int analyzer_created;  // XCreateAnalyzer() completed successfully

  double *cw_sig_rf;      // contains the CW RF envelope

  int cw_ramp_audio_len;  // ramp width in samples
  int cw_ramp_audio_ptr;
  int cw_ramp_rf_len;     // ramp width in samples
  int cw_ramp_rf_ptr;
  double *cw_ramp_audio;  // ramp for the side tone
  double *cw_ramp_rf;     // ramp for the RF signal
  GMutex cw_ramp_mutex;   // needed when changing the ramp width during TX

  //
  // Equalizer data
  //
  int    eq_enable;
  double eq_freq[13];  // frequency in Hz
  double eq_gain[13];  // gain in dB
  int eq_ctfmode;
  int eq_curve_degree;
  int eq_curve_r;
  int eq_curve_umethod;
  double eq_weight[12];

  // --- Zusatzfenster: TX Levelanzeigen ---
  GtkWidget *levels_dialog;
  GtkWidget *levels_area;
  cairo_surface_t *levels_surface;
  int levels_width, levels_height;
  int show_levels, show_af_peak, use_levels_popup, inner_levels_popup;
  int levels_x_pos, levels_y_pos;

} TRANSMITTER;

extern TRANSMITTER *tx_create_transmitter(int id, int pixels, int width, int height);

void tx_create_dialog(TRANSMITTER *tx);
void tx_create_levels_window(TRANSMITTER *tx);
void tx_reconfigure(TRANSMITTER *tx, int pixels, int width, int height);

//
// CW pulse shaper variables
//
extern int cw_key_up;
extern int cw_key_down;
extern int cw_not_ready;

extern void   cw_hold_key(int state);

extern void   tx_add_mic_sample(TRANSMITTER *tx, float mic_sample);
extern void   tx_add_ps_iq_samples(const TRANSMITTER *tx, double i_sample_0, double q_sample_0, double i_sample_1,
                                   double q_sample_1);

extern void   tx_close(const TRANSMITTER *tx);
extern void   tx_create_analyzer(TRANSMITTER *tx);
extern double tx_get_alc(const TRANSMITTER *tx);
extern int    tx_get_pixels(TRANSMITTER *tx);
extern void   tx_off(const TRANSMITTER *tx);
extern void   tx_on(const TRANSMITTER *tx);


extern void   tx_xmit_captured_data_start(const TRANSMITTER *tx);
extern void   tx_xmit_captured_data_end(const TRANSMITTER *tx);

extern void   tx_ps_getinfo(const TRANSMITTER *tx, int *info);
extern double tx_ps_getmx(const TRANSMITTER *tx);
extern double tx_ps_getpk(const TRANSMITTER *tx);
extern void   tx_ps_getdisp(const TRANSMITTER *tx, double *x, double *ym, double *yc, double *ys,
                            double *xm_cor, double *ym_cor, double *xa_cor, double *ya_cor,
                            int *nsamps, int *cpts, double *phs_ref_deg);
extern void   tx_ps_mox(const TRANSMITTER *tx, int state);
extern void   tx_ps_onoff(TRANSMITTER *tx, int state);
extern void   tx_ps_reset(const TRANSMITTER *tx);
extern void   tx_ps_resume(const TRANSMITTER *tx);
extern void   tx_ps_set_sample_rate(const TRANSMITTER *tx, int rate);
extern void   tx_ps_setparams(const TRANSMITTER *tx);
extern void   tx_ps_setpk(const TRANSMITTER *tx, double pk);

extern void   tx_save_state(const TRANSMITTER *tx);

extern void   tx_set_am_carrier_level(const TRANSMITTER *tx);
extern void   tx_set_analyzer(TRANSMITTER *tx);
extern double tx_display_span_hz(const TRANSMITTER *tx);
extern void   tx_set_average(const TRANSMITTER *tx);
extern void   tx_set_bandpass(const TRANSMITTER *tx);
extern void   tx_set_compressor(TRANSMITTER *tx);
extern void   tx_set_ctcss(const TRANSMITTER *tx);
extern void   tx_set_detector(const TRANSMITTER *tx);
extern void   tx_set_deviation(const TRANSMITTER *tx);
extern void   tx_set_dexp(const TRANSMITTER *tx);
extern void   tx_set_displaying(TRANSMITTER *tx);
extern void   tx_set_equalizer(TRANSMITTER *tx);
extern void   tx_set_latency(TRANSMITTER *tx);
extern void   tx_set_fft_size(const TRANSMITTER *tx);
extern void   tx_set_filter(TRANSMITTER *tx);
extern void   tx_set_framerate(TRANSMITTER *tx);
extern void   tx_set_mic_gain(const TRANSMITTER *tx);
extern void   tx_set_monitor(int state);
extern int    tx_get_monitor(void);
extern int    tx_monitor_audio_active(void);
extern void   tx_set_monitor_gain_db(double gain_db);
extern double tx_get_monitor_gain_db(void);
extern void   tx_set_monitor_post(int state);
extern int    tx_get_monitor_post(void);
extern void   tx_set_rtty_sidetone_level(int percent);
extern int    tx_get_rtty_sidetone_level(void);
extern void   tx_set_mode(TRANSMITTER* tx, int m);
extern void   tx_set_out_of_band(TRANSMITTER *tx);
extern void   tx_set_pre_emphasize(const TRANSMITTER *tx);
extern void   tx_set_ramps(TRANSMITTER *tx);
extern void   tx_set_singletone(const TRANSMITTER *tx, int state, double freq);
extern void   tx_set_twotone(TRANSMITTER *tx, int state);
extern void   tx_set_noise(TRANSMITTER *tx, int state);
extern void   tx_set_noise_level(TRANSMITTER *tx, int level_db);
extern void   tx_set_eq_ctfmode(const TRANSMITTER *tx);

#endif


