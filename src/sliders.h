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

#ifndef _SLIDERS_H
#define _SLIDERS_H

// include these since we are using RECEIVER and TRANSMITTER
#include "receiver.h"
#include "transmitter.h"
#include "actions.h"

extern void att_type_changed(void);
extern void update_c25_att(void);

extern int sliders_active_receiver_changed(void *data);
extern void update_slider_local_mic_input(int src);
extern void update_slider_local_mic_button(void);
extern void update_slider_tune_drive_scale(gboolean show_widget);
extern void update_slider_autogain_btn(void);
extern void update_slider_snb_button(gboolean show_widget);
extern void update_slider_binaural_btn(void);
extern void update_slider_tune_drive_btn(void);
extern void update_slider_mic_gain_btn(void);
extern void update_slider_af_gain_btn(void);
extern void update_slider_split_btn(void);
extern void update_slider_agc_btn(void);
extern void update_slider_ps_btn(void);
extern void update_slider_nr_btn(gboolean show_widget);
extern void update_attenuation_label(void);
extern void update_drive_scale(void);
extern void sliders_set_popup_nonmodal(gboolean enabled);
extern void update_slider_bbcompr_scale(gboolean show_widget);
extern void update_slider_bbcompr_button(gboolean show_widget);
extern void update_slider_lev_button(gboolean show_widget);
extern void update_slider_lev_scale(gboolean show_widget);
extern void update_slider_af_gain_scale(void);
extern void update_slider_agc_gain_scale(void);
extern void update_slider_preamp_button(gboolean show_widget);
extern void sliders_hide_row(int row);
extern void sliders_show_row(int row);

extern void set_agc_gain(int rx, double value);
extern void set_af_gain(int rx, double value);
extern void set_tx_monitor_state(int state);
extern void set_tx_monitor_gain(double value);
extern void set_rf_gain(int rx, double value);
extern void set_mic_gain(double value);
extern void set_linein_gain(double value);
extern void set_drive(double drive);
extern void show_filter_low(int rx, int value);
extern void show_filter_high(int rx, int value);
extern void show_filter_width(int rx, int value);
extern void show_filter_shift(int rx, int value);
extern void set_attenuation_value(double attenuation);
extern GtkWidget *sliders_init(int my_width, int my_height);

extern void set_squelch(RECEIVER *rx);
extern void update_slider_squelch(RECEIVER *rx);

extern void show_diversity_gain(void);
extern void show_diversity_phase(void);

void show_popup_slider(enum ACTION action, int rx, double min, double max, double delta, double value,
                       const char *title);

#endif
