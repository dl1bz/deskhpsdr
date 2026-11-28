/* Copyright (C)
* 2020 - John Melton, G0ORX/N6LYT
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
#include <glib.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#include "appearance.h"
#include "main.h"
#include "receiver.h"
#include "radio.h"
#include "vfo.h"
#include "band.h"
#include "sliders.h"
#include "zoompan.h"
#include "actions.h"
#include "ext.h"
#include "message.h"
#include "toolset.h"
#include "rx_panadapter.h"
#include "waterfall.h"

static int width;
static int height;

static GtkWidget *zoompan;
static GtkWidget *zoom_btn;
static GtkWidget *zoom_label;
static gulong zoom_btn_signal_id;
static GtkWidget *zoom_scale;
static gulong zoom_signal_id;
static GtkWidget *pan_label;
static GtkWidget *pan_scale;
static gulong pan_signal_id;
static GtkWidget *rx_ant_combo;
static GtkWidget *tx_ant_combo;
static gulong rx_ant_combo_signal_id;
static gulong tx_ant_combo_signal_id;
static GMutex pan_zoom_mutex;
static GtkWidget *peak_btn;
static GtkWidget *peak_label;
static gulong peak_btn_signal_id;
static GtkWidget *wf3d_btn;
static GtkWidget *wf3d_label;
static gulong wf3d_btn_signal_id;
static GMutex zoom_mutex;




static void zoompan_set_combo_active(GtkWidget *combo, int value, int max_value) {
  gulong signal_id = 0;
  if (combo == NULL) {
    return;
  }
  if (value < 0 || value > max_value) {
    value = 0;
  }
  if (combo == rx_ant_combo) {
    signal_id = rx_ant_combo_signal_id;
  } else if (combo == tx_ant_combo) {
    signal_id = tx_ant_combo_signal_id;
  }
  if (signal_id != 0) {
    g_signal_handler_block(G_OBJECT(combo), signal_id);
  }
  gtk_combo_box_set_active(GTK_COMBO_BOX(combo), value);
  if (signal_id != 0) {
    g_signal_handler_unblock(G_OBJECT(combo), signal_id);
  }
}

static BAND *zoompan_get_active_band(void) {
  if (active_receiver == NULL) {
    return NULL;
  }
  int b = vfo[active_receiver->id].band;
  if (b < 0 || b >= BANDS + XVTRS) {
    return NULL;
  }
  return band_get_band(b);
}

static gboolean zoompan_has_ant_controls(void) {
  /*
   * The quick antenna selectors mirror the band antenna settings. These are
   * not limited to protocol 2: Hermes-Lite 2 can use selectable antenna inputs
   * with the original protocol as well.
   */
  return protocol == NEW_PROTOCOL || (protocol == ORIGINAL_PROTOCOL && device == DEVICE_HERMES_LITE2);
}

static void rx_ant_changed_cb(GtkComboBox *combo, gpointer data) {
  (void)data;
  if (!zoompan_has_ant_controls() || hermes_mode == HERMES_MODE_BRICK) {
    zoompan_set_combo_active(rx_ant_combo, 0, 0);
    return;
  }
  BAND *band = zoompan_get_active_band();
  if (band == NULL) {
    zoompan_set_combo_active(rx_ant_combo, 0, 5);
    return;
  }
  int ant = gtk_combo_box_get_active(combo);
  if (ant < 0 || ant > 5) {
    ant = 0;
  }
  if (band->alexRxAntenna != ant) {
    band->alexRxAntenna = ant;
    radio_set_alex_antennas();
  }
  update_zoompan_ant_labels();
}

static void tx_ant_changed_cb(GtkComboBox *combo, gpointer data) {
  (void)data;
  if (!zoompan_has_ant_controls() || hermes_mode == HERMES_MODE_BRICK) {
    zoompan_set_combo_active(tx_ant_combo, 0, 0);
    return;
  }
  BAND *band = zoompan_get_active_band();
  if (band == NULL) {
    zoompan_set_combo_active(tx_ant_combo, 0, 2);
    return;
  }
  int ant = gtk_combo_box_get_active(combo);
  if (ant < 0 || ant > 2) {
    ant = 0;
  }
  if (band->alexTxAntenna != ant) {
    band->alexTxAntenna = ant;
    radio_set_alex_antennas();
  }
  update_zoompan_ant_labels();
}

void update_zoompan_ant_labels(void) {
  if (!zoompan_has_ant_controls() || !display_zoompan || active_receiver == NULL || rx_ant_combo == NULL ||
      tx_ant_combo == NULL) {
    return;
  }
  int rx_max = (hermes_mode == HERMES_MODE_BRICK) ? 0 : 5;
  int tx_max = (hermes_mode == HERMES_MODE_BRICK) ? 0 : 2;
  BAND *band = zoompan_get_active_band();
  if (band == NULL) {
    zoompan_set_combo_active(rx_ant_combo, 0, rx_max);
    zoompan_set_combo_active(tx_ant_combo, 0, tx_max);
    return;
  }
  int rx_ant = band->alexRxAntenna;
  int tx_ant = band->alexTxAntenna;
  if (hermes_mode == HERMES_MODE_BRICK) {
    rx_ant = 0;
    tx_ant = 0;
  } else {
    if (rx_ant < 0 || rx_ant > rx_max) {
      rx_ant = 0;
    }
    if (tx_ant < 0 || tx_ant > tx_max) {
      tx_ant = 0;
    }
  }
  zoompan_set_combo_active(rx_ant_combo, rx_ant, rx_max);
  zoompan_set_combo_active(tx_ant_combo, tx_ant, tx_max);
}

int update_zoompan_ant_labels_idle(void *data) {
  (void)data;
  update_zoompan_ant_labels();
  return 0; // G_SOURCE_REMOVE
}

int zoompan_active_receiver_changed(void *data) {
  if (display_zoompan) {
    g_mutex_lock(&pan_zoom_mutex);
    g_signal_handler_block(G_OBJECT(zoom_scale), zoom_signal_id);
    g_signal_handler_block(G_OBJECT(pan_scale), pan_signal_id);
    gtk_range_set_value(GTK_RANGE(zoom_scale), active_receiver->zoom);
    gtk_range_set_range(GTK_RANGE(pan_scale), 0.0,
                        (double)(active_receiver->zoom == 1 ? active_receiver->pixels : active_receiver->pixels - active_receiver->width));
    gtk_range_set_value(GTK_RANGE(pan_scale), active_receiver->pan);
    if (active_receiver->zoom == 1) {
      gtk_widget_set_sensitive(pan_scale, FALSE);
    }
    g_signal_handler_unblock(G_OBJECT(pan_scale), pan_signal_id);
    g_signal_handler_unblock(G_OBJECT(zoom_scale), zoom_signal_id);
    update_zoompan_ant_labels();
    g_mutex_unlock(&pan_zoom_mutex);
  }
  return FALSE;
}

static void zoom_value_changed_cb(GtkWidget *widget, gpointer data) {
  //t_print("zoom_value_changed_cb\n");
  g_mutex_lock(&pan_zoom_mutex);
  g_mutex_lock(&active_receiver->display_mutex);
  active_receiver->zoom = (int)(gtk_range_get_value(GTK_RANGE(zoom_scale)) + 0.5);
  rx_update_zoom_locked(active_receiver);
  g_signal_handler_block(G_OBJECT(pan_scale), pan_signal_id);
  gtk_range_set_range(GTK_RANGE(pan_scale), 0.0,
                      (double)(active_receiver->zoom == 1 ? active_receiver->pixels : active_receiver->pixels - active_receiver->width));
  gtk_range_set_value(GTK_RANGE(pan_scale), active_receiver->pan);
  g_signal_handler_unblock(G_OBJECT(pan_scale), pan_signal_id);
  if (active_receiver->zoom == 1) {
    gtk_widget_set_sensitive(pan_scale, FALSE);
  } else {
    gtk_widget_set_sensitive(pan_scale, TRUE);
  }
  g_mutex_unlock(&active_receiver->display_mutex);
  g_mutex_unlock(&pan_zoom_mutex);
  g_idle_add(ext_vfo_update, NULL);
}

void set_zoom(int rx, double value) {
  //t_print("set_zoom: %f\n",value);
  if (rx >= receivers) { return; }
  int ival = (int) value;
  if (ival > MAX_ZOOM) { ival = MAX_ZOOM; }
  if (ival < 1) { ival = 1; }
  g_mutex_lock(&receiver[rx]->display_mutex);
  receiver[rx]->zoom = ival;
  rx_update_zoom_locked(receiver[rx]);
  g_mutex_unlock(&receiver[rx]->display_mutex);
  if (display_zoompan && active_receiver->id == rx) {
    gtk_range_set_value(GTK_RANGE(zoom_scale), receiver[rx]->zoom);
  } else {
    char title[64];
    snprintf(title, 64, "Zoom RX%d", rx + 1);
    show_popup_slider(ZOOM, rx, 1.0, MAX_ZOOM, 1.0, receiver[rx]->zoom, title);
  }
  g_idle_add(ext_vfo_update, NULL);
}

void remote_set_zoom(int rx, double value) {
  //t_print("remote_set_zoom: rx=%d zoom=%f\n",rx,value);
  g_mutex_lock(&pan_zoom_mutex);
  g_signal_handler_block(G_OBJECT(zoom_scale), zoom_signal_id);
  g_signal_handler_block(G_OBJECT(pan_scale), pan_signal_id);
  set_zoom(rx, value);
  g_signal_handler_unblock(G_OBJECT(pan_scale), pan_signal_id);
  g_signal_handler_unblock(G_OBJECT(zoom_scale), zoom_signal_id);
  g_mutex_unlock(&pan_zoom_mutex);
  //t_print("remote_set_zoom: EXIT\n");
}

static void peak_toggle_cb(GtkWidget *widget, gpointer data) {
  int *value = (int *) data;
  if (active_receiver) {
    rx_panadapter_peak_hold_clear(active_receiver);
  }
  *value = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
}

static void wf3d_toggle_cb(GtkWidget *widget, gpointer data) {
  int value = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  gtk_label_set_text(GTK_LABEL(wf3d_label), value ? "3D WF" : "2D WF");
  for (int i = 0; i < RECEIVERS; i++) {
    if (receiver[i] != NULL) {
      receiver[i]->display_3d = value;
      waterfall_3d_clear(receiver[i]);
    }
  }
}

void update_wf3d_btn(void) {
  if (!display_zoompan || wf3d_btn == NULL || receiver[0] == NULL) {
    return;
  }
  int value = receiver[0]->display_3d;
  if (wf3d_btn_signal_id != 0) {
    g_signal_handler_block(wf3d_btn, wf3d_btn_signal_id);
  }
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(wf3d_btn), value);
  if (wf3d_label != NULL) {
    gtk_label_set_text(GTK_LABEL(wf3d_label), value ? "3D WF" : "2D WF");
  }
  if (wf3d_btn_signal_id != 0) {
    g_signal_handler_unblock(wf3d_btn, wf3d_btn_signal_id);
  }
}

static void zoom_toggle_cb(GtkWidget *widget, gpointer data) {
  int *value = (int *) data;
  g_mutex_lock(&zoom_mutex);
  *value = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  g_mutex_unlock(&zoom_mutex);
}

void update_peak_btn(void) {
  if (display_zoompan) {
    g_signal_handler_block(G_OBJECT(peak_btn), peak_btn_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(peak_btn), pan_peak_hold_enabled);
    g_signal_handler_unblock(G_OBJECT(peak_btn), peak_btn_signal_id);
  }
}

void update_zoom_btn(void) {
  if (display_zoompan) {
    g_signal_handler_block(G_OBJECT(zoom_btn), zoom_btn_signal_id);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(zoom_btn), save_zoom_state);
    g_signal_handler_unblock(G_OBJECT(zoom_btn), zoom_btn_signal_id);
  }
}

static void pan_value_changed_cb(GtkWidget *widget, gpointer data) {
  //t_print("pan_value_changed_cb\n");
  g_mutex_lock(&pan_zoom_mutex);
  if (active_receiver->zoom > 1) {
    active_receiver->pan = (int)(gtk_range_get_value(GTK_RANGE(pan_scale)) + 0.5);
  }
  g_mutex_unlock(&pan_zoom_mutex);
}

static void set_pan_internal(int rx, double value, gboolean popup) {
  //t_print("set_pan: value=%f\n",value);
  if (rx >= receivers) { return; }
  if (receiver[rx]->zoom == 1) {
    receiver[rx]->pan = 0;
    return;
  }
  int ival = (int) value;
  if (ival < 0) { ival = 0; }
  if (ival > (receiver[rx]->pixels - receiver[rx]->width)) { ival = receiver[rx]->pixels - receiver[rx]->width; }
  receiver[rx]->pan = ival;
  if (display_zoompan && rx == active_receiver->id) {
    gtk_range_set_value(GTK_RANGE(pan_scale), receiver[rx]->pan);
  } else if (popup) {
    char title[64];
    snprintf(title, 64, "Pan RX%d", rx + 1);
    show_popup_slider(PAN, rx, 0.0, receiver[rx]->pixels - receiver[rx]->width, 1.00, receiver[rx]->pan, title);
  }
}

void set_pan(int rx, double value) {
  set_pan_internal(rx, value, TRUE);
}

void set_pan_automatic(int rx, double value) {
  set_pan_internal(rx, value, FALSE);
}

void remote_set_pan(int rx, double value) {
  //t_print("remote_set_pan: rx=%d pan=%f\n",rx,value);
  if (rx >= receivers) { return; }
  g_mutex_lock(&pan_zoom_mutex);
  g_signal_handler_block(G_OBJECT(pan_scale), pan_signal_id);
  gtk_range_set_range(GTK_RANGE(pan_scale), 0.0,
                      (double)(receiver[rx]->zoom == 1 ? receiver[rx]->pixels : receiver[rx]->pixels - receiver[rx]->width));
  set_pan(rx, value);
  g_signal_handler_unblock(G_OBJECT(pan_scale), pan_signal_id);
  g_mutex_unlock(&pan_zoom_mutex);
  //t_print("remote_set_pan: EXIT\n");
}

GtkWidget *zoompan_init(int my_width, int my_height) {
  if (zoompan) {
    g_clear_pointer(&zoompan, gtk_widget_destroy);
  }
  // width = my_width - 50;
  width = my_width;
  height = my_height;
  ui_print("%s: width=%d height=%d\n", __func__, width, height);
  int widget_height = 0;
  widget_height = height;
  // int zoombox_width = (int)floor(width / 2.95); // Breite zoom_box
  int zoombox_width = (int) floor(width / 3);  // Breite zoom_box
  // int panbox_width = width / 2.68; // Breite pan_box
  int panbox_width = width - zoombox_width; // Breite pan_box: Gesamtbreite - Breite zoom_box
  ui_print("%s: zoombox_width=%d panbox_width=%d summe=%d\n", __func__, zoombox_width, panbox_width,
           zoombox_width + panbox_width);
  zoompan = gtk_grid_new();
  WEAKEN(zoompan);
  gtk_widget_set_size_request(zoompan, width, height);
  gtk_grid_set_row_homogeneous(GTK_GRID(zoompan), FALSE);
  gtk_grid_set_column_homogeneous(GTK_GRID(zoompan), FALSE);
  gtk_widget_set_margin_top(zoompan, 0);     // Abstand oben
  gtk_widget_set_margin_bottom(zoompan, 0);  // Abstand unten
  gtk_widget_set_margin_start(zoompan, 3);  // Abstand am Anfang
  gtk_widget_set_margin_end(zoompan, 3);     // Abstand am Ende
  //-----------------------------------------------------------------------------------------------------------
  // Hauptcontainer: horizontale Box für Zoom
  GtkWidget *zoom_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);   // 5px Abstand zwischen Label & Slider
  gtk_widget_set_size_request(zoom_box, zoombox_width, widget_height);
  //-----------------------------------------------------------------------------------------------------------
  zoom_btn = gtk_toggle_button_new_with_label("Zoom");
  WEAKEN(zoom_btn);
  gtk_widget_set_name(zoom_btn, "medium_toggle_button");
  // gtk_widget_set_name(zoom_btn, "front_toggle_button");
  gtk_widget_set_tooltip_text(zoom_btn, "Enabled:  Save the current zoom level for next app start\n"
                              "Disabled: Start the app always with zoom level = 1");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(zoom_btn), save_zoom_state);
  // begin label definition inside button
  zoom_label = gtk_bin_get_child(GTK_BIN(zoom_btn));
  gtk_label_set_justify(GTK_LABEL(zoom_label), GTK_JUSTIFY_CENTER);
  // end label definition
  gtk_widget_set_size_request(zoom_btn, 105, -1);  // z.B. 100px
  gtk_widget_set_margin_top(zoom_btn, 5);
  gtk_widget_set_margin_bottom(zoom_btn, 5);
  gtk_widget_set_margin_end(zoom_btn, 5);    // rechter Rand (Ende)
  gtk_widget_set_margin_start(zoom_btn, 0);    // linker Rand (Anfang)
  gtk_widget_set_halign(zoom_btn, GTK_ALIGN_START);
  gtk_widget_set_valign(zoom_btn, GTK_ALIGN_CENTER);
  zoom_btn_signal_id = g_signal_connect(zoom_btn, "toggled", G_CALLBACK(zoom_toggle_cb), &save_zoom_state);
  //-----------------------------------------------------------------------------------------------------------
  zoom_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 1.0, MAX_ZOOM, 1.00);
  WEAKEN(zoom_scale);
  gtk_widget_set_tooltip_text(zoom_scale, "Zoom into the Panadapter");
  gtk_widget_set_margin_end(zoom_scale, 0);  // rechter Rand (Ende)
  gtk_range_set_increments(GTK_RANGE(zoom_scale), 1.0, 1.0);
  gtk_widget_set_hexpand(zoom_scale, FALSE);  // fülle Box nicht nach rechts
  gtk_range_set_value(GTK_RANGE(zoom_scale), active_receiver->zoom);
  for (float i = 1.0; i <= 16.0; i += 1.0) {
    gtk_scale_add_mark(GTK_SCALE(zoom_scale), i, GTK_POS_TOP, NULL);
  }
  zoom_signal_id = g_signal_connect(G_OBJECT(zoom_scale), "value_changed", G_CALLBACK(zoom_value_changed_cb), NULL);
  // Widgets in Box packen
  gtk_box_pack_start(GTK_BOX(zoom_box), zoom_btn, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(zoom_box), zoom_scale, TRUE, TRUE, 0);
  // In Grid einhängen → 1 Spalte, volle Kontrolle über Breite via Box
  gtk_grid_attach(GTK_GRID(zoompan), zoom_box, /* column */ 0, /* row */ 0, /* width */ 1, /* height */ 1);
  gtk_widget_show_all(zoompan);
  //-----------------------------------------------------------------------------------------------------------
  // Hauptcontainer: horizontale Box für Pan
  GtkWidget *pan_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);   // 5px Abstand zwischen Label & Slider
  gtk_widget_set_size_request(pan_box, panbox_width, widget_height);
  //-------------------------------------------------------------------------------------------
  peak_btn = gtk_toggle_button_new_with_label("PEAKS");
  WEAKEN(peak_btn);
  gtk_widget_set_name(peak_btn, "medium_toggle_button");
  // gtk_widget_set_name(binaural_btn, "front_toggle_button");
  gtk_widget_set_tooltip_text(peak_btn, "Toggle Peak & Hold in RX Panadapter");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(peak_btn), pan_peak_hold_enabled);
  // begin label definition inside button
  peak_label = gtk_bin_get_child(GTK_BIN(peak_btn));
  gtk_label_set_justify(GTK_LABEL(peak_label), GTK_JUSTIFY_CENTER);
  // end label definition
  gtk_widget_set_size_request(peak_btn, 90, -1);  // z.B. 100px
  gtk_widget_set_margin_top(peak_btn, 5);
  gtk_widget_set_margin_bottom(peak_btn, 5);
  gtk_widget_set_margin_end(peak_btn, 5);    // rechter Rand (Ende)
  gtk_widget_set_margin_start(peak_btn, 0);    // linker Rand (Anfang)
  gtk_widget_set_halign(peak_btn, GTK_ALIGN_START);
  gtk_widget_set_valign(peak_btn, GTK_ALIGN_CENTER);
  peak_btn_signal_id = g_signal_connect(peak_btn, "toggled", G_CALLBACK(peak_toggle_cb), &pan_peak_hold_enabled);
  //-------------------------------------------------------------------------------------------
  pan_label = gtk_label_new("<- Pan ->");
  WEAKEN(pan_label);
  gtk_widget_set_name(pan_label, "boldlabel_border_blue");
  gtk_widget_set_tooltip_text(pan_label, "Move the spectrum left or right\nif Zoom level > 1");
  // Label breiter erzwingen
  gtk_widget_set_size_request(pan_label, 60, -1);
  gtk_widget_set_margin_top(pan_label, 5);
  gtk_widget_set_margin_bottom(pan_label, 5);
  gtk_widget_set_margin_start(pan_label, 5);    // linker Rand (Anfang)
  gtk_widget_set_margin_end(pan_label, 0);  // rechter Rand (Ende)
  gtk_widget_set_halign(pan_label, GTK_ALIGN_START);
  gtk_widget_set_valign(pan_label, GTK_ALIGN_CENTER);
  //-----------------------------------------------------------------------------------------------------------
  pan_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0,
                                       active_receiver->zoom == 1 ? active_receiver->width : active_receiver->width * (active_receiver->zoom - 1), 1.0);
  WEAKEN(pan_scale);
  gtk_widget_set_tooltip_text(pan_scale, "Move the spectrum left or right\nif Zoom level > 1");
  gtk_widget_set_margin_end(pan_scale, 5);  // rechter Rand (Ende)
  gtk_widget_set_hexpand(pan_scale, TRUE);
  gtk_widget_set_halign(pan_scale, GTK_ALIGN_FILL);
  gtk_scale_set_draw_value(GTK_SCALE(pan_scale), FALSE);
  gtk_range_set_increments(GTK_RANGE(pan_scale), 10.0, 10.0);
  gtk_range_set_value(GTK_RANGE(pan_scale), active_receiver->pan);
  pan_signal_id = g_signal_connect(G_OBJECT(pan_scale), "value_changed", G_CALLBACK(pan_value_changed_cb), NULL);
  if (active_receiver->zoom == 1) {
    gtk_widget_set_sensitive(pan_scale, FALSE);
  }
  //-----------------------------------------------------------------------------------------------------------
  int wf3d_active = receiver[0] != NULL ? receiver[0]->display_3d : 0;
  wf3d_btn = gtk_toggle_button_new_with_label(wf3d_active ? "3D WF" : "2D WF");
  WEAKEN(wf3d_btn);
  gtk_widget_set_name(wf3d_btn, "medium_toggle_button");
  gtk_widget_set_tooltip_text(wf3d_btn, "Toggle 2D ↔ 3D Waterfall History\n\n"
                              "3D Waterfall History increases CPU usage by approximately 10%.\n"
                              "If your system does not provide sufficient performance,\n"
                              "you will have to DISABLE this feature!");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(wf3d_btn), wf3d_active);
  wf3d_label = gtk_bin_get_child(GTK_BIN(wf3d_btn));
  gtk_label_set_justify(GTK_LABEL(wf3d_label), GTK_JUSTIFY_CENTER);
  gtk_widget_set_size_request(wf3d_btn, 70, -1);
  gtk_widget_set_margin_top(wf3d_btn, 5);
  gtk_widget_set_margin_bottom(wf3d_btn, 5);
  gtk_widget_set_margin_start(wf3d_btn, 5);
  gtk_widget_set_halign(wf3d_btn, GTK_ALIGN_START);
  gtk_widget_set_valign(wf3d_btn, GTK_ALIGN_CENTER);
  wf3d_btn_signal_id = g_signal_connect(wf3d_btn, "toggled", G_CALLBACK(wf3d_toggle_cb), NULL);
  //-----------------------------------------------------------------------------------------------------------
  if (zoompan_has_ant_controls()) {
    rx_ant_combo = gtk_combo_box_text_new();
    WEAKEN(rx_ant_combo);
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(rx_ant_combo), "RX Ant1");
    if (hermes_mode != HERMES_MODE_BRICK) {
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(rx_ant_combo), "RX Ant2");
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(rx_ant_combo), "RX Ant3");
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(rx_ant_combo), "RX Ext1");
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(rx_ant_combo), "RX Ext2");
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(rx_ant_combo), "RX Xvtr");
    }
    gtk_widget_set_tooltip_text(rx_ant_combo, "RX antenna for the current band");
    gtk_widget_set_size_request(rx_ant_combo, 82, -1);
    gtk_widget_set_margin_top(rx_ant_combo, 5);
    gtk_widget_set_margin_bottom(rx_ant_combo, 5);
    gtk_widget_set_halign(rx_ant_combo, GTK_ALIGN_START);
    gtk_widget_set_valign(rx_ant_combo, GTK_ALIGN_CENTER);
    rx_ant_combo_signal_id = g_signal_connect(G_OBJECT(rx_ant_combo), "changed", G_CALLBACK(rx_ant_changed_cb), NULL);
    //-----------------------------------------------------------------------------------------------------------
    tx_ant_combo = gtk_combo_box_text_new();
    WEAKEN(tx_ant_combo);
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(tx_ant_combo), "TX Ant1");
    if (hermes_mode != HERMES_MODE_BRICK) {
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(tx_ant_combo), "TX Ant2");
      gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(tx_ant_combo), "TX Ant3");
    }
    gtk_widget_set_tooltip_text(tx_ant_combo, "TX antenna for the current band");
    gtk_widget_set_size_request(tx_ant_combo, 82, -1);
    gtk_widget_set_margin_top(tx_ant_combo, 5);
    gtk_widget_set_margin_bottom(tx_ant_combo, 5);
    gtk_widget_set_halign(tx_ant_combo, GTK_ALIGN_START);
    gtk_widget_set_valign(tx_ant_combo, GTK_ALIGN_CENTER);
    tx_ant_combo_signal_id = g_signal_connect(G_OBJECT(tx_ant_combo), "changed", G_CALLBACK(tx_ant_changed_cb), NULL);
    update_zoompan_ant_labels();
  }
  // Widgets in Box packen
  gtk_box_pack_start(GTK_BOX(pan_box), peak_btn, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(pan_box), pan_label, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(pan_box), pan_scale, TRUE, TRUE, 0);
  if (zoompan_has_ant_controls()) {
    gtk_box_pack_start(GTK_BOX(pan_box), rx_ant_combo, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(pan_box), tx_ant_combo, FALSE, FALSE, 0);
  }
  gtk_box_pack_start(GTK_BOX(pan_box), wf3d_btn, FALSE, FALSE, 0);
  // In Grid einhängen → 1 Spalte, volle Kontrolle über Breite via Box
  gtk_grid_attach(GTK_GRID(zoompan), pan_box, /* column */ 1, /* row */ 0, /* width */ 1, /* height */ 1);
  gtk_widget_show_all(pan_box);
  return zoompan;
}
