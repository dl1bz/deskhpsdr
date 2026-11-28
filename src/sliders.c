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
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#include "appearance.h"
#include "receiver.h"
#include "sliders.h"
#include "mode.h"
#include "filter.h"
#include "bandstack.h"
#include "band.h"
#include "discovered.h"
#include "new_protocol.h"
#include "old_protocol.h"
#include "vfo.h"
#include "agc.h"
#include "channel.h"
#include "radio.h"
#include "transmitter.h"
#include "property.h"
#include "main.h"
#include "ext.h"
#include "tci.h"
#include "rigctl.h"
#include "actions.h"
#include "message.h"
#include "audio.h"
#include "tx_menu.h"
#include "toolset.h"
#include "noise_menu.h"
#include "new_menu.h"
#include "ps_menu.h"

static int width;
static int height;

static GtkWidget *sliders;

static guint scale_timer;
static enum ACTION scale_status = NO_ACTION;
static GtkWidget *scale_dialog;
static gboolean popup_nonmodal;

void sliders_set_popup_nonmodal(gboolean enabled) {
  popup_nonmodal = enabled;
}

static GtkWidget *af_gain_label;
static GtkWidget *af_gain_btn;
static GtkWidget *af_gain_scale;
static gulong    af_gain_btn_signal_id;
static gboolean  af_gain_monitor_mode = FALSE;
static gboolean  af_gain_monitor_volume_initialized = FALSE;
static gboolean  af_gain_long_press = FALSE;
static GtkWidget *rf_gain_label = NULL;
static GtkWidget *rf_gain_scale = NULL;
static gulong rf_gain_scale_signal_id;
static GtkWidget *attenuation_label = NULL;
static GtkWidget *attenuation_scale = NULL;
static gulong attenuation_scale_signal_id;
static GtkWidget *c25_box = NULL;
static GtkWidget *c25_att_combobox = NULL;
static GtkWidget *c25_att_label = NULL;
static GtkWidget *mic_gain_label;
static GtkWidget *mic_gain_btn;
static GtkWidget *mic_gain_scale;
static gulong    mic_gain_btn_signal_id;
static gulong    mic_gain_scale_signal_id;
static GtkWidget *drive_label;
static GtkWidget *drive_scale;
static gulong    drive_scale_signal_id;
static GtkWidget *squelch_label;
static GtkWidget *squelch_scale;
static gulong     squelch_signal_id;
static gulong     squelch_enable_signal_id;
static GtkWidget *squelch_enable;
static GtkWidget *tune_drive_label;
static GtkWidget *tune_drive_btn;
static GtkWidget *tune_drive_scale;
static gulong tune_drive_scale_signal_id;
static gulong tune_drive_btn_signal_id;
static GtkWidget *local_mic_input;
static gulong local_mic_input_signal_id;
static GtkWidget *local_mic_label;
static GtkWidget *local_mic_button;
static gulong local_mic_toggle_signal_id;
static GtkWidget *autogain_btn;
static gulong autogain_btn_signal_id;
static GtkWidget *bbcompr_scale;
static gulong bbcompr_scale_signal_id;
static GtkWidget *bbcompr_label;
static GtkWidget *bbcompr_btn;
static gulong bbcompr_btn_signal_id;
static GtkWidget *lev_label;
static GtkWidget *lev_scale;
static GtkWidget *lev_btn;
static gulong lev_btn_signal_id;
static gulong lev_scale_signal_id;
static gulong af_gain_scale_signal_id;
static GtkWidget *preamp_label;
static GtkWidget *preamp_btn;
static gulong preamp_btn_signal_id;
static GtkWidget *binaural_btn;
static GtkWidget *binaural_label;
static gulong binaural_btn_signal_id;
static GtkWidget *snb_btn;
static GtkWidget *snb_label;
static gulong snb_btn_signal_id;
static GtkWidget *split_btn;
static GtkWidget *split_label;
static gulong split_btn_signal_id;
static GtkWidget *swap_btn;
static GtkWidget *swap_label;
static GtkWidget *equal_btn;
static GtkWidget *equal_label;
static GtkWidget *agc_label;
static GtkWidget *agc_btn;
static GtkWidget *agc_gain_scale;
static gulong agc_gain_scale_signal_id;
static gulong agc_btn_signal_id;
static GtkWidget *ps_btn;
static GtkWidget *ps_label;
static gulong ps_btn_signal_id;
static GtkWidget *nr_btn;
static GtkWidget *nr_label;
static gulong nr_btn_signal_id;
static GtkWidget *vfo_up_btn;
static GtkWidget *vfo_up_label;
static GtkWidget *vfo_dwn_btn;
static GtkWidget *vfo_dwn_label;
static GtkWidget *vfo_fup_btn;
static GtkWidget *vfo_fup_label;
static GtkWidget *vfo_fdwn_btn;
static GtkWidget *vfo_fdwn_label;
static GtkWidget *vfo_step_up_btn;
static GtkWidget *vfo_step_up_label;
static GtkWidget *vfo_step_dwn_btn;
static GtkWidget *vfo_step_dwn_label;
static GtkWidget *mode_menu_btn;
static GtkWidget *mode_menu_label;
static GtkWidget *band_menu_btn;
static GtkWidget *band_menu_label;
static GtkWidget *rx_filter_menu_btn;
static GtkWidget *rx_filter_menu_label;
static GtkWidget *nr_menu_btn;
static GtkWidget *nr_menu_label;
static GtkWidget *vox_menu_btn;
static GtkWidget *vox_menu_label;

static void sliders_signal_handler_block(gpointer instance, gulong handler_id) {
  if (instance != NULL && handler_id > 0 && G_IS_OBJECT(instance) &&
      g_signal_handler_is_connected(instance, handler_id)) {
    g_signal_handler_block(instance, handler_id);
  }
}

static void sliders_signal_handler_unblock(gpointer instance, gulong handler_id) {
  if (instance != NULL && handler_id > 0 && G_IS_OBJECT(instance) &&
      g_signal_handler_is_connected(instance, handler_id)) {
    g_signal_handler_unblock(instance, handler_id);
  }
}
static GtkStyleContext *nr_context;
static GtkStyleContext *agc_context;


char txpwr_ttip_txt[64];

// --- AGC Labels ---
static const char *agc_labels[] = {
  "AGC-OFF",
  "AGC-L",
  "AGC-S",
  "AGC-M",
  "AGC-F"
};

// --- NR Labels ---
static const char *nr_labels[] = {
  "NR-OFF",
  "NR",
  "NR2",
  "NR3",
  "NR4"
  , "NNR"
};

//
// general tool for displaying a pop-up slider. This can also be used for a value for which there
// is no GTK slider. Make the slider "insensitive" so one cannot operate on it.
// Putting this into a separate function avoids much code repetition.
//

static void scale_destroy_cb(GtkWidget *widget, gpointer data) {
  (void) data;
  if (widget != scale_dialog) { return; }
  if (scale_timer != 0) {
    g_source_remove(scale_timer);
    scale_timer = 0;
  }
  scale_dialog = NULL;
  scale_status = NO_ACTION;
}

int scale_timeout_cb(gpointer data) {
  (void) data;
  scale_timer = 0;
  if (scale_dialog != NULL) { gtk_widget_destroy(scale_dialog); }
  return G_SOURCE_REMOVE;
}

void sliders_hide_row(int row) {
  if (can_transmit) {
    for (int col = 0; col < 24; col++) {
      GtkWidget *widget = gtk_grid_get_child_at(GTK_GRID(sliders), col, row);
      if (widget) {
        gtk_widget_hide(widget);  // Das Widget ausblenden
      }
    }
  }
}

void sliders_show_row(int row) {
  if (can_transmit) {
    for (int col = 0; col < 24; col++) {
      GtkWidget *widget = gtk_grid_get_child_at(GTK_GRID(sliders), col, row);
      if (widget) {
        gtk_widget_show(widget);  // Das Widget ausblenden
      }
    }
  }
}

void show_popup_slider(enum ACTION action, int rx, double min, double max, double delta, double value,
                       const char *title) {
  //
  // general function for displaying a pop-up slider. This can also be used for a value for which there
  // is no GTK slider. Make the slider "insensitive" so one cannot operate on it.
  // Putting this into a separate function avoids much code repetition.
  //
  static GtkWidget *popup_scale = NULL;
  static int scale_rx;
  static double scale_min;
  static double scale_max;
  static double scale_wid;
  if (suppress_popup_sliders) {
    return;
  }
  //
  // a) if there is still a pop-up slider on the screen for a different action, destroy it
  //
  if (scale_status != action || scale_rx != rx) {
    if (scale_status != NO_ACTION) {
      gtk_widget_destroy(scale_dialog);  // destroy callback cancels timer and clears state
    }
  }
  if (scale_status == NO_ACTION) {
    //
    // b) if a pop-up slider for THIS action is not on display, create one
    //    (only in this case input parameters min and max will be used)
    //
    scale_status = action;
    scale_rx = rx;
    scale_min = min;
    scale_max = max;
    scale_wid = max - min;
    scale_dialog = gtk_dialog_new_with_buttons(title, GTK_WINDOW(top_window), GTK_DIALOG_DESTROY_WITH_PARENT, NULL, NULL);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(scale_dialog));
    popup_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, min, max, delta);
    gtk_widget_set_name(popup_scale, "popup_scale");
    gtk_widget_set_size_request(popup_scale, 400, 30);
    gtk_range_set_value(GTK_RANGE(popup_scale), value),
    gtk_widget_show(popup_scale);
    gtk_widget_set_sensitive(popup_scale, FALSE);
    gtk_container_add(GTK_CONTAINER(content), popup_scale);
    g_signal_connect(scale_dialog, "destroy", G_CALLBACK(scale_destroy_cb), NULL);
    scale_timer = g_timeout_add(2000, scale_timeout_cb, NULL);
    if (popup_nonmodal) {
      gtk_widget_show(scale_dialog);
    } else {
      gtk_dialog_run(GTK_DIALOG(scale_dialog));
    }
  } else {
    //
    // c) if a pop-up slider for THIS action is still on display, adjust value and reset timeout
    //
    g_source_remove(scale_timer);
    if (value > scale_min + 1.01 * scale_wid) {
      scale_min = scale_min + 0.5 * scale_wid;
      scale_max = scale_max + 0.5 * scale_wid;
      gtk_range_set_range(GTK_RANGE(popup_scale), scale_min, scale_max);
    }
    if (value < scale_max - 1.01 * scale_wid) {
      scale_min = scale_min - 0.5 * scale_wid;
      scale_max = scale_max - 0.5 * scale_wid;
      gtk_range_set_range(GTK_RANGE(popup_scale), scale_min, scale_max);
    }
    gtk_range_set_value(GTK_RANGE(popup_scale), value),
    scale_timer = g_timeout_add(2000, scale_timeout_cb, NULL);
  }
}

static gboolean active_receiver_noise_allowed(void) {
  if (active_receiver == NULL) {
    return FALSE;
  }
  int mode = vfo[active_receiver->id].mode;
  return (mode != modeDIGL && mode != modeDIGU);
}

int sliders_active_receiver_changed(void *data) {
  if (display_sliders) {
    //
    // Change sliders and check-boxes to reflect the state of the
    // new active receiver
    //
    sliders_signal_handler_block(G_OBJECT(af_gain_scale), af_gain_scale_signal_id);
    const double af_value = af_gain_monitor_mode ? tx_get_monitor_gain_db() : active_receiver->volume;
    if (GTK_IS_SPIN_BUTTON(af_gain_scale)) {
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(af_gain_scale), af_value);
    } else if (GTK_IS_RANGE(af_gain_scale)) {
      gtk_range_set_value(GTK_RANGE(af_gain_scale), af_value);
    }
    sliders_signal_handler_unblock(G_OBJECT(af_gain_scale), af_gain_scale_signal_id);
    gtk_widget_set_tooltip_text(af_gain_scale,
                                af_gain_monitor_mode ? "Set TX Monitor Volume" : "Set AF Volume");
    update_slider_af_gain_btn();
    sliders_signal_handler_block(G_OBJECT(agc_gain_scale), agc_gain_scale_signal_id);
    if (GTK_IS_SPIN_BUTTON(agc_gain_scale)) {
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(agc_gain_scale), (double) active_receiver->agc_gain);
    } else if (GTK_IS_RANGE(agc_gain_scale)) {
      gtk_range_set_value(GTK_RANGE(agc_gain_scale), (double) active_receiver->agc_gain);
    }
    sliders_signal_handler_unblock(G_OBJECT(agc_gain_scale), agc_gain_scale_signal_id);
    update_slider_agc_btn();
    if (!active_receiver_noise_allowed() && (active_receiver->nr != 0 || active_receiver->snb != 0)) {
      active_receiver->nr = 0;
      active_receiver->snb = 0;
      update_noise();
    } else {
      update_slider_nr_btn(active_receiver_noise_allowed());
      update_slider_snb_button(active_receiver_noise_allowed());
      update_noise_menu();
    }
    //
    // need block/unblock so setting the value of the receivers does not
    // enable/disable squelch
    //
    sliders_signal_handler_block(G_OBJECT(squelch_scale), squelch_signal_id);
    if (GTK_IS_SPIN_BUTTON(squelch_scale)) {
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(squelch_scale), active_receiver->squelch);
    } else if (GTK_IS_RANGE(squelch_scale)) {
      gtk_range_set_value(GTK_RANGE(squelch_scale), active_receiver->squelch);
    }
    sliders_signal_handler_unblock(G_OBJECT(squelch_scale), squelch_signal_id);
    sliders_signal_handler_block(G_OBJECT(squelch_enable), squelch_enable_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(squelch_enable), active_receiver->squelch_enable);
    sliders_signal_handler_unblock(G_OBJECT(squelch_enable), squelch_enable_signal_id);
    if (filter_board == CHARLY25) {
      update_c25_att();
    } else {
      if (attenuation_scale != NULL) {
        sliders_signal_handler_block(G_OBJECT(attenuation_scale), attenuation_scale_signal_id);
        if (GTK_IS_SPIN_BUTTON(attenuation_scale)) {
          gtk_spin_button_set_value(GTK_SPIN_BUTTON(attenuation_scale),
                                    (double) adc[active_receiver->adc].attenuation);
        } else if (GTK_IS_RANGE(attenuation_scale)) {
          gtk_range_set_value(GTK_RANGE(attenuation_scale),
                              (double) adc[active_receiver->adc].attenuation);
        }
        sliders_signal_handler_unblock(G_OBJECT(attenuation_scale), attenuation_scale_signal_id);
      }
      if (rf_gain_scale != NULL) { gtk_range_set_value(GTK_RANGE(rf_gain_scale), adc[active_receiver->adc].gain); }
    }
  }
  return FALSE;
}

void set_attenuation_value(double value) {
  //t_print("%s value=%f\n",__func__,value);
  if (!have_rx_att) { return; }
  adc[active_receiver->adc].attenuation = (int) value;
  schedule_high_priority();
  if (display_sliders) {
    sliders_signal_handler_block(G_OBJECT(attenuation_scale), attenuation_scale_signal_id);
    if (GTK_IS_SPIN_BUTTON(attenuation_scale)) {
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(attenuation_scale),
                                (double) adc[active_receiver->adc].attenuation);
    } else if (GTK_IS_RANGE(attenuation_scale)) {
      gtk_range_set_value(GTK_RANGE(attenuation_scale),
                          (double) adc[active_receiver->adc].attenuation);
    }
    sliders_signal_handler_unblock(G_OBJECT(attenuation_scale), attenuation_scale_signal_id);
  } else {
    char title[64];
    snprintf(title, 64, "Attenuation - ADC-%d (dB)", active_receiver->adc);
    show_popup_slider(ATTENUATION, active_receiver->adc, 0.0, 31.0, 1.0, (double) adc[active_receiver->adc].attenuation,
                      title);
  }
}

static void attenuation_value_changed_cb(GtkWidget *widget, gpointer data) {
  (void)data;
  if (!have_rx_att) {
    return;
  }
  if (GTK_IS_SPIN_BUTTON(widget)) {
    adc[active_receiver->adc].attenuation =
            gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(widget));
  } else if (GTK_IS_RANGE(widget)) {
    adc[active_receiver->adc].attenuation =
            (int) gtk_range_get_value(GTK_RANGE(widget));
  } else {
    return;
  }
  schedule_high_priority();
}

void update_attenuation_label(void) {
  if (hermes_mode == HERMES_MODE_BRICK) {
    gtk_label_set_text(GTK_LABEL(attenuation_label), "S-ATT");
    gtk_widget_set_tooltip_text(attenuation_label, "S-ATT : RX Step Attenuator");
  } else {
    gtk_label_set_text(GTK_LABEL(attenuation_label), "ATT");
  }
}

void att_type_changed(void) {
  //
  // This function manages a transition from/to a CHARLY25 filter board
  // Note all sliders might be non-existent, e.g. if sliders are not
  // displayed at all. So verify all widgets are non-NULL
  //
  //t_print("%s\n",__func__);
  if (filter_board == CHARLY25) {
    if (attenuation_label != NULL) { gtk_widget_hide(attenuation_label); }
    if (rf_gain_label != NULL) { gtk_widget_hide(rf_gain_label); }
    if (attenuation_scale != NULL) { gtk_widget_hide(attenuation_scale); }
    if (c25_box != NULL) { gtk_widget_show(c25_box); }
    //
    // There is no step attenuator visible any more. Set to zero
    //
    set_attenuation_value(0.0);
    set_rf_gain(active_receiver->id, 0.0);  // this will be a no-op
  } else {
    if (attenuation_label != NULL) { gtk_widget_show(attenuation_label); }
    if (rf_gain_label != NULL) { gtk_widget_show(rf_gain_label); }
    if (attenuation_scale != NULL) { gtk_widget_show(attenuation_scale); }
    if (c25_box != NULL) { gtk_widget_hide(c25_box); }
  }
  sliders_active_receiver_changed(NULL);
}

static void c25_att_combobox_changed(GtkWidget *widget, gpointer data) {
  int val = atoi(gtk_combo_box_get_active_id(GTK_COMBO_BOX(widget)));
  if (active_receiver->adc == 0) {
    //
    // this button is only valid for the first ADC
    // store attenuation, such that in meter.c the correct level is displayed
    // There is no adjustable preamp or attenuator, so nail these values to zero
    //
    switch (val) {
    case -36:
      active_receiver->alex_attenuation = 3;
      active_receiver->preamp = 0;
      active_receiver->dither = 0;
      break;
    case -24:
      active_receiver->alex_attenuation = 2;
      active_receiver->preamp = 0;
      active_receiver->dither = 0;
      break;
    case -12:
      active_receiver->alex_attenuation = 1;
      active_receiver->preamp = 0;
      active_receiver->dither = 0;
      break;
    case 0:
      active_receiver->alex_attenuation = 0;
      active_receiver->preamp = 0;
      active_receiver->dither = 0;
      break;
    case 18:
      active_receiver->alex_attenuation = 0;
      active_receiver->preamp = 1;
      active_receiver->dither = 0;
      break;
    case 36:
      active_receiver->alex_attenuation = 0;
      active_receiver->preamp = 1;
      active_receiver->dither = 1;
      break;
    }
  } else {
    //
    // For second ADC, always show "0 dB" on the button
    //
    active_receiver->alex_attenuation = 0;
    active_receiver->preamp = 0;
    active_receiver->dither = 0;
    if (val != 0) {
      gtk_combo_box_set_active_id(GTK_COMBO_BOX(c25_att_combobox), "0");
    }
  }
}

void update_c25_att(void) {
  //
  // Only effective with the CHARLY25 filter board.
  // Change the Att/Preamp combo-box to the current attenuation status
  //
  if (filter_board == CHARLY25) {
    char id[16];
    if (active_receiver->adc != 0) {
      active_receiver->alex_attenuation = 0;
      active_receiver->preamp = 0;
      active_receiver->dither = 0;
    }
    //
    // This is to recover from an "illegal" props file
    //
    if (active_receiver->preamp || active_receiver->dither) {
      active_receiver->alex_attenuation = 0;
    }
    int att = -12 * active_receiver->alex_attenuation + 18 * active_receiver->dither + 18 * active_receiver->preamp;
    snprintf(id, 16, "%d", att);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(c25_att_combobox), id);
  }
}

static void agcgain_value_changed_cb(GtkWidget *widget, gpointer data) {
  (void)data;
  if (GTK_IS_SPIN_BUTTON(widget)) {
    active_receiver->agc_gain = gtk_spin_button_get_value(GTK_SPIN_BUTTON(widget));
  } else if (GTK_IS_RANGE(widget)) {
    active_receiver->agc_gain = gtk_range_get_value(GTK_RANGE(widget));
  } else {
    return;
  }
  rx_set_agc(active_receiver);
  tci_agc_gain_changed(active_receiver->id);
}

void set_agc_gain(int rx, double value) {
  //t_print("%s value=%f\n",__func__, value);
  if (rx >= receivers) { return; }
  receiver[rx]->agc_gain = value;
  rx_set_agc(receiver[rx]);
  if (display_sliders && active_receiver->id == rx) {
    sliders_signal_handler_block(G_OBJECT(agc_gain_scale), agc_gain_scale_signal_id);
    if (GTK_IS_SPIN_BUTTON(agc_gain_scale)) {
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(agc_gain_scale), (double) receiver[rx]->agc_gain);
    } else if (GTK_IS_RANGE(agc_gain_scale)) {
      gtk_range_set_value(GTK_RANGE(agc_gain_scale), (double) receiver[rx]->agc_gain);
    }
    sliders_signal_handler_unblock(G_OBJECT(agc_gain_scale), agc_gain_scale_signal_id);
  } else {
    char title[64];
    snprintf(title, 64, "AGC Gain RX%d", rx + 1);
    show_popup_slider(AGC_GAIN, rx, -20.0, 120.0, 1.0, receiver[rx]->agc_gain, title);
  }
}

static void afgain_value_changed_cb(GtkWidget *widget, gpointer data) {
  (void)data;
  double value;
  if (GTK_IS_SPIN_BUTTON(widget)) {
    value = gtk_spin_button_get_value(GTK_SPIN_BUTTON(widget));
  } else if (GTK_IS_RANGE(widget)) {
    value = gtk_range_get_value(GTK_RANGE(widget));
  } else {
    return;
  }
  if (af_gain_monitor_mode) {
    tx_set_monitor_gain_db(value);
    return;
  }
  active_receiver->volume = value;
  rx_set_af_gain(active_receiver);
  tci_volume_changed(active_receiver->id);
}

void set_af_gain(int rx, double value) {
  if (rx >= receivers) { return; }
  receiver[rx]->volume = value;
  rx_set_af_gain(receiver[rx]);
  if (display_sliders && rx == active_receiver->id) {
    sliders_signal_handler_block(G_OBJECT(af_gain_scale), af_gain_scale_signal_id);
    if (GTK_IS_SPIN_BUTTON(af_gain_scale)) {
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(af_gain_scale), value);
    } else if (GTK_IS_RANGE(af_gain_scale)) {
      gtk_range_set_value(GTK_RANGE(af_gain_scale), value);
    }
    sliders_signal_handler_unblock(G_OBJECT(af_gain_scale), af_gain_scale_signal_id);
  } else {
    char title[64];
    snprintf(title, 64, "AF Gain RX%d", rx + 1);
    show_popup_slider(AF_GAIN, rx, -40.0, 0.0, 1.0, value, title);
  }
}

void set_tx_monitor_state(int state) {
  if (active_receiver == NULL) {
    return;
  }
  if (!af_gain_monitor_volume_initialized) {
    tx_set_monitor_gain_db(active_receiver->volume);
    af_gain_monitor_volume_initialized = TRUE;
  }
  af_gain_monitor_mode = TRUE;
  tx_set_monitor(state ? 1 : 0);
  update_slider_af_gain_btn();
  update_slider_af_gain_scale();
}

void set_tx_monitor_gain(double value) {
  tx_set_monitor_gain_db(value);
  af_gain_monitor_volume_initialized = TRUE;
  if (af_gain_monitor_mode) {
    update_slider_af_gain_scale();
  }
}

static void rf_gain_value_changed_cb(GtkWidget *widget, gpointer data) {
  adc[active_receiver->adc].gain = gtk_range_get_value(GTK_RANGE(rf_gain_scale));
}

// Callback, um rf_gain_slider-Wert im Mainthread zu setzen
gboolean update_rf_gain_slider_value(gpointer data) {
  double value = * (double *) data;
  gtk_range_set_value(GTK_RANGE(rf_gain_scale), value);
  g_free(data);
  return FALSE;
}

void set_rf_gain(int rx, double value) {
  if (!have_rx_gain) { return; }
  if (rx >= receivers) { return; }
  int rxadc = receiver[rx]->adc;
  //t_print("%s rx=%d adc=%d val=%f\n",__func__, rx, rxadc, value);
  adc[rxadc].gain = value;
  if (display_sliders && active_receiver->id == rx) {
    if (pthread_equal(pthread_self(), deskhpsdr_main_thread)) {
      gtk_range_set_value(GTK_RANGE(rf_gain_scale), adc[rxadc].gain);
    } else {
      // wir brauchen ein Callback um den rf_gain_slider nur im Hauptthread zu aktualisieren
      double *val = g_new(double, 1);
      *val = adc[rxadc].gain;
      g_idle_add(update_rf_gain_slider_value, val);
    }
  } else {
    // Falls wir NICHT im Main Thread sind, dürfen wir show_popup_slider()
    // nicht aus einem anderen "fremden" Thread aufrufen, anderenfalls App-Crash !!!
    if (!pthread_equal(pthread_self(), deskhpsdr_main_thread)) {
      return;
    }
    char title[64];
    snprintf(title, 64, "RF Gain ADC %d", rxadc);
    show_popup_slider(RF_GAIN, rxadc, adc[rxadc].min_gain, adc[rxadc].max_gain, 1.0, adc[rxadc].gain, title);
  }
}

void show_filter_width(int rx, int width) {
  //t_print("%s width=%d\n",__func__, width);
  char title[64];
  int min, max;
  snprintf(title, 64, "Filter Width RX%d (Hz)", rx + 1);
  min = 0;
  max = 2 * width;
  if (max < 200) { max = 200; }
  if (width > 1000) {
    max = width + 1000;
    min = width - 1000;
  }
  if (width > 3000) {
    max = width + 2000;
    min = width - 2000;
  }
  show_popup_slider(IF_WIDTH, rx, (double)(min), (double)(max), 1.0, (double) width, title);
}

void show_filter_shift(int rx, int shift) {
  //t_print("%s shift=%d\n",__func__, shift);
  char title[64];
  int min, max;
  snprintf(title, 64, "Filter SHIFT RX%d (Hz)", rx + 1);
  min = shift - 500;
  max = shift + 500;
  show_popup_slider(IF_SHIFT, rx, (double)(min), (double)(max), 1.0, (double) shift, title);
}

static void micgain_value_changed_cb(GtkWidget *widget, gpointer data) {
  if (can_transmit) {
    if (touch_ui) {
      transmitter->mic_gain = gtk_spin_button_get_value(GTK_SPIN_BUTTON(widget));
    } else {
      transmitter->mic_gain = gtk_range_get_value(GTK_RANGE(widget));
    }
    tx_set_mic_gain(transmitter);
    g_idle_add(ext_vfo_update, NULL);
  }
}

void set_linein_gain(double value) {
  //t_print("%s value=%f\n",__func__, value);
  linein_gain = value;
  show_popup_slider(LINEIN_GAIN, 0, -34.0, 12.0, 1.0, linein_gain, "LineIn Gain");
}

void set_mic_gain(double value) {
  //t_print("%s value=%f\n",__func__, value);
  if (can_transmit) {
    transmitter->mic_gain = value;
    tx_set_mic_gain(transmitter);
    if (display_sliders) {
      sliders_signal_handler_block(G_OBJECT(mic_gain_scale), mic_gain_scale_signal_id);
      if (touch_ui) {
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(mic_gain_scale), value);
      } else {
        gtk_range_set_value(GTK_RANGE(mic_gain_scale), value);
      }
      sliders_signal_handler_unblock(G_OBJECT(mic_gain_scale), mic_gain_scale_signal_id);
    } else {
      show_popup_slider(MIC_GAIN, 0, -12.0, 50.0, 1.0, value, "Mic Gain");
    }
  }
}

void update_drive_scale(void) {
  int txmode = vfo_get_tx_mode();
  double value;
  value = radio_get_drive();
  if (device == DEVICE_HERMES_LITE2 && !have_radioberry1 && !have_radioberry2 && !have_radioberry3) { return; }
  if (txmode == modeDIGU || txmode == modeDIGL) {
    if (value > drive_digi_max) { value = drive_digi_max; }
  }
  if (display_sliders) {
    sliders_signal_handler_block(G_OBJECT(drive_scale), drive_scale_signal_id);
    if (touch_ui) {
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(drive_scale), value);
    } else {
      gtk_range_set_value(GTK_RANGE(drive_scale), value);
    }
    sliders_signal_handler_unblock(G_OBJECT(drive_scale), drive_scale_signal_id);
  } else {
    show_popup_slider(DRIVE, 0, 0.0, drive_max, 1.0, value, "TX Drive");
  }
}

void set_drive(double value) {
  //t_print("%s value=%f\n",__func__,value);
  int txmode = vfo_get_tx_mode();
  if (txmode == modeDIGU || txmode == modeDIGL) {
    if (value > drive_digi_max) { value = drive_digi_max; }
  }
  radio_set_drive(value);
  if (display_sliders) {
    if (device == DEVICE_HERMES_LITE2 && pa_enabled && !have_radioberry1 && !have_radioberry2 && !have_radioberry3) {
      value /= 20;
    }
    sliders_signal_handler_block(G_OBJECT(drive_scale), drive_scale_signal_id);
    if (touch_ui) {
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(drive_scale), value);
    } else {
      gtk_range_set_value(GTK_RANGE(drive_scale), value);
    }
    // update the tooltip text if tx_drive is changed
    if (device == DEVICE_HERMES_LITE2 && pa_enabled && !have_radioberry1 && !have_radioberry2 && !have_radioberry3) {
      snprintf(txpwr_ttip_txt, sizeof(txpwr_ttip_txt), "Set TX Pwr in W ≙ %.0f %%", radio_get_drive());
      gtk_widget_set_tooltip_text(drive_scale, NULL);
      gtk_widget_set_tooltip_text(drive_scale, txpwr_ttip_txt);
    }
    sliders_signal_handler_unblock(G_OBJECT(drive_scale), drive_scale_signal_id);
  } else {
    show_popup_slider(DRIVE, 0, 0.0, drive_max, 1.0, value, "TX Drive");
  }
}

static void drive_value_changed_cb(GtkWidget *widget, gpointer data) {
  double value = 0.0;
  if (GTK_IS_SPIN_BUTTON(widget)) {
    value = gtk_spin_button_get_value(GTK_SPIN_BUTTON(widget));
  } else if (GTK_IS_RANGE(widget)) {
    value = gtk_range_get_value(GTK_RANGE(widget));
  }
  // double value = gtk_range_get_value(GTK_RANGE(drive_scale));
  if (device == DEVICE_HERMES_LITE2 && pa_enabled && !have_radioberry1 && !have_radioberry2 && !have_radioberry3) {
    value *= 20;
  }
  t_print("%s: value=%f at device %d\n", __func__, value, device);
  int txmode = vfo_get_tx_mode();
  if (txmode == modeDIGU || txmode == modeDIGL) {
    if (value > drive_digi_max) { value = drive_digi_max; }
  }
  radio_set_drive(value);
  if (can_transmit) {
    int v = vfo_get_tx_vfo();
    int b = vfo[v].band;
    BANDSETTINGS *bs = band_get_settings(b);
    if (bs != NULL && value > 0.0 && value <= 100.0) {
      bs->tx_drive = radio_get_drive_as_int();
      t_print("%s: bs->tx_drive = %d\n", __func__, bs->tx_drive);
    }
  }
  if (device == DEVICE_HERMES_LITE2 && pa_enabled && !have_radioberry1 && !have_radioberry2 && !have_radioberry3) {
    value /= 20;
  }
  if (GTK_IS_SPIN_BUTTON(widget)) {
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(widget), value);
  } else if (GTK_IS_RANGE(widget)) {
    gtk_range_set_value(GTK_RANGE(widget), value);
  }
  // update the tooltip text if tx_drive is changed
  if (device == DEVICE_HERMES_LITE2 && pa_enabled && !have_radioberry1 && !have_radioberry2 && !have_radioberry3) {
    snprintf(txpwr_ttip_txt, sizeof(txpwr_ttip_txt), "Set TX Pwr in W ≙ %.0f %%", radio_get_drive());
    gtk_widget_set_tooltip_text(widget, NULL);
    gtk_widget_set_tooltip_text(widget, txpwr_ttip_txt);
  }
  tci_drive_changed();
}

void show_filter_high(int rx, int var) {
  //t_print("%s var=%d\n",__func__,var);
  char title[64];
  int min, max;
  snprintf(title, 64, "Filter Cut High RX%d (Hz)", rx + 1);
  //
  // The hi-cut is always non-negative
  //
  min = 0;
  max = 2 * var;
  if (max <  200) { max = 200; }
  if (var > 1000) {
    max = var + 1000;
    min = var - 1000;
  }
  show_popup_slider(FILTER_CUT_HIGH, rx, (double)(min), (double)(max), 1.00, (double) var, title);
}

void show_filter_low(int rx, int var) {
  char title[64];
  int min, max;
  snprintf(title, 64, "Filter Cut Low RX%d (Hz)", rx + 1);
  //
  // The low-cut is either always positive, or always negative for a given mode
  //
  if (var > 0) {
    min = 0;
    max = 2 * var;
    if (max <  200) { max = 200; }
    if (var > 1000) {
      max = var + 1000;
      min = var - 1000;
    }
  } else {
    max = 0;
    min = 2 * var;
    if (min >  -200) { min = -200; }
    if (var < -1000) {
      max = var + 1000;
      min = var - 1000;
    }
  }
  show_popup_slider(FILTER_CUT_LOW, rx, (double)(min), (double)(max), 1.00, (double) var, title);
}

static void squelch_value_changed_cb(GtkWidget *widget, gpointer data) {
  (void)data;
  int old_enable = active_receiver->squelch_enable;
  int new_enable;
  if (GTK_IS_SPIN_BUTTON(widget)) {
    active_receiver->squelch = gtk_spin_button_get_value(GTK_SPIN_BUTTON(widget));
  } else if (GTK_IS_RANGE(widget)) {
    active_receiver->squelch = gtk_range_get_value(GTK_RANGE(widget));
  } else {
    return;
  }
  new_enable = (active_receiver->squelch > 0.0);
  active_receiver->squelch_enable = new_enable;
  sliders_signal_handler_block(G_OBJECT(squelch_enable), squelch_enable_signal_id);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(squelch_enable), active_receiver->squelch_enable);
  sliders_signal_handler_unblock(G_OBJECT(squelch_enable), squelch_enable_signal_id);
  rx_set_squelch(active_receiver);
  tci_sql_level_changed(active_receiver->id);
  if (old_enable != new_enable) {
    tci_sql_enable_changed(active_receiver->id);
  }
}

static void squelch_enable_cb(GtkWidget *widget, gpointer data) {
  (void)data;
  int new_enable = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  if (new_enable && active_receiver->squelch <= 0.0) {
    sliders_signal_handler_block(G_OBJECT(widget), squelch_enable_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(widget), FALSE);
    sliders_signal_handler_unblock(G_OBJECT(widget), squelch_enable_signal_id);
    return;
  }
  if (active_receiver->squelch_enable == new_enable) {
    return;
  }
  active_receiver->squelch_enable = new_enable;
  rx_set_squelch(active_receiver);
  tci_sql_enable_changed(active_receiver->id);
}

static void binaural_toggle_cb(GtkWidget *widget, gpointer data) {
  if (active_receiver == NULL) {
    return;
  }
  if (rx_binaural_allowed(active_receiver)) {
    active_receiver->binaural = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  } else {
    active_receiver->binaural = 0;
  }
  rx_set_af_binaural(active_receiver);
  update_slider_binaural_btn();
  if (!tci_is_applying()) {
    tci_rx_bin_enable_changed(active_receiver->id);
  }
}

static void snb_toggle_cb(GtkWidget *widget, gpointer data) {
  active_receiver->snb = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  if (!active_receiver_noise_allowed() && active_receiver->snb) {
    active_receiver->snb = 0;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(widget), FALSE);
  }
  update_noise();
  if (!tci_is_applying()) {
    tci_rx_nb_enable_changed(active_receiver->id);
  }
}

static void local_mic_toggle_cb(GtkToggleButton *btn, gpointer data) {
  TRANSMITTER *tx = (TRANSMITTER *) data;
  gboolean v = gtk_toggle_button_get_active(btn);
  if (v) {
    int rc = audio_open_input();
    if (rc == 0) {
      tx->local_microphone = 1;
    } else {
      tx->local_microphone = 0;
      // Re-entrancy sauber blocken
      g_signal_handlers_block_by_func(btn, G_CALLBACK(local_mic_toggle_cb), data);
      gtk_toggle_button_set_active(btn, FALSE);
      g_signal_handlers_unblock_by_func(btn, G_CALLBACK(local_mic_toggle_cb), data);
      t_print("%s: audio_open_input failed rc=%d\n", __func__, rc);
    }
  } else {
    if (tx->local_microphone) {
      tx->local_microphone = 0;
      audio_close_input();
    }
  }
}

static void tune_drive_changed_cb(GtkWidget *widget, gpointer data) {
  int value = gtk_spin_button_get_value(GTK_SPIN_BUTTON(widget));
  int v_tx = vfo_get_tx_vfo();
  int b = vfo[v_tx].band;
  BANDSETTINGS *bs = band_get_settings(b);
  if (value < 0) { value = 0; }
  if (value > 100) { value = 100; }
  transmitter->tune_drive = value;
  tci_tune_drive_changed();
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(widget), transmitter->tune_drive);
  if (bs != NULL) {
    bs->tune_drive = transmitter->tune_drive;
    t_print("%s: bs->tune_drive = %d\n", __func__, bs->tune_drive);
  }
  if (can_transmit && transmitter->tune_use_drive) {
    transmitter->tune_use_drive = 0;
  }
  g_idle_add(ext_vfo_update, NULL);
}

static void bbcompr_scale_changed_cb(GtkWidget *widget, gpointer data) {
  int mode = vfo_get_tx_mode();
  double v = gtk_spin_button_get_value(GTK_SPIN_BUTTON(widget));
  int    vi = (v >= 0.0) ? (int)(v + 0.5) : (int)(v - 0.5);
  transmitter->compressor_level = vi;
  mode_settings[mode].compressor_level = vi;
  copy_mode_settings(mode);
  tx_set_compressor(transmitter);
  g_idle_add(ext_vfo_update, NULL);
}

static void bbcompr_btn_toggle_cb(GtkWidget *widget, gpointer data) {
  int v = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  int mode = vfo_get_tx_mode();
  if (mode == modeDIGL || mode == modeDIGU) {
    transmitter->compressor = 0;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(widget), transmitter->compressor);
  } else {
    transmitter->compressor = v;
  }
  mode_settings[mode].compressor = v;
  copy_mode_settings(mode);
  tx_set_compressor(transmitter);
  g_idle_add(ext_vfo_update, NULL);
}

static void lev_btn_toggle_cb(GtkWidget *widget, gpointer data) {
  int v = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  int mode = vfo_get_tx_mode();
  if (mode == modeDIGL || mode == modeDIGU) {
    transmitter->lev_enable = 0;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(widget), transmitter->lev_enable);
  } else {
    transmitter->lev_enable = v;
  }
  mode_settings[mode].lev_enable = transmitter->lev_enable;
  copy_mode_settings(mode);
  tx_set_compressor(transmitter);
  g_idle_add(ext_vfo_update, NULL);
}

static void preamp_btn_toggle_cb(GtkWidget *widget, gpointer data) {
  int v = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  int mode = vfo_get_tx_mode();
  if (mode == modeDIGL || mode == modeDIGU) {
    transmitter->addgain_enable = 0;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(widget), transmitter->addgain_enable);
  } else {
    transmitter->addgain_enable = v;
  }
  tx_set_mic_gain(transmitter);
  g_idle_add(ext_vfo_update, NULL);
  update_slider_preamp_button(TRUE);
}

static void lev_scale_changed_cb(GtkWidget *widget, gpointer data) {
  int mode = vfo_get_tx_mode();
  double v = gtk_spin_button_get_value(GTK_SPIN_BUTTON(widget));
  transmitter->lev_gain = v;
  mode_settings[mode].lev_gain = v;
  copy_mode_settings(mode);
  tx_set_compressor(transmitter);
  g_idle_add(ext_vfo_update, NULL);
}

static void local_mic_input_refresh(GtkComboBox *combo) {
  audio_get_cards();
  sliders_signal_handler_block(G_OBJECT(combo), local_mic_input_signal_id);
  gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(combo));
  int active = -1;
  for (int i = 0; i < n_input_devices; i++) {
#ifdef __APPLE__
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), NULL,
                              truncate_text_3p(input_devices[i].description, 32));
#else
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), NULL,
                              truncate_text_3p(input_devices[i].description, 28));
#endif
    if (strcmp(transmitter->microphone_name, input_devices[i].name) == 0) {
      active = i;
    }
  }
  gtk_combo_box_set_active(combo, active);
  sliders_signal_handler_unblock(G_OBJECT(combo), local_mic_input_signal_id);
}

static gboolean local_mic_input_reopen_popup_cb(gpointer data) {
  GtkComboBox *combo = GTK_COMBO_BOX(data);
  if (GTK_IS_COMBO_BOX(combo)) {
    gtk_combo_box_popup(combo);
  }
  return G_SOURCE_REMOVE;
}

static void local_mic_input_popup_notify_cb(GObject *object, GParamSpec *pspec, gpointer data) {
  (void)pspec;
  (void)data;
  static gboolean reopening = FALSE;
  gboolean popup_shown = FALSE;
  g_object_get(object, "popup-shown", &popup_shown, NULL);
  if (!popup_shown) {
    return;
  }
  if (reopening) {
    reopening = FALSE;
    return;
  }
  /*
   * Quartz creates the native popup before popup-shown is notified.  Rebuild
   * the model, then reopen the popup on the next main-loop iteration so the
   * first user click already sees the freshly enumerated device list.
   */
  gtk_combo_box_popdown(GTK_COMBO_BOX(object));
  local_mic_input_refresh(GTK_COMBO_BOX(object));
  reopening = TRUE;
  g_idle_add(local_mic_input_reopen_popup_cb, object);
}

void update_slider_local_mic_input(int src) {
  if (display_sliders) {
    // t_print("%s: local_mic_input = %d src = %d\n", __func__, gtk_combo_box_get_active(GTK_COMBO_BOX(local_mic_input)), src);
    if (src != gtk_combo_box_get_active(GTK_COMBO_BOX(local_mic_input))) {
      sliders_signal_handler_block(G_OBJECT(local_mic_input), local_mic_input_signal_id);
      if (strcmp(transmitter->microphone_name, input_devices[src].name) == 0) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(local_mic_input), src);
      }
      // If the combo box shows no device, take the first one
      // AND set the mic.name to that device name.
      // This situation occurs if the local microphone device in the props
      // file is no longer present
      if (gtk_combo_box_get_active(GTK_COMBO_BOX(local_mic_input))  < 0) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(local_mic_input), 0);
        g_strlcpy(transmitter->microphone_name, input_devices[0].name, sizeof(transmitter->microphone_name));
      }
      sliders_signal_handler_unblock(G_OBJECT(local_mic_input), local_mic_input_signal_id);
      gtk_widget_queue_draw(local_mic_input);
    }
  }
}

void update_slider_bbcompr_button(gboolean show_widget) {
  if (display_sliders) {
    sliders_signal_handler_block(GTK_TOGGLE_BUTTON(bbcompr_btn), bbcompr_btn_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(bbcompr_btn), transmitter->compressor);
    if (show_widget) {
      gtk_widget_set_sensitive(bbcompr_btn, TRUE);
    } else {
      gtk_widget_set_sensitive(bbcompr_btn, FALSE);
    }
    sliders_signal_handler_unblock(GTK_TOGGLE_BUTTON(bbcompr_btn), bbcompr_btn_signal_id);
    gtk_widget_queue_draw(bbcompr_btn);
  }
}

void update_slider_lev_button(gboolean show_widget) {
  if (display_sliders) {
    sliders_signal_handler_block(GTK_TOGGLE_BUTTON(lev_btn), lev_btn_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(lev_btn), transmitter->lev_enable);
    if (show_widget) {
      gtk_widget_set_sensitive(lev_btn, TRUE);
    } else {
      gtk_widget_set_sensitive(lev_btn, FALSE);
    }
    sliders_signal_handler_unblock(GTK_TOGGLE_BUTTON(lev_btn), lev_btn_signal_id);
    gtk_widget_queue_draw(lev_btn);
  }
}

void update_slider_preamp_button(gboolean show_widget) {
  if (display_sliders) {
    sliders_signal_handler_block(GTK_TOGGLE_BUTTON(preamp_btn), preamp_btn_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(preamp_btn), transmitter->addgain_enable);
    char preamp_tip[256];
    if (transmitter->addgain_enable) {
      snprintf(preamp_tip, sizeof(preamp_tip),
               "Switch the optional Mic Preamplifier ON or OFF\n"
               "[Always OFF in DIGU/DIGL]\n"
               "Additional Gain on top of current Mic Gain setting\n"
               "Current Mic Gain %+ddb + Current Preamp Gain %+ddb = %+ddb\n\n"
               "Adjust this value in Menu → TX Menu.", (int) transmitter->mic_gain, (int) transmitter->addgain_gain,
               (int)(transmitter->mic_gain + transmitter->addgain_gain));
    } else {
      snprintf(preamp_tip, sizeof(preamp_tip),
               "Switch the optional Mic Preamplifier ON or OFF\n"
               "[Always OFF in DIGU/DIGL]\n"
               "Additional Gain on top of current Mic Gain setting\n"
               "Current Mic Gain %+ddb\n\n"
               "Adjust this value in Menu → TX Menu.", (int) transmitter->mic_gain);
    }
    gtk_widget_set_tooltip_text(preamp_btn, preamp_tip);
    if (show_widget) {
      gtk_widget_set_sensitive(preamp_btn, TRUE);
    } else {
      gtk_widget_set_sensitive(preamp_btn, FALSE);
    }
    sliders_signal_handler_unblock(GTK_TOGGLE_BUTTON(preamp_btn), preamp_btn_signal_id);
    gtk_widget_queue_draw(preamp_btn);
  }
}

void update_slider_local_mic_button(void) {
  if (display_sliders) {
    sliders_signal_handler_block(GTK_TOGGLE_BUTTON(local_mic_button), local_mic_toggle_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(local_mic_button), transmitter->local_microphone);
    sliders_signal_handler_unblock(GTK_TOGGLE_BUTTON(local_mic_button), local_mic_toggle_signal_id);
    gtk_widget_queue_draw(local_mic_button);
  }
}

void update_slider_tune_drive_scale(gboolean show_widget) {
  if (display_sliders) {
    sliders_signal_handler_block(G_OBJECT(tune_drive_scale), tune_drive_scale_signal_id);
    gtk_spin_button_set_increments(GTK_SPIN_BUTTON(tune_drive_scale),
                                   transmitter->tune_drive_step,
                                   transmitter->tune_drive_step);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(tune_drive_scale), transmitter->tune_drive);
    if (show_widget && !transmitter->tune_use_drive) {
      gtk_widget_set_sensitive(tune_drive_scale, TRUE);
      gtk_widget_show(tune_drive_scale);
      gtk_widget_set_tooltip_text(tune_drive_btn, "TUNE with TUNE Drive:\nSet tune level in percent of maximum TX PWR");
    } else {
      gtk_widget_set_sensitive(tune_drive_scale, FALSE);
      gtk_widget_hide(tune_drive_scale);
      gtk_widget_set_tooltip_text(tune_drive_btn, "TUNE Drive = TX PWR");
    }
    sliders_signal_handler_unblock(G_OBJECT(tune_drive_scale), tune_drive_scale_signal_id);
    gtk_widget_queue_draw(tune_drive_scale);
  }
}

void update_slider_bbcompr_scale(gboolean show_widget) {
  if (display_sliders) {
    sliders_signal_handler_block(G_OBJECT(bbcompr_scale), bbcompr_scale_signal_id);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(bbcompr_scale), transmitter->compressor_level);
    if (show_widget && transmitter->compressor) {
      gtk_widget_set_sensitive(bbcompr_scale, TRUE);
    } else {
      gtk_widget_set_sensitive(bbcompr_scale, FALSE);
    }
    sliders_signal_handler_unblock(G_OBJECT(bbcompr_scale), bbcompr_scale_signal_id);
    gtk_widget_queue_draw(bbcompr_scale);
  }
}

void update_slider_lev_scale(gboolean show_widget) {
  if (display_sliders) {
    sliders_signal_handler_block(G_OBJECT(lev_scale), lev_scale_signal_id);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(lev_scale), transmitter->lev_gain);
    if (show_widget && transmitter->lev_enable) {
      gtk_widget_set_sensitive(lev_scale, TRUE);
    } else {
      gtk_widget_set_sensitive(lev_scale, FALSE);
    }
    sliders_signal_handler_unblock(G_OBJECT(lev_scale), lev_scale_signal_id);
    gtk_widget_queue_draw(lev_scale);
  }
}

void update_slider_af_gain_scale(void) {
  if (display_sliders && af_gain_scale != NULL && active_receiver != NULL) {
    const double value = af_gain_monitor_mode ? tx_get_monitor_gain_db() : active_receiver->volume;
    sliders_signal_handler_block(G_OBJECT(af_gain_scale), af_gain_scale_signal_id);
    if (GTK_IS_SPIN_BUTTON(af_gain_scale)) {
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(af_gain_scale), value);
    } else if (GTK_IS_RANGE(af_gain_scale)) {
      gtk_range_set_value(GTK_RANGE(af_gain_scale), value);
    }
    sliders_signal_handler_unblock(G_OBJECT(af_gain_scale), af_gain_scale_signal_id);
    gtk_widget_set_tooltip_text(af_gain_scale,
                                af_gain_monitor_mode ? "Set TX Monitor Volume" : "Set AF Volume");
    gtk_widget_queue_draw(af_gain_scale);
  }
}

void update_slider_agc_gain_scale(void) {
  if (display_sliders && agc_gain_scale != NULL && active_receiver != NULL) {
    sliders_signal_handler_block(G_OBJECT(agc_gain_scale), agc_gain_scale_signal_id);
    if (GTK_IS_SPIN_BUTTON(agc_gain_scale)) {
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(agc_gain_scale),
                                (double) active_receiver->agc_gain);
    } else if (GTK_IS_RANGE(agc_gain_scale)) {
      gtk_range_set_value(GTK_RANGE(agc_gain_scale),
                          (double) active_receiver->agc_gain);
    }
    sliders_signal_handler_unblock(G_OBJECT(agc_gain_scale), agc_gain_scale_signal_id);
    gtk_widget_queue_draw(agc_gain_scale);
  }
}

void update_slider_autogain_btn(void) {
  if (device == DEVICE_HERMES_LITE2 && display_sliders) {
    sliders_signal_handler_block(GTK_TOGGLE_BUTTON(autogain_btn), autogain_btn_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(autogain_btn), autogain_enabled);
    sliders_signal_handler_unblock(GTK_TOGGLE_BUTTON(autogain_btn), autogain_btn_signal_id);
    gtk_widget_queue_draw(autogain_btn);
  }
}

void update_slider_snb_button(gboolean show_widget) {
  if (display_sliders) {
    sliders_signal_handler_block(GTK_TOGGLE_BUTTON(snb_btn), snb_btn_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(snb_btn), active_receiver->snb);
    if (show_widget) {
      gtk_widget_set_sensitive(snb_btn, TRUE);
    } else {
      gtk_widget_set_sensitive(snb_btn, FALSE);
    }
    sliders_signal_handler_unblock(GTK_TOGGLE_BUTTON(snb_btn), snb_btn_signal_id);
    gtk_widget_queue_draw(snb_btn);
  }
}

void update_slider_binaural_btn(void) {
  if (display_sliders && active_receiver != NULL) {
    if (!rx_binaural_allowed(active_receiver)) {
      active_receiver->binaural = 0;
      rx_set_af_binaural(active_receiver);
    }
    sliders_signal_handler_block(GTK_TOGGLE_BUTTON(binaural_btn), binaural_btn_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(binaural_btn), active_receiver->binaural);
    gtk_widget_set_sensitive(binaural_btn, rx_binaural_allowed(active_receiver));
    sliders_signal_handler_unblock(GTK_TOGGLE_BUTTON(binaural_btn), binaural_btn_signal_id);
    gtk_widget_queue_draw(binaural_btn);
  }
}

static gboolean update_slider_tune_drive_btn_main(gpointer data) {
  gboolean current_tune_state = GPOINTER_TO_INT(data);
  if (display_sliders) {
    sliders_signal_handler_block(GTK_TOGGLE_BUTTON(tune_drive_btn), tune_drive_btn_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(tune_drive_btn), !current_tune_state);
    if (current_tune_state) {
      gtk_label_set_text(GTK_LABEL(tune_drive_label), "TUNING");
    } else {
      gtk_label_set_text(GTK_LABEL(tune_drive_label), "TUNE");
    }
    sliders_signal_handler_unblock(GTK_TOGGLE_BUTTON(tune_drive_btn), tune_drive_btn_signal_id);
    gtk_widget_queue_draw(tune_drive_btn);
  }
  return G_SOURCE_REMOVE;
}

void update_slider_tune_drive_btn(void) {
  gboolean current_tune_state = radio_get_tune();
  g_main_context_invoke(NULL, update_slider_tune_drive_btn_main, GINT_TO_POINTER(current_tune_state));
}

static gboolean update_slider_mic_gain_btn_main(gpointer data) {
  gboolean current_mox_state = GPOINTER_TO_INT(data);
  if (display_sliders && mic_gain_btn != NULL && mic_gain_label != NULL) {
    sliders_signal_handler_block(GTK_TOGGLE_BUTTON(mic_gain_btn), mic_gain_btn_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(mic_gain_btn), !current_mox_state);
    if (current_mox_state) {
      gtk_label_set_text(GTK_LABEL(mic_gain_label), "MOX");
    } else {
      gtk_label_set_text(GTK_LABEL(mic_gain_label), "MIC");
    }
    sliders_signal_handler_unblock(GTK_TOGGLE_BUTTON(mic_gain_btn), mic_gain_btn_signal_id);
    gtk_widget_queue_draw(mic_gain_btn);
  }
  return G_SOURCE_REMOVE;
}

void update_slider_mic_gain_btn(void) {
  gboolean current_mox_state = radio_get_mox();
  g_main_context_invoke(NULL, update_slider_mic_gain_btn_main, GINT_TO_POINTER(current_mox_state));
}

static gboolean mic_gain_button_press_cb(GtkWidget *widget, GdkEventButton *event, gpointer user_data) {
  (void)widget;
  (void)user_data;
  if (event->type != GDK_BUTTON_PRESS || event->button != 1) {
    return FALSE;
  }
  radio_mox_update(!radio_get_mox());
  return TRUE;
}

static gboolean tune_drive_button_press_cb(GtkWidget *widget, GdkEventButton *event, gpointer user_data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return FALSE;
  }
  int state = radio_get_tune();
  if (event->button == 1) {
    radio_tune_update(!state);
    if (device == DEVICE_HERMES_LITE2 && hl2_pico_is_present()) {
      if (!state) {
        hl2_iob_set_antenna_tuner(1);
      } else {
        hl2_iob_set_antenna_tuner(0);
      }
    }
  } else if (event->button == 3) {
    radio_tune_update(!state);
  } else {
    return FALSE;
  }
  update_slider_tune_drive_btn();
  return TRUE;
}

void update_slider_af_gain_btn(void) {
  if (display_sliders && af_gain_btn != NULL && af_gain_label != NULL && active_receiver != NULL) {
    char label[16];
    sliders_signal_handler_block(G_OBJECT(af_gain_btn), af_gain_btn_signal_id);
    if (af_gain_monitor_mode) {
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(af_gain_btn), tx_get_monitor());
      gtk_label_set_text(GTK_LABEL(af_gain_label), tx_get_monitor() ? "MON EN" : "MON DIS");
      gtk_widget_set_tooltip_text(af_gain_btn,
                                  tx_get_monitor()
                                  ? "Press button to disable TX monitor.\nLong press to return to RX volume/mute."
                                  : "Press button to enable TX monitor.\nLong press to return to RX volume/mute.");
    } else {
      const int rx_num = active_receiver->id + 1;
      // invert button, red = MUTE, green = Playback
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(af_gain_btn), !active_receiver->local_audio_mute);
      if (active_receiver->local_audio_mute) {
        snprintf(label, sizeof(label), "MUTE RX%d", rx_num);
        gtk_label_set_text(GTK_LABEL(af_gain_label), label);
        gtk_widget_set_tooltip_text(af_gain_btn,
                                    "Press button for PLAY local Audio.\nLong press for TX Monitor.");
      } else {
        snprintf(label, sizeof(label), "VOL RX%d", rx_num);
        gtk_label_set_text(GTK_LABEL(af_gain_label), label);
        gtk_widget_set_tooltip_text(af_gain_btn,
                                    "Press button for MUTE local Audio.\nTCI audio remains unaffected and continues running.\nLong press for TX Monitor.");
      }
    }
    sliders_signal_handler_unblock(G_OBJECT(af_gain_btn), af_gain_btn_signal_id);
    gtk_widget_queue_draw(af_gain_btn);
  }
}

static void af_gain_toggle_cb(GtkWidget *widget, gpointer data) {
  (void) widget;
  (void) data;
  if (active_receiver == NULL) {
    return;
  }
  if (af_gain_long_press) {
    update_slider_af_gain_btn();
    return;
  }
  if (af_gain_monitor_mode) {
    tx_set_monitor(!tx_get_monitor());
    update_slider_af_gain_btn();
    t_print("%s: TX monitor = %d\n", __func__, tx_get_monitor());
    return;
  }
  active_receiver->local_audio_mute = !active_receiver->local_audio_mute;
  update_slider_af_gain_btn();
  g_idle_add(ext_vfo_update, NULL);
  t_print("%s: active_receiver->local_audio_mute = %d\n",
          __func__,
          active_receiver->local_audio_mute);
}

static gboolean af_gain_long_press_clear_cb(gpointer data) {
  (void) data;
  af_gain_long_press = FALSE;
  return G_SOURCE_REMOVE;
}

static void af_gain_long_press_cb(GtkGestureLongPress *gesture, gdouble x, gdouble y, gpointer data) {
  (void) gesture;
  (void) x;
  (void) y;
  (void) data;
  af_gain_long_press = TRUE;
  if (!af_gain_monitor_mode) {
    // Initialize the TX monitor volume from the active RX only once per
    // deskHPSDR session. Subsequent MON entries keep the user's MON level.
    if (!af_gain_monitor_volume_initialized) {
      tx_set_monitor_gain_db(active_receiver->volume);
      af_gain_monitor_volume_initialized = TRUE;
    }
    af_gain_monitor_mode = TRUE;
  } else {
    tx_set_monitor(0);
    af_gain_monitor_mode = FALSE;
  }
  update_slider_af_gain_btn();
  update_slider_af_gain_scale();
}

static void af_gain_long_press_end_cb(GtkGesture *gesture, GdkEventSequence *sequence, gpointer data) {
  (void) gesture;
  (void) sequence;
  (void) data;
  if (af_gain_long_press) {
    g_idle_add(af_gain_long_press_clear_cb, NULL);
  }
}

void update_slider_split_btn(void) {
  if (display_sliders) {
    sliders_signal_handler_block(GTK_TOGGLE_BUTTON(split_btn), split_btn_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(split_btn), split);
    sliders_signal_handler_unblock(GTK_TOGGLE_BUTTON(split_btn), split_btn_signal_id);
    gtk_widget_queue_draw(split_btn);
  }
}

static void split_btn_toggle_cb(GtkWidget *widget, gpointer data) {
  int new = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  radio_set_split(new);
  update_slider_split_btn();
}

static void swap_btn_pressed_cb(GtkWidget *widget, gpointer data) {
  vfo_a_swap_b();
}

static void swap_btn_released_cb(GtkWidget *widget, gpointer data) {
  return;
}

static void equal_btn_pressed_cb(GtkWidget *widget, gpointer data) {
  vfo_a_to_b();
}

static void equal_btn_released_cb(GtkWidget *widget, gpointer data) {
  return;
}

void update_slider_nr_btn(gboolean show_widget) {
  if (display_sliders && (have_rx_gain || have_rx_att)) {
    sliders_signal_handler_block(G_OBJECT(nr_btn), nr_btn_signal_id);
    gtk_button_set_label(GTK_BUTTON(nr_btn), nr_labels[active_receiver->nr]);
    if (active_receiver->nr > 0) {
      gtk_style_context_add_class(nr_context, "active");
    } else {
      gtk_style_context_remove_class(nr_context, "active");
    }
    if (show_widget) {
      gtk_widget_set_sensitive(nr_btn, TRUE);
    } else {
      gtk_widget_set_sensitive(nr_btn, FALSE);
    }
    sliders_signal_handler_unblock(G_OBJECT(nr_btn), nr_btn_signal_id);
    gtk_widget_queue_draw(nr_btn);
  }
}

static gboolean nr_btn_pressed_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return FALSE;
  }
  if (event->button == GDK_BUTTON_SECONDARY) {
    start_noise();
    return TRUE;
  }
  if (event->button != GDK_BUTTON_PRIMARY) {
    return FALSE;
  }
  if (!active_receiver_noise_allowed()) {
    active_receiver->nr = 0;
    update_noise();
    tci_rx_nr_enable_changed(active_receiver->id);
    return TRUE;
  }
  int id = active_receiver->id;
  active_receiver->nr++;
  if (active_receiver->nr > NR_MAX) {
    active_receiver->nr = 0;
  }
  if (id == 0) {
    int mode = vfo[id].mode;
    mode_settings[mode].nr = active_receiver->nr;
    copy_mode_settings(mode);
  }
  update_noise();
  tci_rx_nr_enable_changed(active_receiver->id);
  gtk_button_set_label(GTK_BUTTON(widget),
                       nr_labels[active_receiver->nr]);
  if (active_receiver->nr > 0) {
    gtk_style_context_add_class(nr_context, "active");
  } else {
    gtk_style_context_remove_class(nr_context, "active");
  }
  return TRUE;
}

void update_slider_agc_btn(void) {
  if (display_sliders) {
    sliders_signal_handler_block(G_OBJECT(agc_btn), agc_btn_signal_id);
    gtk_button_set_label(GTK_BUTTON(agc_btn), agc_labels[active_receiver->agc]);
    sliders_signal_handler_unblock(G_OBJECT(agc_btn), agc_btn_signal_id);
    gtk_widget_queue_draw(agc_btn);
    if (active_receiver->agc > 0) {
      gtk_style_context_add_class(agc_context, "active");
    } else {
      gtk_style_context_remove_class(agc_context, "active");
    }
  }
}

static void agc_btn_pressed_cb(GtkWidget *widget, gpointer data) {
  active_receiver->agc++;
  if (active_receiver->agc >= AGC_LAST) {
    active_receiver->agc = 0;
  }
  rx_set_agc(active_receiver);
  tci_agc_mode_changed(active_receiver->id);
  gtk_button_set_label(GTK_BUTTON(agc_btn), agc_labels[active_receiver->agc]);
  g_idle_add(ext_vfo_update, NULL);
  if (active_receiver->agc > 0) {
    gtk_style_context_add_class(agc_context, "active");
  } else {
    gtk_style_context_remove_class(agc_context, "active");
  }
}

void update_slider_ps_btn(void) {
  if (can_transmit && display_sliders && (have_rx_gain || have_rx_att)) {
    sliders_signal_handler_block(GTK_TOGGLE_BUTTON(ps_btn), ps_btn_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ps_btn), transmitter->puresignal);
    sliders_signal_handler_unblock(GTK_TOGGLE_BUTTON(ps_btn), ps_btn_signal_id);
    gtk_widget_queue_draw(ps_btn);
  }
}

static void ps_toggle_cb(GtkWidget *widget, gpointer data) {
  if (can_transmit) {
    if (!transmitter->puresignal) {
      ps_zero_att_warning_show(GTK_WINDOW(top_window));
    }
    tx_ps_onoff(transmitter, transmitter->puresignal ? 0 : 1);
  }
  update_slider_ps_btn();
}

static gboolean ps_btn_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type == GDK_BUTTON_PRESS && event->button == GDK_BUTTON_SECONDARY) {
    start_ps();
    return TRUE;
  }
  return FALSE;
}

#if defined (__AUTOG__)
static void autogain_enable_cb(GtkWidget *widget, gpointer data) {
  autogain_enabled = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  launch_autogain_hl2();
  g_idle_add(ext_vfo_update, NULL);
}
#endif

void update_slider_squelch(RECEIVER *rx) {
  if (display_sliders && rx != NULL && rx->id == active_receiver->id) {
    sliders_signal_handler_block(G_OBJECT(squelch_scale), squelch_signal_id);
    if (GTK_IS_SPIN_BUTTON(squelch_scale)) {
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(squelch_scale), rx->squelch);
    } else if (GTK_IS_RANGE(squelch_scale)) {
      gtk_range_set_value(GTK_RANGE(squelch_scale), rx->squelch);
    }
    sliders_signal_handler_unblock(G_OBJECT(squelch_scale), squelch_signal_id);
    sliders_signal_handler_block(G_OBJECT(squelch_enable), squelch_enable_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(squelch_enable), rx->squelch_enable);
    sliders_signal_handler_unblock(G_OBJECT(squelch_enable), squelch_enable_signal_id);
  }
}

void set_squelch(RECEIVER *rx) {
  int old_enable = rx->squelch_enable;
  int new_enable;
  //t_print("%s\n",__func__);
  //
  // automatically enable/disable squelch if squelch value changed
  // you can still enable/disable squelch via the check-box, but
  // as soon the slider is moved squelch is enabled/disabled
  // depending on the "new" squelch value
  //
  new_enable = (rx->squelch > 0.0);
  rx->squelch_enable = new_enable;
  rx_set_squelch(rx);
  tci_sql_level_changed(rx->id);
  if (old_enable != new_enable) {
    tci_sql_enable_changed(rx->id);
  }
  if (display_sliders && rx->id == active_receiver->id) {
    update_slider_squelch(rx);
  } else {
    char title[64];
    snprintf(title, 64, "Squelch RX%d", rx->id + 1);
    show_popup_slider(SQUELCH, rx->id, 0.0, 100.0, 1.0, rx->squelch, title);
  }
}

void show_diversity_gain(void) {
  show_popup_slider(DIV_GAIN, 0, -27.0, 27.0, 0.01, div_gain, "Diversity Gain");
}

void show_diversity_phase(void) {
  show_popup_slider(DIV_PHASE, 0, -180.0, 180.0, 0.1, div_phase, "Diversity Phase");
}

static void vfo_step_btn_cb(GtkButton *button, gpointer data) {
  int rx_id;
  int steps;
  (void)button;
  if (active_receiver == NULL || receivers <= 0) {
    return;
  }
  rx_id = CLAMP(active_receiver->id, 0, receivers - 1);
  /*
   * Bei einer ungültigen ursprünglichen ID nicht stillschweigend
   * RX0 oder den letzten RX abstimmen.
   */
  if (rx_id != active_receiver->id ||
      receiver[rx_id] != active_receiver) {
    return;
  }
  steps = GPOINTER_TO_INT(data);
  vfo_id_step(rx_id, steps);
}

static void vfo_step_size_btn_cb(GtkButton *button, gpointer data) {
  int rx_id;
  int step_index;
  int direction;
  (void)button;
  if (active_receiver == NULL || receivers <= 0) {
    return;
  }
  rx_id = active_receiver->id;
  if (rx_id < 0 ||
      rx_id >= receivers ||
      receiver[rx_id] != active_receiver) {
    return;
  }
  direction = GPOINTER_TO_INT(data);
  step_index = vfo_get_stepindex(rx_id);
  vfo_set_step_from_index(rx_id, step_index + direction);
  g_idle_add(ext_vfo_update, NULL);
}

/*
static void band_step_btn_cb(GtkButton *button, gpointer data) {
  int rx_id;
  int direction;
  (void)button;
  if (active_receiver == NULL || receivers <= 0) {
    return;
  }
  rx_id = active_receiver->id;
  if (rx_id < 0 ||
      rx_id >= receivers ||
      receiver[rx_id] != active_receiver) {
    return;
  }
  direction = GPOINTER_TO_INT(data);
  if (direction > 0) {
    band_plus(rx_id);
  } else if (direction < 0) {
    band_minus(rx_id);
  }
}
*/
static void band_menu_btn_cb(GtkButton *button, gpointer data) {
  (void)button;
  (void)data;
  start_band();
}

static void mode_menu_btn_cb(GtkButton *button, gpointer data) {
  (void)button;
  (void)data;
  start_mode();
}

static void rx_filter_menu_btn_cb(GtkButton *button, gpointer data) {
  (void)button;
  (void)data;
  start_filter();
}

static void nr_menu_btn_cb(GtkButton *button, gpointer data) {
  (void)button;
  (void)data;
  start_noise();
}

static gboolean vox_menu_btn_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type == GDK_BUTTON_PRESS) {
    switch (event->button) {
    case GDK_BUTTON_PRIMARY:   // linke Maustaste
      start_vox();
      break;
    case GDK_BUTTON_SECONDARY: // rechte Maustaste
      vox_enabled = !vox_enabled;
      g_idle_add(ext_vfo_update, NULL);
      /* falls notwendig Einstellungen speichern */
      // radio_save_state();
      return TRUE;   /* Rechtsklick verbraucht */
      break;
    case GDK_BUTTON_MIDDLE:
      break;
    }
  }
  return FALSE;   // Event weiterreichen -> "clicked" funktioniert weiterhin
}

// will ce called from radio.c and initializing the slider surface depend from the selected screen size
GtkWidget *sliders_init(int my_width, int my_height) {
  // width = my_width - 50;
  width = my_width;
  int selected_mode = vfo[active_receiver->id].mode;
  int widget_height = 0;
  int spin_abstand = 8;
  height = my_height;
  widget_height = height / 2;
  if (can_transmit && display_extra_sliders) {
    widget_height = height / 3;
  }
  ui_print("sliders_init: width=%d height=%d widget_height=%d\n", width, height, widget_height);
  int box_left_width = (int) floor(my_width / 3);  // abrunden auf ganze Zahl
  int box_right_width = box_left_width - 50;
  int box_middle_width = my_width - box_left_width - box_right_width - 50;
  ui_print("%s: my_width = %d box_left_width = %d box_middle_width = %d box_right_width = %d (summe = %d)\n",
           __func__, my_width, box_left_width, box_middle_width, box_right_width,
           box_left_width + box_middle_width + box_right_width);
  //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
  /* Basic layout GRID "sliders"
  *
  * |--------------------------------------- width ----------------------------------------------|
  * +------------------------------+------------------------------+------------------------------+ -+-
  * | VOLUME                       |  AGC                         | RxPGA                        |  |
  * +------------------------------+------------------------------+------------------------------+  |
  * | MIC GAIN                     |  TX PWR                      | SQL                          |  height
  * +------------------------------+------------------------------+------------------------------+  |
  * | TUNE DRV    | MIC PREAMP.    |  LOC MIC                     | BBPROC       |  LEVELLER     |  |
  * +------------------------------+------------------------------+------------------------------+ -+-
  *
  */
  if (sliders) {
    g_clear_pointer(&sliders, gtk_widget_destroy);
  }
  sliders = gtk_grid_new();
  WEAKEN(sliders);
  gtk_widget_set_size_request(sliders, width, height);
  gtk_grid_set_row_homogeneous(GTK_GRID(sliders), FALSE);
  gtk_grid_set_column_homogeneous(GTK_GRID(sliders), FALSE);
  gtk_widget_set_margin_top(sliders, 0);    // Kein Abstand oben
  gtk_widget_set_margin_bottom(sliders, 0);  // Kein Abstand unten
  gtk_widget_set_margin_start(sliders, 3);  // Kein Abstand am Anfang
  gtk_widget_set_margin_end(sliders, 3);    // Kein Abstand am Ende
  // Safety: Gain und Att dürfen nicht gleichzeitig aktiv sein
  g_return_val_if_fail(!(have_rx_gain && have_rx_att), sliders);
  //-----------------------------------------------------------------------------------------------------------
  // Hauptcontainer: horizontale Box für Volume
  GtkWidget *box_Z1_left = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);   // 3px Abstand zwischen Label & Slider
  gtk_widget_set_size_request(box_Z1_left, box_left_width, widget_height);
  gtk_box_set_spacing(GTK_BOX(box_Z1_left), 5);
  //-----------------------------------------------------------------------------------------------------------
  af_gain_btn = gtk_toggle_button_new_with_label("Volume");
  WEAKEN(af_gain_btn);
  // gtk_widget_set_name(af_gain_btn, "medium_toggle_button");
  gtk_widget_set_name(af_gain_btn, "front_toggle_button");
  if (!active_receiver->local_audio_mute) {
    gtk_widget_set_tooltip_text(af_gain_btn,
                                "Press button for MUTE local Audio.\nTCI audio remains unaffected and continues running.");
  } else if (active_receiver->local_audio_mute) {
    gtk_widget_set_tooltip_text(af_gain_btn, "Press button for PLAY local Audio");
  }
  // invert button, red = MUTE, green = Playback
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(af_gain_btn), !active_receiver->local_audio_mute);
  // begin label definition inside button
  af_gain_label = gtk_bin_get_child(GTK_BIN(af_gain_btn));
  gtk_label_set_justify(GTK_LABEL(af_gain_label), GTK_JUSTIFY_CENTER);
  update_slider_af_gain_btn();
  // end label definition
  // Label breiter erzwingen
  gtk_widget_set_size_request(af_gain_btn, 105, -1);  // z.B. 100px
  gtk_widget_set_margin_top(af_gain_btn, 0);
  gtk_widget_set_margin_bottom(af_gain_btn, 0);
  gtk_widget_set_margin_end(af_gain_btn, 0);    // rechter Rand (Ende)
  gtk_widget_set_halign(af_gain_btn, GTK_ALIGN_START);
  gtk_widget_set_valign(af_gain_btn, GTK_ALIGN_CENTER);
  af_gain_btn_signal_id = g_signal_connect(G_OBJECT(af_gain_btn), "toggled", G_CALLBACK(af_gain_toggle_cb),
    NULL);
  GtkGesture *af_gain_long_press_gesture = gtk_gesture_long_press_new(af_gain_btn);
  gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(af_gain_long_press_gesture), GTK_PHASE_TARGET);
  g_signal_connect(af_gain_long_press_gesture, "pressed", G_CALLBACK(af_gain_long_press_cb), NULL);
  g_signal_connect(af_gain_long_press_gesture, "end", G_CALLBACK(af_gain_long_press_end_cb), NULL);
  g_object_set_data_full(G_OBJECT(af_gain_btn), "af-gain-long-press-gesture",
                         af_gain_long_press_gesture, g_object_unref);
  // Widgets in Box packen
  gtk_box_pack_start(GTK_BOX(box_Z1_left), af_gain_btn, FALSE, FALSE, 0);
  //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
  if (touch_ui) {
    af_gain_scale = gtk_spin_button_new_with_range(-40.0, 0.0, 1.0);
    WEAKEN(af_gain_scale);
    gtk_widget_set_name(af_gain_scale, "front_spin_button");
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(af_gain_scale), TRUE);
    gtk_spin_button_set_snap_to_ticks(GTK_SPIN_BUTTON(af_gain_scale), TRUE);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(af_gain_scale), active_receiver->volume);
    gtk_widget_set_margin_top(af_gain_scale, spin_abstand);
    gtk_widget_set_margin_bottom(af_gain_scale, spin_abstand);
    gtk_widget_set_margin_start(af_gain_scale, 0);
    gtk_widget_set_margin_end(af_gain_scale, 0);  // rechter Rand (Ende)
    gtk_widget_set_hexpand(af_gain_scale, FALSE);  // fülle Box nicht nach rechts
    gtk_widget_set_halign(af_gain_scale, GTK_ALIGN_START);
    // gtk_widget_set_valign(af_gain_scale, GTK_ALIGN_CENTER);
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z1_left), af_gain_scale, FALSE, FALSE, 0);
  } else {
    af_gain_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -40.0, 0.0, 1.0);
    WEAKEN(af_gain_scale);
    gtk_widget_set_margin_end(af_gain_scale, 0);  // rechter Rand (Ende)
    gtk_widget_set_hexpand(af_gain_scale, FALSE);  // fülle Box nicht nach rechts
    gtk_range_set_increments(GTK_RANGE(af_gain_scale), 1.0, 1.0);
    gtk_range_set_value(GTK_RANGE(af_gain_scale), active_receiver->volume);
    for (float i = -40.0; i <= 0.0; i += 5.0) {
      gtk_scale_add_mark(GTK_SCALE(af_gain_scale), i, GTK_POS_TOP, NULL);
    }
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z1_left), af_gain_scale, TRUE, TRUE, 0);
  }
  gtk_widget_set_tooltip_text(af_gain_scale, "Set AF Volume");
  af_gain_scale_signal_id = g_signal_connect(G_OBJECT(af_gain_scale), "value_changed",
    G_CALLBACK(afgain_value_changed_cb), NULL);
  if (touch_ui) {
    nr_menu_btn = gtk_button_new_with_label("NR Menu");
    WEAKEN(nr_menu_btn);
    gtk_widget_set_name(nr_menu_btn, "medium_toggle_button");
    gtk_widget_set_tooltip_text(nr_menu_btn, "Noise reduction menu active VFO");
    nr_menu_label = gtk_bin_get_child(GTK_BIN(nr_menu_btn));
    gtk_label_set_justify(GTK_LABEL(nr_menu_label), GTK_JUSTIFY_CENTER);
    gtk_widget_set_margin_start(nr_menu_label, 3);
    gtk_widget_set_margin_end(nr_menu_label, 3);
    gtk_widget_set_size_request(nr_menu_btn, 55, -1);
    gtk_widget_set_margin_top(nr_menu_btn, 0);
    gtk_widget_set_margin_bottom(nr_menu_btn, 0);
    gtk_widget_set_margin_start(nr_menu_btn, 3);
    gtk_widget_set_margin_end(nr_menu_btn, 0);
    gtk_widget_set_halign(nr_menu_btn, GTK_ALIGN_END);
    gtk_widget_set_valign(nr_menu_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(nr_menu_btn, FALSE);
    gtk_box_pack_start(GTK_BOX(box_Z1_left), nr_menu_btn, TRUE, TRUE, 0);
    g_signal_connect(G_OBJECT(nr_menu_btn), "clicked", G_CALLBACK(nr_menu_btn_cb), NULL);
    //+++++
    rx_filter_menu_btn = gtk_button_new_with_label("RX Filter");
    WEAKEN(rx_filter_menu_btn);
    gtk_widget_set_name(rx_filter_menu_btn, "medium_toggle_button");
    gtk_widget_set_tooltip_text(rx_filter_menu_btn, "RX Filter selection active VFO");
    rx_filter_menu_label = gtk_bin_get_child(GTK_BIN(rx_filter_menu_btn));
    gtk_label_set_justify(GTK_LABEL(rx_filter_menu_label), GTK_JUSTIFY_CENTER);
    gtk_widget_set_margin_start(rx_filter_menu_label, 3);
    gtk_widget_set_margin_end(rx_filter_menu_label, 3);
    gtk_widget_set_size_request(rx_filter_menu_btn, 55, -1);
    gtk_widget_set_margin_top(rx_filter_menu_btn, 0);
    gtk_widget_set_margin_bottom(rx_filter_menu_btn, 0);
    gtk_widget_set_margin_start(rx_filter_menu_btn, 3);
    gtk_widget_set_margin_end(rx_filter_menu_btn, 5);
    gtk_widget_set_halign(rx_filter_menu_btn, GTK_ALIGN_END);
    gtk_widget_set_valign(rx_filter_menu_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(rx_filter_menu_btn, FALSE);
    gtk_box_pack_start(GTK_BOX(box_Z1_left), rx_filter_menu_btn, TRUE, TRUE, 0);
    g_signal_connect(G_OBJECT(rx_filter_menu_btn), "clicked", G_CALLBACK(rx_filter_menu_btn_cb), NULL);
  } else {
    rx_filter_menu_btn = NULL;
    rx_filter_menu_label = NULL;
    nr_menu_btn = NULL;
    nr_menu_label = NULL;
  }
  //-----------------------------------------------------------------------------------------------------------
  // In Grid einhängen → 1 Spalte, volle Kontrolle über Breite via Box
  gtk_grid_attach(GTK_GRID(sliders), box_Z1_left, 0, 0, 1, 1);   // Zeile 0 Spalte 0
  //-----------------------------------------------------------------------------------------------------------
  // Hauptcontainer: horizontale Box für AGC
  GtkWidget *box_Z1_middle = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);   // 3px Abstand zwischen Label & Slider
  gtk_widget_set_size_request(box_Z1_middle, box_middle_width, widget_height);
  gtk_box_set_spacing(GTK_BOX(box_Z1_middle), 5);
  //-----------------------------------------------------------------------------------------------------------
  agc_btn = gtk_button_new_with_label(agc_labels[active_receiver->agc]);
  WEAKEN(agc_btn);
  gtk_widget_set_name(agc_btn, "medium_toggle_button");
  agc_context = gtk_widget_get_style_context(agc_btn);
  if (active_receiver->agc > 0) {
    gtk_style_context_add_class(agc_context, "active");
  } else {
    gtk_style_context_remove_class(agc_context, "active");
  }
  gtk_widget_set_tooltip_text(agc_btn, "Set AGC speed:\n"
                              "OFF → LONG → SLOW → MIDDLE → FAST");
  // begin label definition inside button
  agc_label = gtk_bin_get_child(GTK_BIN(agc_btn));
  gtk_label_set_justify(GTK_LABEL(agc_label), GTK_JUSTIFY_CENTER);
  // end label definition
  gtk_widget_set_size_request(agc_btn, 90, -1);  // z.B. 100px
  gtk_widget_set_margin_top(agc_btn, 0);
  gtk_widget_set_margin_bottom(agc_btn, 0);
  gtk_widget_set_margin_start(agc_btn, 0);
  gtk_widget_set_margin_end(agc_btn, 0);
  gtk_widget_set_halign(agc_btn, GTK_ALIGN_START);
  gtk_widget_set_valign(agc_btn, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand(agc_btn, FALSE);  // fülle Box nicht nach rechts
  agc_btn_signal_id = g_signal_connect(agc_btn, "pressed", G_CALLBACK(agc_btn_pressed_cb), NULL);
  // g_signal_connect(agc_btn, "released", G_CALLBACK(agc_btn_pressed_cb), NULL);
  // Widgets in Box packen
  gtk_box_pack_start(GTK_BOX(box_Z1_middle), agc_btn, FALSE, FALSE, 0);
  //-----------------------------------------------------------------------------------------------------------
  //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
  if (touch_ui) {
    agc_gain_scale = gtk_spin_button_new_with_range(-20.0, 120.0, 1.0);
    WEAKEN(agc_gain_scale);
    gtk_widget_set_name(agc_gain_scale, "front_spin_button");
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(agc_gain_scale), TRUE);
    gtk_spin_button_set_snap_to_ticks(GTK_SPIN_BUTTON(agc_gain_scale), TRUE);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(agc_gain_scale), (double) active_receiver->agc_gain);
    gtk_widget_set_margin_top(agc_gain_scale, spin_abstand);
    gtk_widget_set_margin_bottom(agc_gain_scale, spin_abstand);
    gtk_widget_set_margin_start(agc_gain_scale, 0);
    gtk_widget_set_margin_end(agc_gain_scale, 0);  // rechter Rand (Ende)
    gtk_widget_set_hexpand(agc_gain_scale, FALSE);  // fülle Box nicht nach rechts
    // gtk_widget_set_halign(agc_gain_scale, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(agc_gain_scale, GTK_ALIGN_START);
    // gtk_widget_set_valign(agc_gain_scale, GTK_ALIGN_CENTER);
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z1_middle), agc_gain_scale, FALSE, FALSE, 0);
  } else {
    agc_gain_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -20.0, 120.0, 1.0);
    WEAKEN(agc_gain_scale);
    gtk_range_set_increments(GTK_RANGE(agc_gain_scale), 1.0, 1.0);
    gtk_range_set_value(GTK_RANGE(agc_gain_scale), (double) active_receiver->agc_gain);
    for (double agc_mark = -20.0; agc_mark <= 120.0; agc_mark += 20.0) {
      gtk_scale_add_mark(GTK_SCALE(agc_gain_scale), agc_mark, GTK_POS_TOP, NULL);
    }
    gtk_widget_set_margin_end(agc_gain_scale, 0);  // rechter Rand (Ende)
    gtk_widget_set_hexpand(agc_gain_scale, FALSE);  // fülle Box nicht nach rechts
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z1_middle), agc_gain_scale, TRUE, TRUE, 0);
  }
  gtk_widget_set_tooltip_text(agc_gain_scale,
                              "AGC of the currently active receiver.\n"
                              "Adjust coral colored horizontal line\n"
                              "slightly above the noise floor.");
  agc_gain_scale_signal_id = g_signal_connect(G_OBJECT(agc_gain_scale), "value_changed",
    G_CALLBACK(agcgain_value_changed_cb),
    NULL);
  //------------------------------------------------------------------------------------------------------
  if (touch_ui) {
    vfo_fdwn_btn = gtk_button_new_with_label("<<");
    WEAKEN(vfo_fdwn_btn);
    gtk_widget_set_name(vfo_fdwn_btn, "medium_toggle_button");
    gtk_widget_set_tooltip_text(vfo_fdwn_btn, "Tune active VFO down by 10 steps");
    vfo_fdwn_label = gtk_bin_get_child(GTK_BIN(vfo_fdwn_btn));
    gtk_label_set_justify(GTK_LABEL(vfo_fdwn_label), GTK_JUSTIFY_CENTER);
    gtk_widget_set_size_request(vfo_fdwn_btn, 35, -1);
    gtk_widget_set_margin_top(vfo_fdwn_btn, 0);
    gtk_widget_set_margin_bottom(vfo_fdwn_btn, 0);
    gtk_widget_set_margin_start(vfo_fdwn_btn, 3);
    gtk_widget_set_margin_end(vfo_fdwn_btn, 0);
    gtk_widget_set_halign(vfo_fdwn_btn, GTK_ALIGN_END);
    // gtk_widget_set_valign(vfo_fdwn_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(vfo_fdwn_btn, FALSE);
    gtk_box_pack_start(GTK_BOX(box_Z1_middle), vfo_fdwn_btn, TRUE, TRUE, 0);
    g_signal_connect(G_OBJECT(vfo_fdwn_btn),
                     "clicked",
                     G_CALLBACK(vfo_step_btn_cb),
                     GINT_TO_POINTER(-10));
    vfo_dwn_btn = gtk_button_new_with_label("<");
    WEAKEN(vfo_dwn_btn);
    gtk_widget_set_name(vfo_dwn_btn, "medium_toggle_button");
    gtk_widget_set_tooltip_text(vfo_dwn_btn, "Tune active VFO down by 1 steps");
    vfo_dwn_label = gtk_bin_get_child(GTK_BIN(vfo_dwn_btn));
    gtk_label_set_justify(GTK_LABEL(vfo_dwn_label), GTK_JUSTIFY_CENTER);
    gtk_widget_set_size_request(vfo_dwn_btn, 35, -1);
    gtk_widget_set_margin_top(vfo_dwn_btn, 0);
    gtk_widget_set_margin_bottom(vfo_dwn_btn, 0);
    gtk_widget_set_margin_start(vfo_dwn_btn, 3);
    gtk_widget_set_margin_end(vfo_dwn_btn, 0);
    gtk_widget_set_halign(vfo_dwn_btn, GTK_ALIGN_END);
    // gtk_widget_set_valign(vfo_dwn_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(vfo_dwn_btn, FALSE);
    gtk_box_pack_start(GTK_BOX(box_Z1_middle), vfo_dwn_btn, TRUE, TRUE, 0);
    g_signal_connect(G_OBJECT(vfo_dwn_btn),
                     "clicked",
                     G_CALLBACK(vfo_step_btn_cb),
                     GINT_TO_POINTER(-1));
    vfo_up_btn = gtk_button_new_with_label(">");
    WEAKEN(vfo_up_btn);
    gtk_widget_set_name(vfo_up_btn, "medium_toggle_button");
    gtk_widget_set_tooltip_text(vfo_up_btn, "Tune active VFO up by 1 steps");
    vfo_up_label = gtk_bin_get_child(GTK_BIN(vfo_up_btn));
    gtk_label_set_justify(GTK_LABEL(vfo_up_label), GTK_JUSTIFY_CENTER);
    gtk_widget_set_size_request(vfo_up_btn, 35, -1);
    gtk_widget_set_margin_top(vfo_up_btn, 0);
    gtk_widget_set_margin_bottom(vfo_up_btn, 0);
    gtk_widget_set_margin_start(vfo_up_btn, 3);
    gtk_widget_set_margin_end(vfo_up_btn, 0);
    gtk_widget_set_halign(vfo_up_btn, GTK_ALIGN_START);
    // gtk_widget_set_valign(vfo_up_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(vfo_up_btn, FALSE);
    gtk_box_pack_start(GTK_BOX(box_Z1_middle), vfo_up_btn, TRUE, TRUE, 0);
    g_signal_connect(G_OBJECT(vfo_up_btn),
                     "clicked",
                     G_CALLBACK(vfo_step_btn_cb),
                     GINT_TO_POINTER(1));
    vfo_fup_btn = gtk_button_new_with_label(">>");
    WEAKEN(vfo_fup_btn);
    gtk_widget_set_name(vfo_fup_btn, "medium_toggle_button");
    gtk_widget_set_tooltip_text(vfo_fup_btn, "Tune active VFO up by 10 steps");
    vfo_fup_label = gtk_bin_get_child(GTK_BIN(vfo_fup_btn));
    gtk_label_set_justify(GTK_LABEL(vfo_fup_label), GTK_JUSTIFY_CENTER);
    gtk_widget_set_size_request(vfo_fup_btn, 35, -1);
    gtk_widget_set_margin_top(vfo_fup_btn, 0);
    gtk_widget_set_margin_bottom(vfo_fup_btn, 0);
    gtk_widget_set_margin_start(vfo_fup_btn, 3);
    gtk_widget_set_margin_end(vfo_fup_btn, 0);
    gtk_widget_set_halign(vfo_fup_btn, GTK_ALIGN_START);
    // gtk_widget_set_valign(vfo_fup_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(vfo_fup_btn, FALSE);
    gtk_box_pack_start(GTK_BOX(box_Z1_middle), vfo_fup_btn, TRUE, TRUE, 0);
    g_signal_connect(G_OBJECT(vfo_fup_btn),
                     "clicked",
                     G_CALLBACK(vfo_step_btn_cb),
                     GINT_TO_POINTER(10));
  } else {
    vfo_fdwn_btn = NULL;
    vfo_fdwn_label = NULL;
    vfo_dwn_btn = NULL;
    vfo_dwn_label = NULL;
    vfo_up_btn = NULL;
    vfo_up_label = NULL;
    vfo_fup_btn = NULL;
    vfo_fup_label = NULL;
  }
  //------------------------------------------------------------------------------------------------------
  // In Grid einhängen → 1 Spalte, volle Kontrolle über Breite via Box
  gtk_grid_attach(GTK_GRID(sliders), box_Z1_middle, 1, 0, 1, 1);   // Zeile 0 Spalte 1
  //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
  if (have_rx_gain) {
    //-----------------------------------------------------------------------------------------------------------
    // Hauptcontainer: horizontale Box für RF Gain
    GtkWidget *box_Z1_right = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);   // 3px Abstand zwischen Label & Slider
    gtk_widget_set_size_request(box_Z1_right, box_right_width, widget_height);
    gtk_box_set_spacing(GTK_BOX(box_Z1_right), 5);
    //-----------------------------------------------------------------------------------------------------------
#if defined (__AUTOG__)
    if (device == DEVICE_HERMES_LITE2 && can_transmit) {
      autogain_btn = gtk_toggle_button_new_with_label("RxPGA");
      WEAKEN(autogain_btn);
      gtk_widget_set_tooltip_text(autogain_btn, "AutoGain ON/OFF");
      gtk_widget_set_name(autogain_btn, "medium_toggle_button");
      // Label breiter erzwingen
      gtk_widget_set_size_request(autogain_btn, 90, -1);  // z.B. 100px
      gtk_widget_set_margin_top(autogain_btn, 0);
      gtk_widget_set_margin_bottom(autogain_btn, 0);
      gtk_widget_set_margin_end(autogain_btn, 0);    // rechter Rand (Ende)
      gtk_widget_set_margin_start(autogain_btn, 0);    // linker Rand (Anfang)
      gtk_widget_set_halign(autogain_btn, GTK_ALIGN_START);
      gtk_widget_set_valign(autogain_btn, GTK_ALIGN_CENTER);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(autogain_btn), autogain_enabled);
      // begin label definition inside button
      rf_gain_label = gtk_bin_get_child(GTK_BIN(autogain_btn));
      g_signal_connect(autogain_btn, "toggled", G_CALLBACK(autogain_enable_cb), NULL);
      // Widgets in Box packen
      gtk_box_pack_start(GTK_BOX(box_Z1_right), autogain_btn, FALSE, FALSE, 0);
    } else {
      // if not HL2 make sure, that all autogain is OFF
      if (autogain_enabled || autogain_time_enabled) {
        autogain_enabled = 0;
        autogain_time_enabled = 0;
      }
      autogain_btn = NULL;
      rf_gain_label = gtk_label_new("RF Gain");
      WEAKEN(rf_gain_label);
      gtk_widget_set_name(rf_gain_label, "boldlabel_border_blue");
      // Label breiter erzwingen
      gtk_widget_set_size_request(rf_gain_label, 90, -1);  // z.B. 100px
      gtk_widget_set_margin_top(rf_gain_label, 0);
      gtk_widget_set_margin_bottom(rf_gain_label, 0);
      gtk_widget_set_margin_end(rf_gain_label, 0);    // rechter Rand (Ende)
      gtk_widget_set_margin_start(rf_gain_label, 0);    // linker Rand (Anfang)
      gtk_widget_set_halign(rf_gain_label, GTK_ALIGN_START);
      gtk_widget_set_valign(rf_gain_label, GTK_ALIGN_CENTER);
      // Widgets in Box packen
      gtk_box_pack_start(GTK_BOX(box_Z1_right), rf_gain_label, FALSE, FALSE, 0);
    }
#else
    if (device == DEVICE_HERMES_LITE2) {
      rf_gain_label = gtk_label_new("RxPGA");
    } else {
      rf_gain_label = gtk_label_new("RF Gain");
    }
    WEAKEN(rf_gain_label);
    gtk_widget_set_name(rf_gain_label, "boldlabel_border_blue");
    // Label breiter erzwingen
    gtk_widget_set_size_request(rf_gain_label, 90, -1);  // z.B. 100px
    gtk_widget_set_margin_top(rf_gain_label, 0);
    gtk_widget_set_margin_bottom(rf_gain_label, 0);
    gtk_widget_set_margin_end(rf_gain_label, 0);    // rechter Rand (Ende)
    gtk_widget_set_margin_start(rf_gain_label, 0);    // linker Rand (Anfang)
    gtk_widget_set_halign(rf_gain_label, GTK_ALIGN_START);
    gtk_widget_set_valign(rf_gain_label, GTK_ALIGN_CENTER);
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z1_right), rf_gain_label, FALSE, FALSE, 0);
#endif
    //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
    t_print("%s: adc[0].min_gain = %f adc[0].max_gain = %f\n", __func__, adc[0].min_gain, adc[0].max_gain);
    rf_gain_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, adc[0].min_gain, adc[0].max_gain, 1.0);
    WEAKEN(rf_gain_scale);
    gtk_range_set_value(GTK_RANGE(rf_gain_scale), adc[0].gain);
    gtk_range_set_increments(GTK_RANGE(rf_gain_scale), 1.0, 1.0);
    double steps = 1.0;
    if (adc[0].max_gain > 10) { steps = 10.0; }
    if (adc[0].max_gain > 99) { steps = 20.0; }
    for (double i = adc[0].min_gain; i <= adc[0].max_gain; i += steps) {
      gtk_scale_add_mark(GTK_SCALE(rf_gain_scale), i, GTK_POS_TOP, NULL);
    }
    rf_gain_scale_signal_id = g_signal_connect(G_OBJECT(rf_gain_scale), "value_changed",
      G_CALLBACK(rf_gain_value_changed_cb), NULL);
    gtk_widget_set_margin_start(rf_gain_scale, 0);  // rechter Rand (Ende)
    gtk_widget_set_margin_end(rf_gain_scale, 0);  // rechter Rand (Ende)
    gtk_widget_set_hexpand(rf_gain_scale, FALSE);  // fülle Box nicht nach rechts
    if (strcmp(radio->name, "sdrplay") == 0) {
      gtk_widget_set_tooltip_text(rf_gain_scale, "[RFGR] Set RF Gain Reduction:\n\n"
                                  "0 = no RF Gain Reduction\n"
                                  "higher Value = increase RF Gain Reduction\n"
                                  "(Range of RF Gain Reduction is device-dependent)");
    }
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z1_right), rf_gain_scale, TRUE, TRUE, 0);
    //-------------------------------------------------------------------------------------------
    nr_btn = gtk_button_new_with_label(nr_labels[active_receiver->nr]);
    WEAKEN(nr_btn);
    nr_context = gtk_widget_get_style_context(nr_btn);
    if (active_receiver->nr > 0) {
      gtk_style_context_add_class(nr_context, "active");
    } else {
      gtk_style_context_remove_class(nr_context, "active");
    }
    gtk_widget_set_name(nr_btn, "medium_toggle_button");
    gtk_widget_set_tooltip_text(nr_btn, "Set Noise Reduction type:\n"
                                "OFF → NR → NR2 → NR3 → NR4 → NNR\n\n"
                                "Right click: Open NR Menu");
    // begin label definition inside button
    nr_label = gtk_bin_get_child(GTK_BIN(nr_btn));
    gtk_label_set_justify(GTK_LABEL(nr_label), GTK_JUSTIFY_CENTER);
    // end label definition
    gtk_widget_set_size_request(nr_btn, box_right_width / 6, -1);  // z.B. 100px
    gtk_widget_set_margin_top(nr_btn, 0);
    gtk_widget_set_margin_bottom(nr_btn, 0);
    gtk_widget_set_margin_start(nr_btn, 0);
    gtk_widget_set_margin_end(nr_btn, 0);
    gtk_widget_set_halign(nr_btn, GTK_ALIGN_START);
    gtk_widget_set_valign(nr_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(nr_btn, FALSE);  // fülle Box nicht nach rechts
    gtk_widget_add_events(nr_btn, GDK_BUTTON_PRESS_MASK);
    nr_btn_signal_id = g_signal_connect(nr_btn, "button-press-event", G_CALLBACK(nr_btn_pressed_cb), NULL);
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z1_right), nr_btn, FALSE, FALSE, 0);
    //-------------------------------------------------------------------------------------------
    if (can_transmit && display_sliders && (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL)) {
      ps_btn = gtk_toggle_button_new_with_label("PS");
      WEAKEN(ps_btn);
      // gtk_widget_set_name(snb_btn, "front_toggle_button");
      gtk_widget_set_name(ps_btn, "medium_toggle_button");
      gtk_widget_set_tooltip_text(ps_btn, "Pure Signal ON / OFF\n"
                                  "(aka Digital Predistortion [DPD] for RF)\n"
                                  "When enabled, enhances IP3 performance up to -60 dBc.\n\n"
                                  "Please check first PS Menu for correct settings.\n"
                                  "When using an external PA, an RF sampler is required\n"
                                  "to provide RF signal feedback to the SDR.\n\n"
                                  "Right click: open PS Menu");
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ps_btn), transmitter->puresignal);
      // begin label definition inside button
      ps_label = gtk_bin_get_child(GTK_BIN(ps_btn));
      gtk_label_set_justify(GTK_LABEL(ps_label), GTK_JUSTIFY_CENTER);
      // end label definition
      gtk_widget_set_size_request(ps_btn, box_right_width / 6, -1);  // z.B. 100px
      gtk_widget_set_margin_top(ps_btn, 0);
      gtk_widget_set_margin_bottom(ps_btn, 0);
      gtk_widget_set_margin_end(ps_btn, 0);    // rechter Rand (Ende)
      gtk_widget_set_margin_start(ps_btn, 0);    // linker Rand (Anfang)
      gtk_widget_set_halign(ps_btn, GTK_ALIGN_START);
      gtk_widget_set_valign(ps_btn, GTK_ALIGN_CENTER);
      ps_btn_signal_id = g_signal_connect(G_OBJECT(ps_btn), "toggled", G_CALLBACK(ps_toggle_cb), NULL);
      gtk_widget_add_events(ps_btn, GDK_BUTTON_PRESS_MASK);
      g_signal_connect(G_OBJECT(ps_btn), "button-press-event", G_CALLBACK(ps_btn_cb), NULL);
      // Widgets in Box packen
      gtk_box_pack_start(GTK_BOX(box_Z1_right), ps_btn, FALSE, FALSE, 0);
    } else {
      ps_btn = NULL;
      ps_label = NULL;
    }
    //-------------------------------------------------------------------------------------------
    gtk_grid_attach(GTK_GRID(sliders), box_Z1_right, 2, 0, 1, 1);   // Zeile 0 Spalte 2
  } else {
    rf_gain_label = NULL;
    autogain_btn = NULL;
    rf_gain_scale = NULL;
  }
  //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
  if (have_rx_att) {
    //-----------------------------------------------------------------------------------------------------------
    // Hauptcontainer: horizontale Box für RF Gain
    GtkWidget *box_Z1_right = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);   // 3px Abstand zwischen Label & Slider
    gtk_widget_set_size_request(box_Z1_right, box_right_width, widget_height);
    gtk_box_set_spacing(GTK_BOX(box_Z1_right), 5);
    //-----------------------------------------------------------------------------------------------------------
    if (hermes_mode == HERMES_MODE_BRICK) {
      attenuation_label = gtk_label_new("S-ATT");
      gtk_widget_set_tooltip_text(attenuation_label, "S-ATT : RX Step Attenuator");
    } else {
      attenuation_label = gtk_label_new("ATT");
    }
    WEAKEN(attenuation_label);
    gtk_widget_set_name(attenuation_label, "boldlabel_border_blue");
    // Label breiter erzwingen
    gtk_widget_set_size_request(attenuation_label, 90, -1);  // z.B. 100px
    gtk_widget_set_margin_top(attenuation_label, 0);
    gtk_widget_set_margin_bottom(attenuation_label, 0);
    gtk_widget_set_margin_end(attenuation_label, 0);    // rechter Rand (Ende)
    gtk_widget_set_margin_start(attenuation_label, 0);    // linker Rand (Anfang)
    gtk_widget_set_halign(attenuation_label, GTK_ALIGN_START);
    gtk_widget_set_valign(attenuation_label, GTK_ALIGN_CENTER);
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z1_right), attenuation_label, FALSE, FALSE, 0);
    //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
    if (touch_ui) {
      attenuation_scale = gtk_spin_button_new_with_range(0.0, 31.0, 1.0);
      WEAKEN(attenuation_scale);
      gtk_widget_set_name(attenuation_scale, "front_spin_button");
      gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(attenuation_scale), TRUE);
      gtk_spin_button_set_snap_to_ticks(GTK_SPIN_BUTTON(attenuation_scale), TRUE);
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(attenuation_scale), adc[active_receiver->adc].attenuation);
      gtk_widget_set_margin_top(attenuation_scale, spin_abstand);
      gtk_widget_set_margin_bottom(attenuation_scale, spin_abstand);
      gtk_widget_set_margin_start(attenuation_scale, 0);
      gtk_widget_set_margin_end(attenuation_scale, 0);  // rechter Rand (Ende)
      gtk_widget_set_hexpand(attenuation_scale, FALSE);  // fülle Box nicht nach rechts
      gtk_widget_set_halign(attenuation_scale, GTK_ALIGN_CENTER);
      // Widgets in Box packen
      gtk_box_pack_start(GTK_BOX(box_Z1_right), attenuation_scale, TRUE, FALSE, 0);
    } else {
      attenuation_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, 31.0, 1.0);
      WEAKEN(attenuation_scale);
      gtk_range_set_value(GTK_RANGE(attenuation_scale), adc[active_receiver->adc].attenuation);
      gtk_range_set_increments(GTK_RANGE(attenuation_scale), 1.0, 1.0);
      for (double i = 0.0; i <= 31.0; i += 5.0) {
        gtk_scale_add_mark(GTK_SCALE(attenuation_scale), i, GTK_POS_TOP, NULL);
      }
      gtk_widget_set_margin_end(attenuation_scale, 0);  // rechter Rand (Ende)
      gtk_widget_set_hexpand(attenuation_scale, FALSE);  // fülle Box nicht nach rechts
      // Widgets in Box packen
      gtk_box_pack_start(GTK_BOX(box_Z1_right), attenuation_scale, TRUE, TRUE, 0);
    }
    gtk_widget_set_tooltip_text(attenuation_scale,
                                "RX Step Attenuator for adjustment RF Gain:\n"
                                "Range 0db - 31db");
    attenuation_scale_signal_id = g_signal_connect(G_OBJECT(attenuation_scale), "value_changed",
      G_CALLBACK(attenuation_value_changed_cb), NULL);
    //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
    nr_btn = gtk_button_new_with_label(nr_labels[active_receiver->nr]);
    WEAKEN(nr_btn);
    nr_context = gtk_widget_get_style_context(nr_btn);
    if (active_receiver->nr > 0) {
      gtk_style_context_add_class(nr_context, "active");
    } else {
      gtk_style_context_remove_class(nr_context, "active");
    }
    gtk_widget_set_name(nr_btn, "medium_toggle_button");
    gtk_widget_set_tooltip_text(nr_btn, "Set Noise Reduction type:\n"
                                "OFF → NR → NR2 → NR3 → NR4 → NNR\n\n"
                                "Right click: Open NR Menu");
    // begin label definition inside button
    nr_label = gtk_bin_get_child(GTK_BIN(nr_btn));
    gtk_label_set_justify(GTK_LABEL(nr_label), GTK_JUSTIFY_CENTER);
    // end label definition
    gtk_widget_set_size_request(nr_btn, box_right_width / 6, -1);  // z.B. 100px
    gtk_widget_set_margin_top(nr_btn, 0);
    gtk_widget_set_margin_bottom(nr_btn, 0);
    gtk_widget_set_margin_start(nr_btn, 0);
    gtk_widget_set_margin_end(nr_btn, 0);
    gtk_widget_set_halign(nr_btn, GTK_ALIGN_START);
    gtk_widget_set_valign(nr_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(nr_btn, FALSE);  // fülle Box nicht nach rechts
    gtk_widget_add_events(nr_btn, GDK_BUTTON_PRESS_MASK);
    nr_btn_signal_id = g_signal_connect(nr_btn, "button-press-event", G_CALLBACK(nr_btn_pressed_cb), NULL);
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z1_right), nr_btn, FALSE, FALSE, 0);
    //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
    if (can_transmit && (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL)) {
      ps_btn = gtk_toggle_button_new_with_label("PS");
      WEAKEN(ps_btn);
      // gtk_widget_set_name(snb_btn, "front_toggle_button");
      gtk_widget_set_name(ps_btn, "medium_toggle_button");
      gtk_widget_set_tooltip_text(ps_btn, "Pure Signal ON / OFF\n"
                                  "(aka Digital Predistortion [DPD] for RF)\n"
                                  "When enabled, enhances IP3 performance up to -60 dBc.\n\n"
                                  "Please check first PS Menu for correct settings.\n"
                                  "When using an external PA, an RF sampler is required\n"
                                  "to provide RF signal feedback to the SDR.\n\n"
                                  "Right click: open PS Menu");
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ps_btn), transmitter->puresignal);
      // begin label definition inside button
      ps_label = gtk_bin_get_child(GTK_BIN(ps_btn));
      gtk_label_set_justify(GTK_LABEL(ps_label), GTK_JUSTIFY_CENTER);
      // end label definition
      gtk_widget_set_size_request(ps_btn, box_right_width / 6, -1);  // z.B. 100px
      gtk_widget_set_margin_top(ps_btn, 0);
      gtk_widget_set_margin_bottom(ps_btn, 0);
      gtk_widget_set_margin_end(ps_btn, 0);    // rechter Rand (Ende)
      gtk_widget_set_margin_start(ps_btn, 0);    // linker Rand (Anfang)
      gtk_widget_set_halign(ps_btn, GTK_ALIGN_START);
      gtk_widget_set_valign(ps_btn, GTK_ALIGN_CENTER);
      ps_btn_signal_id = g_signal_connect(G_OBJECT(ps_btn), "toggled", G_CALLBACK(ps_toggle_cb), NULL);
      gtk_widget_add_events(ps_btn, GDK_BUTTON_PRESS_MASK);
      g_signal_connect(G_OBJECT(ps_btn), "button-press-event", G_CALLBACK(ps_btn_cb), NULL);
      // Widgets in Box packen
      gtk_box_pack_start(GTK_BOX(box_Z1_right), ps_btn, FALSE, FALSE, 0);
    }
    //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
    gtk_grid_attach(GTK_GRID(sliders), box_Z1_right, 2, 0, 1, 1);   // Zeile 0 Spalte 2
  } else {
    attenuation_label = NULL;
    attenuation_scale = NULL;
    if (!have_rx_gain) {
      nr_btn = NULL;
      nr_label = NULL;
      nr_context = NULL;
      nr_btn_signal_id = 0;
      ps_btn = NULL;
      ps_label = NULL;
      ps_btn_signal_id = 0;
    }
  }
  //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
  // C25: eine Box (Label kompakt, Combo flexibel) in Z0/S2
  c25_att_label = gtk_label_new("ATT/Pre");
  gtk_widget_set_name(c25_att_label, "boldlabel_border_blue");
  // Label breiter erzwingen
  gtk_widget_set_size_request(c25_att_label, 90, -1);  // z.B. 100px
  gtk_widget_set_margin_top(c25_att_label, 0);
  gtk_widget_set_margin_bottom(c25_att_label, 0);
  gtk_widget_set_margin_end(c25_att_label, 0);    // rechter Rand (Ende)
  gtk_widget_set_margin_start(c25_att_label, 0);    // linker Rand (Anfang)
  gtk_widget_set_halign(c25_att_label, GTK_ALIGN_START);
  gtk_widget_set_valign(c25_att_label, GTK_ALIGN_CENTER);
  c25_att_combobox = gtk_combo_box_text_new();
  gtk_widget_set_name(c25_att_combobox, "boldlabel");
  gtk_widget_set_margin_top(c25_att_combobox, 5);
  gtk_widget_set_margin_bottom(c25_att_combobox, 5);
  gtk_widget_set_margin_start(c25_att_combobox, 3);
  gtk_widget_set_margin_end(c25_att_combobox, 3);  // rechter Rand (Ende)
  gtk_widget_set_hexpand(c25_att_combobox, FALSE);  // fülle Box nicht nach rechts
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c25_att_combobox), "-36", "-36 dB");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c25_att_combobox), "-24", "-24 dB");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c25_att_combobox), "-12", "-12 dB");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c25_att_combobox), "0",   "  0 dB");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c25_att_combobox), "18",  "+18 dB");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c25_att_combobox), "36",  "+36 dB");
  g_signal_connect(G_OBJECT(c25_att_combobox), "changed",
                   G_CALLBACK(c25_att_combobox_changed), NULL);
  c25_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
  gtk_box_pack_start(GTK_BOX(c25_box), c25_att_label,     FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c25_box), c25_att_combobox,  FALSE, FALSE, 0);
  gtk_box_set_spacing(GTK_BOX(c25_box), 5);
  gtk_widget_set_size_request(c25_box, box_right_width, widget_height);
  gtk_grid_attach(GTK_GRID(sliders), c25_box, /*col*/ 2, /*row*/ 0, /*w*/ 1, /*h*/ 1);
  if (filter_board == CHARLY25) {
    update_c25_att();
    gtk_widget_show(c25_box);
  } else {
    gtk_widget_hide(c25_box);
  }
  //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
  if (can_transmit) {
    // Hauptcontainer: horizontale Box für RF Gain
    GtkWidget *box_Z2_left = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);   // 3px Abstand zwischen Label & Slider
    gtk_widget_set_size_request(box_Z2_left, box_left_width, widget_height);
    gtk_box_set_spacing(GTK_BOX(box_Z2_left), 5);
    //-----------------------------------------------------------------------------------------------------------
    mic_gain_btn = gtk_toggle_button_new_with_label(radio_get_mox() ? "MOX" : "MIC");
    WEAKEN(mic_gain_btn);
    gtk_widget_set_name(mic_gain_btn, "front_toggle_button");
    gtk_widget_set_tooltip_text(mic_gain_btn, "Toggle MOX for manual transmit");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(mic_gain_btn), !radio_get_mox());
    mic_gain_label = gtk_bin_get_child(GTK_BIN(mic_gain_btn));
    gtk_label_set_justify(GTK_LABEL(mic_gain_label), GTK_JUSTIFY_CENTER);
    gtk_widget_set_size_request(mic_gain_btn, 105, -1);
    gtk_widget_set_margin_top(mic_gain_btn, 0);
    gtk_widget_set_margin_bottom(mic_gain_btn, 0);
    gtk_widget_set_halign(mic_gain_btn, GTK_ALIGN_START);
    gtk_widget_set_valign(mic_gain_btn, GTK_ALIGN_CENTER);
    gtk_widget_add_events(mic_gain_btn, GDK_BUTTON_PRESS_MASK);
    mic_gain_btn_signal_id = g_signal_connect(G_OBJECT(mic_gain_btn),
      "button-press-event",
      G_CALLBACK(mic_gain_button_press_cb),
      NULL);
    gtk_box_pack_start(GTK_BOX(box_Z2_left), mic_gain_btn, FALSE, FALSE, 0);
    //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
    if (touch_ui) {
      mic_gain_scale = gtk_spin_button_new_with_range(-12.0, 50.0, 1.0);
      gtk_widget_set_name(mic_gain_scale, "front_spin_button");
      gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(mic_gain_scale), TRUE);
      gtk_spin_button_set_snap_to_ticks(GTK_SPIN_BUTTON(mic_gain_scale), TRUE);
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(mic_gain_scale), (double) transmitter->mic_gain);
      gtk_widget_set_margin_top(mic_gain_scale, spin_abstand);
      gtk_widget_set_margin_bottom(mic_gain_scale, spin_abstand);
      gtk_widget_set_margin_start(mic_gain_scale, 3);
      gtk_widget_set_margin_end(mic_gain_scale, 0);  // rechter Rand (Ende)
      gtk_widget_set_hexpand(mic_gain_scale, FALSE);  // fülle Box nicht nach rechts
      gtk_widget_set_halign(mic_gain_scale, GTK_ALIGN_START);
      // gtk_widget_set_halign(mic_gain_scale, GTK_ALIGN_CENTER);
      gtk_box_pack_start(GTK_BOX(box_Z2_left), mic_gain_scale, FALSE, FALSE, 0);
    } else {
      mic_gain_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -12.0, 50.0, 1.0);
      gtk_widget_set_margin_start(mic_gain_scale, 0);  // rechter Rand (Ende)
      gtk_widget_set_margin_end(mic_gain_scale, 0);  // rechter Rand (Ende)
      gtk_widget_set_hexpand(mic_gain_scale, FALSE);  // fülle Box nicht nach rechts
      gtk_range_set_increments(GTK_RANGE(mic_gain_scale), 1.0, 1.0);
      gtk_range_set_value(GTK_RANGE(mic_gain_scale), transmitter->mic_gain);
      for (float i = -12.0; i <= 50.0; i += 6.0) {
        gtk_scale_add_mark(GTK_SCALE(mic_gain_scale), i, GTK_POS_TOP, NULL);
      }
      gtk_box_pack_start(GTK_BOX(box_Z2_left), mic_gain_scale, TRUE, TRUE, 0);
    }
    gtk_widget_set_tooltip_text(mic_gain_scale, "Set Mic Gain in db");
    mic_gain_scale_signal_id = g_signal_connect(G_OBJECT(mic_gain_scale), "value_changed",
      G_CALLBACK(micgain_value_changed_cb), NULL);
    //-----------------------------------------------------------------------------------------------------------
    if (can_transmit && touch_ui) {
      vox_menu_btn = gtk_button_new_with_label("VOX Menu");
      WEAKEN(vox_menu_btn);
      gtk_widget_set_name(vox_menu_btn, "medium_toggle_button");
      gtk_widget_set_tooltip_text(vox_menu_btn, "Left click  : VOX menu\n"
                                  "Right click : VOX ON/OFF");
      vox_menu_label = gtk_bin_get_child(GTK_BIN(vox_menu_btn));
      gtk_label_set_justify(GTK_LABEL(vox_menu_label), GTK_JUSTIFY_CENTER);
      gtk_widget_set_margin_start(vox_menu_label, 3);
      gtk_widget_set_margin_end(vox_menu_label, 3);
      gtk_widget_set_size_request(vox_menu_btn, 55, -1);
      gtk_widget_set_margin_top(vox_menu_btn, 0);
      gtk_widget_set_margin_bottom(vox_menu_btn, 0);
      gtk_widget_set_margin_start(vox_menu_btn, 3);
      gtk_widget_set_margin_end(vox_menu_btn, 0);
      gtk_widget_set_halign(vox_menu_btn, GTK_ALIGN_END);
      gtk_widget_set_valign(vox_menu_btn, GTK_ALIGN_CENTER);
      gtk_widget_set_hexpand(vox_menu_btn, FALSE);
      gtk_box_pack_start(GTK_BOX(box_Z2_left), vox_menu_btn, TRUE, TRUE, 0);
      gtk_widget_add_events(vox_menu_btn, GDK_BUTTON_PRESS_MASK);
      g_signal_connect(G_OBJECT(vox_menu_btn), "button-press-event", G_CALLBACK(vox_menu_btn_cb), NULL);
    } else {
      vox_menu_btn = NULL;
      vox_menu_label = NULL;
    }
    //----------------
    preamp_btn = gtk_toggle_button_new_with_label("Mic PreA");
    gtk_widget_set_name(preamp_btn, "medium_toggle_button");
    char preamp_tip[256];
    if (transmitter->addgain_enable) {
      snprintf(preamp_tip, sizeof(preamp_tip),
               "Switch the optional Mic Preamplifier ON or OFF\n"
               "[Always OFF in DIGU/DIGL]\n"
               "Additional Gain on top of current Mic Gain\n"
               "Current Mic Gain %+ddb + Current Preamp Gain %+ddb = %+ddb\n\n"
               "Adjust this value in Menu → TX Menu.", (int) transmitter->mic_gain, (int) transmitter->addgain_gain,
               (int)(transmitter->mic_gain + transmitter->addgain_gain));
    } else {
      snprintf(preamp_tip, sizeof(preamp_tip),
               "Switch the optional Mic Preamplifier ON or OFF\n"
               "[Always OFF in DIGU/DIGL]\n"
               "Additional Gain gain on top of current Mic Gain\n"
               "Current Mic Gain %+ddb\n\n"
               "Adjust this value in Menu → TX Menu.", (int) transmitter->mic_gain);
    }
    gtk_widget_set_tooltip_text(preamp_btn, preamp_tip);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(preamp_btn), transmitter->addgain_enable);
    // begin label definition inside button
    preamp_label = gtk_bin_get_child(GTK_BIN(preamp_btn));
    gtk_label_set_justify(GTK_LABEL(preamp_label), GTK_JUSTIFY_CENTER);
    // end label definition
    gtk_widget_set_size_request(preamp_btn, box_middle_width / 6, -1);  // z.B. 100px
    gtk_widget_set_margin_top(preamp_btn, 0);
    gtk_widget_set_margin_bottom(preamp_btn, 0);
    gtk_widget_set_margin_start(preamp_btn, 0);
    gtk_widget_set_margin_end(preamp_btn, 5);
    gtk_widget_set_valign(preamp_btn, GTK_ALIGN_CENTER);
    if (touch_ui) {
      gtk_widget_set_halign(preamp_btn, GTK_ALIGN_END);
      // Widgets in Box packen
      gtk_box_pack_start(GTK_BOX(box_Z2_left), preamp_btn, TRUE, TRUE, 0);
    } else {
      gtk_widget_set_halign(preamp_btn, GTK_ALIGN_START);
      // Widgets in Box packen
      gtk_box_pack_start(GTK_BOX(box_Z2_left), preamp_btn, FALSE, FALSE, 0);
    }
    preamp_btn_signal_id = g_signal_connect(preamp_btn, "toggled", G_CALLBACK(preamp_btn_toggle_cb), NULL);
    //-----------------------------------------------------------------------------------------------------------
    //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
    gtk_grid_attach(GTK_GRID(sliders), box_Z2_left, 0, 1, 1, 1);   // Spalte 0 Zeile 1
    //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
    //-----------------------------------------------------------------------------------------------------------
    // Hauptcontainer: horizontale Box für TX Pwr
    GtkWidget *box_Z2_middle = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);   // 3px Abstand zwischen Label & Slider
    gtk_widget_set_size_request(box_Z2_middle, box_middle_width, widget_height);
    gtk_box_set_spacing(GTK_BOX(box_Z2_middle), 5);
    //-----------------------------------------------------------------------------------------------------------
    if (device == DEVICE_HERMES_LITE2 && pa_enabled && !have_radioberry1
        && !have_radioberry2 && !have_radioberry3) {
      drive_label = gtk_label_new("TXPwr(W)");
    } else {
      drive_label = gtk_label_new("TXPwr(%)");
    }
    WEAKEN(drive_label);
    gtk_widget_set_name(drive_label, "boldlabel_border_blue");
    // Label breiter erzwingen
    gtk_widget_set_size_request(drive_label, 90, -1);
    gtk_widget_set_margin_top(drive_label, 0);
    gtk_widget_set_margin_bottom(drive_label, 0);
    gtk_widget_set_margin_end(drive_label, 0);    // rechter Rand (Ende)
    gtk_widget_set_margin_start(drive_label, 0);    // linker Rand (Anfang)
    gtk_widget_set_halign(drive_label, GTK_ALIGN_START);
    gtk_widget_set_valign(drive_label, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(box_Z2_middle), drive_label, FALSE, FALSE, 0);
    //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
    if (device == DEVICE_HERMES_LITE2 && pa_enabled && !have_radioberry1 && !have_radioberry2 && !have_radioberry3) {
      if (touch_ui) {
        drive_scale = gtk_spin_button_new_with_range(0.0, 5.0, 0.1);
        WEAKEN(drive_scale);
        gtk_widget_set_name(drive_scale, "front_spin_button");
        gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(drive_scale), TRUE);
        gtk_spin_button_set_snap_to_ticks(GTK_SPIN_BUTTON(drive_scale), TRUE);
        gtk_widget_set_margin_top(drive_scale, spin_abstand);
        gtk_widget_set_margin_bottom(drive_scale, spin_abstand);
        gtk_widget_set_margin_start(drive_scale, 0);
        gtk_widget_set_margin_end(drive_scale, 0);  // rechter Rand (Ende)
        gtk_widget_set_hexpand(drive_scale, FALSE);  // fülle Box nicht nach rechts
        gtk_widget_set_halign(drive_scale, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(box_Z2_middle), drive_scale, FALSE, FALSE, 0);
      } else {
        drive_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, 5.0, 0.1);
        WEAKEN(drive_scale);
        gtk_widget_set_margin_end(drive_scale, 0);  // rechter Rand (Ende)
        gtk_widget_set_hexpand(drive_scale, FALSE);  // fülle Box nicht nach rechts
        gtk_box_pack_start(GTK_BOX(box_Z2_middle), drive_scale, TRUE, TRUE, 0);
      }
      snprintf(txpwr_ttip_txt, sizeof(txpwr_ttip_txt), "Set TX Pwr in W ≙ %.0f %%", radio_get_drive());
      gtk_widget_set_tooltip_text(drive_scale, txpwr_ttip_txt);
    } else {
      if (touch_ui) {
        drive_scale = gtk_spin_button_new_with_range(0.0, drive_max, 1.00);
        WEAKEN(drive_scale);
        gtk_widget_set_name(drive_scale, "front_spin_button");
        gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(drive_scale), TRUE);
        gtk_spin_button_set_snap_to_ticks(GTK_SPIN_BUTTON(drive_scale), TRUE);
        gtk_widget_set_margin_top(drive_scale, spin_abstand);
        gtk_widget_set_margin_bottom(drive_scale, spin_abstand);
        gtk_widget_set_margin_start(drive_scale, 0);
        gtk_widget_set_margin_end(drive_scale, 0);  // rechter Rand (Ende)
        gtk_widget_set_hexpand(drive_scale, FALSE);  // fülle Box nicht nach rechts
        gtk_widget_set_halign(drive_scale, GTK_ALIGN_START);
        gtk_box_pack_start(GTK_BOX(box_Z2_middle), drive_scale, FALSE, FALSE, 0);
      } else {
        drive_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, drive_max, 1.00);
        WEAKEN(drive_scale);
        gtk_widget_set_margin_end(drive_scale, 0);  // rechter Rand (Ende)
        gtk_widget_set_hexpand(drive_scale, FALSE);  // fülle Box nicht nach rechts
        gtk_box_pack_start(GTK_BOX(box_Z2_middle), drive_scale, TRUE, TRUE, 0);
      }
      gtk_widget_set_tooltip_text(drive_scale, "TX Power: 0–100% transmitter drive. Actual RF output power is\n"
                                  "non-linear with this setting and depends on the radio, band,\n"
                                  "and your PA calibration in PA Menu.\n"
                                  "-> Refer to the power meter for your actual RF output power.\n\n"
                                  "100% ≙ your max. calibrated PA output in PA Menu.");
    }
    if (device == DEVICE_HERMES_LITE2 && pa_enabled && !have_radioberry1 && !have_radioberry2 && !have_radioberry3) {
      if (touch_ui) {
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(drive_scale), radio_get_drive() / 20);
      } else {
        gtk_range_set_increments(GTK_RANGE(drive_scale), 0.1, 0.1);
        gtk_range_set_value(GTK_RANGE(drive_scale), radio_get_drive() / 20);
      }
      if (!touch_ui) {
        for (float i = 0.0; i <= 5.0; i += 0.5) {
          gtk_scale_add_mark(GTK_SCALE(drive_scale), i, GTK_POS_TOP, NULL);
        }
      }
    } else {
      if (touch_ui) {
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(drive_scale), radio_get_drive());
      } else {
        gtk_range_set_increments(GTK_RANGE(drive_scale), 1.0, 1.0);
        gtk_range_set_value(GTK_RANGE(drive_scale), radio_get_drive());
        for (float i = 0.0; i <= 100.0; i += 25.0) {
          gtk_scale_add_mark(GTK_SCALE(drive_scale), i, GTK_POS_TOP, NULL);
        }
      }
    }
    drive_scale_signal_id = g_signal_connect(G_OBJECT(drive_scale), "value_changed", G_CALLBACK(drive_value_changed_cb),
      NULL);
    if (touch_ui) {
      band_menu_btn = gtk_button_new_with_label("Band");
      WEAKEN(band_menu_btn);
      gtk_widget_set_name(band_menu_btn, "medium_toggle_button");
      gtk_widget_set_tooltip_text(band_menu_btn, "Band selection active VFO");
      band_menu_label = gtk_bin_get_child(GTK_BIN(band_menu_btn));
      gtk_label_set_justify(GTK_LABEL(band_menu_label), GTK_JUSTIFY_CENTER);
      gtk_widget_set_size_request(band_menu_btn, 35, -1);
      gtk_widget_set_margin_top(band_menu_btn, 0);
      gtk_widget_set_margin_bottom(band_menu_btn, 0);
      gtk_widget_set_margin_start(band_menu_btn, 3);
      gtk_widget_set_margin_end(band_menu_btn, 0);
      gtk_widget_set_halign(band_menu_btn, GTK_ALIGN_END);
      gtk_widget_set_valign(band_menu_btn, GTK_ALIGN_CENTER);
      gtk_widget_set_hexpand(band_menu_btn, FALSE);
      gtk_box_pack_start(GTK_BOX(box_Z2_middle), band_menu_btn, TRUE, TRUE, 0);
      // g_signal_connect(G_OBJECT(band_menu_btn), "clicked", G_CALLBACK(band_step_btn_cb), GINT_TO_POINTER(-1));
      g_signal_connect(G_OBJECT(band_menu_btn), "clicked", G_CALLBACK(band_menu_btn_cb), NULL);
      //+++
      vfo_step_dwn_btn = gtk_button_new_with_label("▼");
      WEAKEN(vfo_step_dwn_btn);
      gtk_widget_set_name(vfo_step_dwn_btn, "medium_toggle_button");
      gtk_widget_set_tooltip_text(vfo_step_dwn_btn, "Step down active VFO");
      vfo_step_dwn_label = gtk_bin_get_child(GTK_BIN(vfo_step_dwn_btn));
      gtk_label_set_justify(GTK_LABEL(vfo_step_dwn_label), GTK_JUSTIFY_CENTER);
      gtk_widget_set_size_request(vfo_step_dwn_btn, 35, -1);
      gtk_widget_set_margin_top(vfo_step_dwn_btn, 0);
      gtk_widget_set_margin_bottom(vfo_step_dwn_btn, 0);
      gtk_widget_set_margin_start(vfo_step_dwn_btn, 3);
      gtk_widget_set_margin_end(vfo_step_dwn_btn, 0);
      gtk_widget_set_halign(vfo_step_dwn_btn, GTK_ALIGN_END);
      gtk_widget_set_valign(vfo_step_dwn_btn, GTK_ALIGN_CENTER);
      gtk_widget_set_hexpand(vfo_step_dwn_btn, FALSE);
      gtk_box_pack_start(GTK_BOX(box_Z2_middle), vfo_step_dwn_btn, TRUE, TRUE, 0);
      g_signal_connect(G_OBJECT(vfo_step_dwn_btn),
                       "clicked",
                       G_CALLBACK(vfo_step_size_btn_cb),
                       GINT_TO_POINTER(-1));
      //+++
      vfo_step_up_btn = gtk_button_new_with_label("▲");
      WEAKEN(vfo_step_up_btn);
      gtk_widget_set_name(vfo_step_up_btn, "medium_toggle_button");
      gtk_widget_set_tooltip_text(vfo_step_up_btn, "Step up active VFO");
      vfo_step_up_label = gtk_bin_get_child(GTK_BIN(vfo_step_up_btn));
      gtk_label_set_justify(GTK_LABEL(vfo_step_up_label), GTK_JUSTIFY_CENTER);
      gtk_widget_set_size_request(vfo_step_up_btn, 35, -1);
      gtk_widget_set_margin_top(vfo_step_up_btn, 0);
      gtk_widget_set_margin_bottom(vfo_step_up_btn, 0);
      gtk_widget_set_margin_start(vfo_step_up_btn, 3);
      gtk_widget_set_margin_end(vfo_step_up_btn, 0);
      gtk_widget_set_halign(vfo_step_up_btn, GTK_ALIGN_START);
      gtk_widget_set_valign(vfo_step_up_btn, GTK_ALIGN_CENTER);
      gtk_widget_set_hexpand(vfo_step_up_btn, FALSE);
      gtk_box_pack_start(GTK_BOX(box_Z2_middle), vfo_step_up_btn, TRUE, TRUE, 0);
      g_signal_connect(G_OBJECT(vfo_step_up_btn),
                       "clicked",
                       G_CALLBACK(vfo_step_size_btn_cb),
                       GINT_TO_POINTER(1));
      //+++
      mode_menu_btn = gtk_button_new_with_label("Mode");
      WEAKEN(mode_menu_btn);
      gtk_widget_set_name(mode_menu_btn, "medium_toggle_button");
      gtk_widget_set_tooltip_text(mode_menu_btn, "Mode selection active VFO");
      mode_menu_label = gtk_bin_get_child(GTK_BIN(mode_menu_btn));
      gtk_label_set_justify(GTK_LABEL(mode_menu_label), GTK_JUSTIFY_CENTER);
      gtk_widget_set_size_request(mode_menu_btn, 35, -1);
      gtk_widget_set_margin_top(mode_menu_btn, 0);
      gtk_widget_set_margin_bottom(mode_menu_btn, 0);
      gtk_widget_set_margin_start(mode_menu_btn, 3);
      gtk_widget_set_margin_end(mode_menu_btn, 0);
      gtk_widget_set_halign(mode_menu_btn, GTK_ALIGN_START);
      gtk_widget_set_valign(mode_menu_btn, GTK_ALIGN_CENTER);
      gtk_widget_set_hexpand(mode_menu_btn, FALSE);
      gtk_box_pack_start(GTK_BOX(box_Z2_middle), mode_menu_btn, TRUE, TRUE, 0);
      // g_signal_connect(G_OBJECT(mode_menu_btn), "clicked", G_CALLBACK(band_step_btn_cb), GINT_TO_POINTER(1));
      g_signal_connect(G_OBJECT(mode_menu_btn), "clicked", G_CALLBACK(mode_menu_btn_cb), NULL);
    }
    gtk_grid_attach(GTK_GRID(sliders), box_Z2_middle, 1, 1, 1, 1);   // Spalte 0 Zeile 1
  } else {
    mic_gain_btn = NULL;
    mic_gain_label = NULL;
    mic_gain_scale = NULL;
    drive_label = NULL;
    drive_scale = NULL;
    vfo_step_up_btn = NULL;
    vfo_step_up_label = NULL;
    vfo_step_dwn_btn = NULL;
    vfo_step_dwn_label = NULL;
    band_menu_btn = NULL;
    band_menu_label = NULL;
    mode_menu_btn = NULL;
    mode_menu_label = NULL;
  }
  //-----------------------------------------------------------------------------------------------------------
  // Hauptcontainer: horizontale Box für SQL
  GtkWidget *box_Z2_right = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);   // 3px Abstand zwischen Label & Slider
  gtk_widget_set_size_request(box_Z2_right, box_right_width, widget_height);
  gtk_box_set_spacing(GTK_BOX(box_Z2_right), 5);
  //-----------------------------------------------------------------------------------------------------------
  squelch_enable = gtk_toggle_button_new_with_label("SQL");
  WEAKEN(squelch_enable);
  gtk_widget_set_name(squelch_enable, "medium_toggle_button");
  gtk_widget_set_tooltip_text(squelch_enable, "Squelch ON / OFF");
  gtk_widget_set_size_request(squelch_enable, 90, -1);  // z.B. 100px
  gtk_widget_set_margin_top(squelch_enable, 0);
  gtk_widget_set_margin_bottom(squelch_enable, 0);
  gtk_widget_set_margin_end(squelch_enable, 0);    // rechter Rand (Ende)
  gtk_widget_set_margin_start(squelch_enable, 0);    // linker Rand (Anfang)
  gtk_widget_set_halign(squelch_enable, GTK_ALIGN_START);
  gtk_widget_set_valign(squelch_enable, GTK_ALIGN_CENTER);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(squelch_enable), active_receiver->squelch_enable);
  // begin label definition inside button
  squelch_label = gtk_bin_get_child(GTK_BIN(squelch_enable));
  // end label definition
  squelch_enable_signal_id = g_signal_connect(squelch_enable, "toggled", G_CALLBACK(squelch_enable_cb), NULL);
  // Widgets in Box packen
  gtk_box_pack_start(GTK_BOX(box_Z2_right), squelch_enable, FALSE, FALSE, 0);
  //-------------------------------------------------------------------------------------------
  if (touch_ui) {
    squelch_scale = gtk_spin_button_new_with_range(0.0, 100.0, 1.0);
    WEAKEN(squelch_scale);
    gtk_widget_set_name(squelch_scale, "front_spin_button");
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(squelch_scale), TRUE);
    gtk_spin_button_set_snap_to_ticks(GTK_SPIN_BUTTON(squelch_scale), TRUE);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(squelch_scale), active_receiver->squelch);
    gtk_widget_set_margin_top(squelch_scale, spin_abstand);
    gtk_widget_set_margin_bottom(squelch_scale, spin_abstand);
    gtk_widget_set_margin_start(squelch_scale, 0);
    gtk_widget_set_margin_end(squelch_scale, 0);
    gtk_widget_set_hexpand(squelch_scale, FALSE);
    gtk_widget_set_halign(squelch_scale, GTK_ALIGN_CENTER);
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z2_right), squelch_scale, TRUE, FALSE, 0);
  } else {
    squelch_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, 100.0, 1.0);
    WEAKEN(squelch_scale);
    gtk_widget_set_margin_end(squelch_scale, 0);  // rechter Rand (Ende)
    gtk_widget_set_size_request(squelch_scale, box_right_width * 2 / 6, -1);  // z.B. 100px
    gtk_widget_set_hexpand(squelch_scale, FALSE);  // fülle Box nicht nach rechts
    gtk_range_set_increments(GTK_RANGE(squelch_scale), 1.0, 1.0);
    gtk_range_set_value(GTK_RANGE(squelch_scale), active_receiver->squelch);
    for (int i = 0; i <= 100; i += 25) {
      gtk_scale_add_mark(GTK_SCALE(squelch_scale), i, GTK_POS_TOP, NULL);
    }
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z2_right), squelch_scale, TRUE, TRUE, 0);
  }
  gtk_widget_set_tooltip_text(squelch_scale, "Set Squelch Threshold");
  squelch_signal_id = g_signal_connect(G_OBJECT(squelch_scale), "value_changed", G_CALLBACK(squelch_value_changed_cb),
                                       NULL);
  //-------------------------------------------------------------------------------------------
  binaural_btn = gtk_toggle_button_new_with_label("BIN");
  WEAKEN(binaural_btn);
  gtk_widget_set_name(binaural_btn, "medium_toggle_button");
  // gtk_widget_set_name(binaural_btn, "front_toggle_button");
  gtk_widget_set_tooltip_text(binaural_btn, "Outputs I and Q on the Left and Right audio channels.\n\n"
                              "If Audio Output Device is Mono or NNR is active,\n"
                              "Binaural option is not available or switched off");
  if (active_receiver->local_audio_channels == 1) {
    active_receiver->binaural = 0;
  }
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(binaural_btn), active_receiver->binaural);
  gtk_widget_set_sensitive(binaural_btn, active_receiver->local_audio_channels > 1);
  // begin label definition inside button
  binaural_label = gtk_bin_get_child(GTK_BIN(binaural_btn));
  gtk_label_set_justify(GTK_LABEL(binaural_label), GTK_JUSTIFY_CENTER);
  // end label definition
  gtk_widget_set_size_request(binaural_btn, box_right_width / 6, -1);  // z.B. 100px
  gtk_widget_set_margin_top(binaural_btn, 0);
  gtk_widget_set_margin_bottom(binaural_btn, 0);
  gtk_widget_set_margin_end(binaural_btn, 0);    // rechter Rand (Ende)
  gtk_widget_set_margin_start(binaural_btn, 0);  // linker Rand (Anfang)
  gtk_widget_set_halign(binaural_btn, GTK_ALIGN_START);
  gtk_widget_set_valign(binaural_btn, GTK_ALIGN_CENTER);
  binaural_btn_signal_id = g_signal_connect(G_OBJECT(binaural_btn), "toggled", G_CALLBACK(binaural_toggle_cb), NULL);
  // Widgets in Box packen
  gtk_box_pack_start(GTK_BOX(box_Z2_right), binaural_btn, FALSE, FALSE, 0);
  //-------------------------------------------------------------------------------------------
  snb_btn = gtk_toggle_button_new_with_label("SNB");
  WEAKEN(snb_btn);
  // gtk_widget_set_name(snb_btn, "front_toggle_button");
  gtk_widget_set_name(snb_btn, "medium_toggle_button");
  gtk_widget_set_tooltip_text(snb_btn, "Spectral Noise Blanker");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(snb_btn), active_receiver->snb);
  // begin label definition inside button
  snb_label = gtk_bin_get_child(GTK_BIN(snb_btn));
  gtk_label_set_justify(GTK_LABEL(snb_label), GTK_JUSTIFY_CENTER);
  // end label definition
  gtk_widget_set_size_request(snb_btn, box_right_width / 6, -1);  // z.B. 100px
  gtk_widget_set_margin_top(snb_btn, 0);
  gtk_widget_set_margin_bottom(snb_btn, 0);
  gtk_widget_set_margin_end(snb_btn, 0);    // rechter Rand (Ende)
  gtk_widget_set_margin_start(snb_btn, 0);    // linker Rand (Anfang)
  gtk_widget_set_halign(snb_btn, GTK_ALIGN_START);
  gtk_widget_set_valign(snb_btn, GTK_ALIGN_CENTER);
  snb_btn_signal_id = g_signal_connect(G_OBJECT(snb_btn), "toggled", G_CALLBACK(snb_toggle_cb), NULL);
  // Widgets in Box packen
  gtk_box_pack_start(GTK_BOX(box_Z2_right), snb_btn, FALSE, FALSE, 0);
  //-------------------------------------------------------------------------------------------
  // Box ins Grid Spalte 3 Zeile 2
  gtk_grid_attach(GTK_GRID(sliders), box_Z2_right, 2, 1, 1, 1);   // Zeile 0 Spalte 2
  //++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
  if (can_transmit && display_sliders) {
    //-----------------------------------------------------------------------------------------------------------
    // Hauptcontainer: horizontale Box für TUNE DRV + MicPreAmp
    GtkWidget *box_Z3_left = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);   // 3px Abstand zwischen Label & Slider
    gtk_widget_set_size_request(box_Z3_left, box_left_width, widget_height);
    gtk_box_set_spacing(GTK_BOX(box_Z3_left), 5);
    //-----------------------------------------------------------------------------------------------------------
    // tune_drive_button
    tune_drive_btn = gtk_toggle_button_new_with_label("TUNE");
    WEAKEN(tune_drive_btn);
    gtk_widget_set_name(tune_drive_btn, "front_toggle_button");
    // gtk_widget_set_name(tune_drive_btn, "medium_toggle_button");
    if (!transmitter->tune_use_drive) {
      gtk_widget_set_tooltip_text(tune_drive_btn, "Start TUNE with adjusted TUNE Drive");
    } else if (transmitter->tune_use_drive) {
      gtk_widget_set_tooltip_text(tune_drive_btn, "TUNE Drive = TX PWR");
    }
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(tune_drive_btn), !(radio_get_tune()));
    // begin label definition inside button
    tune_drive_label = gtk_bin_get_child(GTK_BIN(tune_drive_btn));
    gtk_label_set_justify(GTK_LABEL(tune_drive_label), GTK_JUSTIFY_CENTER);
    // end label definition
    // Label breiter erzwingen
    gtk_widget_set_size_request(tune_drive_btn, 105, -1);  // z.B. 100px
    gtk_widget_set_margin_top(tune_drive_btn, 0);
    gtk_widget_set_margin_bottom(tune_drive_btn, 0);
    gtk_widget_set_margin_end(tune_drive_btn, 0);    // rechter Rand (Ende)
    gtk_widget_set_halign(tune_drive_btn, GTK_ALIGN_START);
    gtk_widget_set_valign(tune_drive_btn, GTK_ALIGN_CENTER);
    gtk_widget_add_events(tune_drive_btn, GDK_BUTTON_PRESS_MASK);
    tune_drive_btn_signal_id = g_signal_connect(G_OBJECT(tune_drive_btn),
      "button-press-event",
      G_CALLBACK(tune_drive_button_press_cb),
      NULL);
    gtk_box_pack_start(GTK_BOX(box_Z3_left), tune_drive_btn, FALSE, FALSE, 0);
    //-------------------------------------------------------------------------------------------
    // tune_drive_scale
    tune_drive_scale = gtk_spin_button_new_with_range(0, 100, transmitter->tune_drive_step);
    WEAKEN(tune_drive_scale);
    gtk_widget_set_name(tune_drive_scale, "front_spin_button");
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(tune_drive_scale), TRUE);
    gtk_spin_button_set_snap_to_ticks(GTK_SPIN_BUTTON(tune_drive_scale), TRUE);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(tune_drive_scale), transmitter->tune_drive);
    gtk_widget_set_tooltip_text(tune_drive_scale, "Set TUNE drive:\n"
                                "Set the TUNE transmitter drive as a percentage of maximum\n"
                                "RF output power.\n"
                                "Like TXPWR, actual RF output power in TUNE state\n"
                                "is non-linear with this setting.\n\n"
                                "-> Refer to the power meter for your actual RF output power.");
    gtk_widget_set_margin_top(tune_drive_scale, spin_abstand);
    gtk_widget_set_margin_bottom(tune_drive_scale, spin_abstand);
    gtk_widget_set_margin_start(tune_drive_scale, 3);
    gtk_widget_set_margin_end(tune_drive_scale, 0);  // rechter Rand (Ende)
    gtk_widget_set_hexpand(tune_drive_scale, FALSE);  // fülle Box nicht nach rechts
    tune_drive_scale_signal_id = g_signal_connect(G_OBJECT(tune_drive_scale), "value_changed",
      G_CALLBACK(tune_drive_changed_cb), NULL);
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z3_left), tune_drive_scale, FALSE, FALSE, 0);
    //-----------------------------------------------------------------------------------------------------------
    split_btn = gtk_toggle_button_new_with_label("VFO\nSplit");
    WEAKEN(split_btn);
    gtk_widget_set_name(split_btn, "medium_toggle_button");
    gtk_widget_set_tooltip_text(split_btn, "Enable split mode:\n\n"
                                "In split mode with a single receiver:\n"
                                "RX is on VFO A and TX is on VFO B.\n\n"
                                "In split mode with two receivers:\n"
                                "RX1 is for RX and RX2 is for TX.\n\n"
                                "Note: When split mode is activated, VFO B is set to VFO A once.");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(split_btn), split);
    // begin label definition inside button
    split_label = gtk_bin_get_child(GTK_BIN(split_btn));
    gtk_label_set_justify(GTK_LABEL(split_label), GTK_JUSTIFY_CENTER);
    // end label definition
    gtk_widget_set_size_request(split_btn, 55, -1);  // z.B. 100px
    gtk_widget_set_margin_top(split_btn, 0);
    gtk_widget_set_margin_bottom(split_btn, 0);
    gtk_widget_set_margin_start(split_btn, 3);
    gtk_widget_set_margin_end(split_btn, 0);
    gtk_widget_set_halign(split_btn, GTK_ALIGN_START);
    gtk_widget_set_valign(split_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(split_btn, FALSE);  // fülle Box nicht nach rechts
    split_btn_signal_id = g_signal_connect(split_btn, "toggled", G_CALLBACK(split_btn_toggle_cb), NULL);
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z3_left), split_btn, FALSE, FALSE, 0);
    //-----------------------------------------------------------------------------------------------------------
    swap_btn = gtk_button_new_with_label("VFO\nA←→B");
    WEAKEN(swap_btn);
    gtk_widget_set_name(swap_btn, "medium_toggle_button");
    gtk_widget_set_tooltip_text(swap_btn, "Swap VFO A←→B");
    // begin label definition inside button
    swap_label = gtk_bin_get_child(GTK_BIN(swap_btn));
    gtk_label_set_justify(GTK_LABEL(swap_label), GTK_JUSTIFY_CENTER);
    // end label definition
    gtk_widget_set_size_request(swap_btn, 55, -1);  // z.B. 100px
    gtk_widget_set_margin_top(swap_btn, 0);
    gtk_widget_set_margin_bottom(swap_btn, 0);
    gtk_widget_set_margin_start(swap_btn, 3);
    gtk_widget_set_margin_end(swap_btn, 0);
    gtk_widget_set_halign(swap_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(swap_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(swap_btn, FALSE);  // fülle Box nicht nach rechts
    g_signal_connect(swap_btn, "pressed", G_CALLBACK(swap_btn_pressed_cb), NULL);
    g_signal_connect(swap_btn, "released", G_CALLBACK(swap_btn_released_cb), NULL);
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z3_left), swap_btn, FALSE, FALSE, 0);
    //-----------------------------------------------------------------------------------------------------------
    equal_btn = gtk_button_new_with_label("VFO\nA=B");
    WEAKEN(equal_btn);
    gtk_widget_set_name(equal_btn, "medium_toggle_button");
    gtk_widget_set_tooltip_text(equal_btn, "Set VFO A = VFO B");
    // begin label definition inside button
    equal_label = gtk_bin_get_child(GTK_BIN(equal_btn));
    gtk_label_set_justify(GTK_LABEL(equal_label), GTK_JUSTIFY_CENTER);
    // end label definition
    gtk_widget_set_size_request(equal_btn, 55, -1);  // z.B. 100px
    gtk_widget_set_margin_top(equal_btn, 0);
    gtk_widget_set_margin_bottom(equal_btn, 0);
    gtk_widget_set_margin_start(equal_btn, 3);
    gtk_widget_set_margin_end(equal_btn, 5);
    gtk_widget_set_halign(equal_btn, GTK_ALIGN_END);
    gtk_widget_set_valign(equal_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(equal_btn, FALSE);  // fülle Box nicht nach rechts
    g_signal_connect(equal_btn, "pressed", G_CALLBACK(equal_btn_pressed_cb), NULL);
    g_signal_connect(equal_btn, "released", G_CALLBACK(equal_btn_released_cb), NULL);
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z3_left), equal_btn, FALSE, FALSE, 0);
    //-----------------------------------------------------------------------------------------------------------
    //+++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
    // In Grid einhängen → 1 Spalte, volle Kontrolle über Breite via Box
    gtk_grid_attach(GTK_GRID(sliders), box_Z3_left, 0, 2, 1, 1);
    //+++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++++
    //-------------------------------------------------------------------------------------------
    if (n_input_devices > 0) {
      //-----------------------------------------------------------------------------------------------------------
      // Hauptcontainer: horizontale Box für TUNE DRV + MicPreAmp
      GtkWidget *box_Z3_middle = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);   // 3px Abstand zwischen Label & Slider
      gtk_widget_set_size_request(box_Z3_middle, box_middle_width, widget_height);
      gtk_box_set_spacing(GTK_BOX(box_Z3_middle), 5);
      //-----------------------------------------------------------------------------------------------------------
      local_mic_button = gtk_toggle_button_new_with_label("Local\nMic");
      WEAKEN(local_mic_button);
      gtk_widget_set_name(local_mic_button, "front_toggle_button");
      gtk_widget_set_tooltip_text(local_mic_button,
                                  "Set use of local connected audio input device\n(e.g. local Mic) ON / OFF");
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(local_mic_button), transmitter->local_microphone);
      gtk_widget_set_size_request(local_mic_button, 90, -1);  // z.B. 100px
      gtk_widget_set_margin_top(local_mic_button, 0);
      gtk_widget_set_margin_bottom(local_mic_button, 0);
      gtk_widget_set_margin_start(local_mic_button, 0);
      gtk_widget_set_margin_end(local_mic_button, 0);
      gtk_widget_set_halign(local_mic_button, GTK_ALIGN_START);
      gtk_widget_set_valign(local_mic_button, GTK_ALIGN_CENTER);
      // begin label definition inside button
      local_mic_label = gtk_bin_get_child(GTK_BIN(local_mic_button));
      gtk_label_set_justify(GTK_LABEL(local_mic_label), GTK_JUSTIFY_CENTER);
      // end label definition
      // local_mic_toggle_signal_id = g_signal_connect(local_mic_button, "toggled", G_CALLBACK(local_mic_toggle_cb), NULL);
      local_mic_toggle_signal_id = g_signal_connect(local_mic_button, "toggled", G_CALLBACK(local_mic_toggle_cb),
        transmitter);
      //-------------------------------------------------------------------------------------------
      local_mic_input = gtk_combo_box_text_new();
      WEAKEN(local_mic_input);
      gtk_widget_set_name(local_mic_input, "boldlabel");
      gtk_widget_set_tooltip_text(local_mic_input, "Select local audio input device");
      gtk_widget_set_margin_top(local_mic_input, 5);
      gtk_widget_set_margin_bottom(local_mic_input, 5);
      gtk_widget_set_margin_start(local_mic_input, 3);
      gtk_widget_set_margin_end(local_mic_input, 3);  // rechter Rand (Ende)
      gtk_widget_set_hexpand(local_mic_input, FALSE);  // fülle Box nicht nach rechts
      for (int i = 0; i < n_input_devices; i++) {
#ifdef __APPLE__
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(local_mic_input), NULL, truncate_text_3p(input_devices[i].description,
          32));
#else
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(local_mic_input), NULL, truncate_text_3p(input_devices[i].description,
          28));
#endif
        if (strcmp(transmitter->microphone_name, input_devices[i].name) == 0) {
          gtk_combo_box_set_active(GTK_COMBO_BOX(local_mic_input), i);
        }
      }
      // If the combo box shows no device, take the first one
      // AND set the mic.name to that device name.
      // This situation occurs if the local microphone device in the props
      // file is no longer present
      if (gtk_combo_box_get_active(GTK_COMBO_BOX(local_mic_input))  < 0) {
        gtk_combo_box_set_active(GTK_COMBO_BOX(local_mic_input), 0);
        g_strlcpy(transmitter->microphone_name, input_devices[0].name, sizeof(transmitter->microphone_name));
      }
      gtk_widget_set_can_focus(local_mic_input, TRUE);
      gboolean flag = FALSE;
      local_mic_input_signal_id = g_signal_connect(local_mic_input, "changed", G_CALLBACK(local_input_changed_cb),
        GINT_TO_POINTER(flag));
      g_signal_connect(local_mic_input, "notify::popup-shown", G_CALLBACK(local_mic_input_popup_notify_cb), NULL);
      // Widgets in Box packen
      gtk_box_pack_start(GTK_BOX(box_Z3_middle), local_mic_button, FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(box_Z3_middle), local_mic_input, FALSE, FALSE, 0);
      // In Grid einhängen → 1 Spalte, volle Kontrolle über Breite via Box
      gtk_grid_attach(GTK_GRID(sliders), box_Z3_middle, 1, 2, 1, 1);   // Spalte 2 Zeile 3
    }
    //-----------------------------------------------------------------------------------------------------------
    // Hauptcontainer: horizontale Box
    GtkWidget *box_Z3_right = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);   // 3px Abstand zwischen Label & Slider
    gtk_widget_set_size_request(box_Z3_right, box_right_width, widget_height);
    gtk_box_set_spacing(GTK_BOX(box_Z3_right), 5);
    //-----------------------------------------------------------------------------------------------------------
    bbcompr_btn = gtk_toggle_button_new_with_label("Speech\nProc");
    WEAKEN(bbcompr_btn);
    gtk_widget_set_name(bbcompr_btn, "front_toggle_button");
    gtk_widget_set_tooltip_text(bbcompr_btn, "Speech Processor ON/OFF");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(bbcompr_btn), transmitter->compressor);
    // begin label definition inside button
    bbcompr_label = gtk_bin_get_child(GTK_BIN(bbcompr_btn));
    gtk_label_set_justify(GTK_LABEL(bbcompr_label), GTK_JUSTIFY_CENTER);
    // end label definition
    gtk_widget_set_size_request(bbcompr_btn, 90, -1);  // z.B. 100px
    gtk_widget_set_margin_top(bbcompr_btn, 0);
    gtk_widget_set_margin_bottom(bbcompr_btn, 0);
    gtk_widget_set_halign(bbcompr_btn, GTK_ALIGN_START);
    gtk_widget_set_valign(bbcompr_btn, GTK_ALIGN_CENTER);
    bbcompr_btn_signal_id = g_signal_connect(bbcompr_btn, "toggled", G_CALLBACK(bbcompr_btn_toggle_cb), NULL);
    //-------------------------------------------------------------------------------------------
    bbcompr_scale = gtk_spin_button_new_with_range(0.0, 20.0, 1.0);
    WEAKEN(bbcompr_scale);
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(bbcompr_scale), TRUE);
    gtk_widget_set_name(bbcompr_scale, "front_spin_button");
    gtk_spin_button_set_snap_to_ticks(GTK_SPIN_BUTTON(bbcompr_scale), TRUE);
    gtk_widget_set_tooltip_text(bbcompr_scale, "Speech Processor Gain in db");
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(bbcompr_scale), (double) transmitter->compressor_level);
    gtk_widget_set_margin_top(bbcompr_scale, 5);
    gtk_widget_set_margin_bottom(bbcompr_scale, 5);
    gtk_widget_set_margin_start(bbcompr_scale, 3);
    gtk_widget_set_margin_end(bbcompr_scale, 0);  // rechter Rand (Ende)
    gtk_widget_set_hexpand(bbcompr_scale, FALSE);  // fülle Box nicht nach rechts
    bbcompr_scale_signal_id = g_signal_connect(G_OBJECT(bbcompr_scale), "value_changed",
      G_CALLBACK(bbcompr_scale_changed_cb), NULL);
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z3_right), bbcompr_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box_Z3_right), bbcompr_scale, FALSE, FALSE, 0);
    //-------------------------------------------------------------------------------------------
    lev_btn = gtk_toggle_button_new_with_label("Mic\nLeveler");
    WEAKEN(lev_btn);
    gtk_widget_set_name(lev_btn, "front_toggle_button");
    gtk_widget_set_tooltip_text(lev_btn, "Mic Leveler ON/OFF");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(lev_btn), transmitter->lev_enable);
    // begin label definition inside button
    lev_label = gtk_bin_get_child(GTK_BIN(lev_btn));
    gtk_label_set_justify(GTK_LABEL(lev_label), GTK_JUSTIFY_CENTER);
    // end label definition
    gtk_widget_set_size_request(lev_btn, 55, -1);  // z.B. 100px
    gtk_widget_set_margin_top(lev_btn, 0);
    gtk_widget_set_margin_bottom(lev_btn, 0);
    gtk_widget_set_margin_start(lev_btn, 0);
    gtk_widget_set_halign(lev_btn, GTK_ALIGN_START);
    gtk_widget_set_valign(lev_btn, GTK_ALIGN_CENTER);
    lev_btn_signal_id = g_signal_connect(lev_btn, "toggled", G_CALLBACK(lev_btn_toggle_cb), NULL);
    //-------------------------------------------------------------------------------------------
    lev_scale = gtk_spin_button_new_with_range(0.0, 20.0, 1.0);
    WEAKEN(lev_scale);
    gtk_widget_set_name(lev_scale, "front_spin_button");
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(lev_scale), TRUE);
    gtk_spin_button_set_snap_to_ticks(GTK_SPIN_BUTTON(lev_scale), TRUE);
    gtk_widget_set_tooltip_text(lev_scale, "Leveler Gain in db");
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(lev_scale), (double) transmitter->lev_gain);
    gtk_widget_set_margin_top(lev_scale, 5);
    gtk_widget_set_margin_bottom(lev_scale, 5);
    gtk_widget_set_margin_start(lev_scale, 3);
    gtk_widget_set_margin_end(lev_scale, 0);  // rechter Rand (Ende)
    gtk_widget_set_hexpand(lev_scale, FALSE);  // fülle Box nicht nach rechts
    lev_scale_signal_id = g_signal_connect(G_OBJECT(lev_scale), "value_changed", G_CALLBACK(lev_scale_changed_cb), NULL);
    // Widgets in Box packen
    gtk_box_pack_start(GTK_BOX(box_Z3_right), lev_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box_Z3_right), lev_scale, FALSE, FALSE, 0);
    // In Grid einhängen → 1 Spalte, volle Kontrolle über Breite via Box
    gtk_grid_attach(GTK_GRID(sliders), box_Z3_right, 2, 2, 1, 1);
    // sanity check, if DIGIMODE selected set PreAmp, SNB, BBCOMPR and LEV inactive
    if (selected_mode == modeDIGL || selected_mode == modeDIGU) {
      gtk_widget_set_sensitive(preamp_btn, FALSE);
      gtk_widget_set_sensitive(bbcompr_scale, FALSE);
      gtk_widget_set_sensitive(bbcompr_btn, FALSE);
      gtk_widget_set_sensitive(lev_scale, FALSE);
      gtk_widget_set_sensitive(lev_btn, FALSE);
      // gtk_widget_set_sensitive(snb_btn, FALSE);
      gtk_widget_queue_draw(sliders);
    }
  } else {
    tune_drive_label = NULL;
    tune_drive_btn = NULL;
    tune_drive_scale = NULL;
    split_btn = NULL;
    split_label = NULL;
    swap_btn = NULL;
    swap_label = NULL;
    equal_btn = NULL;
    equal_label = NULL;
    local_mic_label = NULL;
    local_mic_button = NULL;
    local_mic_input = NULL;
    bbcompr_label = NULL;
    bbcompr_btn = NULL;
    bbcompr_scale = NULL;
    lev_label = NULL;
    lev_btn = NULL;
    lev_scale = NULL;
  }
  gtk_widget_show_all(sliders);
  return sliders;
}
