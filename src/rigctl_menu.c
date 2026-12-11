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
#include <semaphore.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <math.h>

#include "new_menu.h"
#include "rigctl_menu.h"
#include "rigctl.h"
#include "band.h"
#include "radio.h"
#include "vfo.h"
#include "tci.h"
#include "message.h"
#include "main.h"
#include "audio.h"
#include "transmitter.h"

static GtkWidget *dialog = NULL;
static GtkWidget *serial_baud[MAX_SERIAL + 2];
static GtkWidget *serial_enable[MAX_SERIAL + 2];
static GtkWidget *serial_ctsTxInhibit = NULL;
static GtkWidget *rigctld_btn;
static GtkWidget *rigctl_andromeda_btn;
static GtkWidget *rigctl_port_select;
static GtkWidget *tci_port_select;

static void cleanup(void) {
  if (dialog != NULL) {
    GtkWidget *tmp = dialog;
    dialog = NULL;
    gtk_widget_destroy(tmp);
    sub_menu = NULL;
    active_menu  = NO_MENU;
    // radio_save_state();
  }
}

static void close_cb(GtkButton *button, gpointer data) {
  (void)button;
  (void)data;
  cleanup();
}

static gboolean delete_event_cb(GtkWidget *widget, GdkEvent *event, gpointer data) {
  (void)widget;
  (void)event;
  (void)data;
  cleanup();
  return TRUE;
}

static void destroy_cb(GtkWidget *widget, gpointer data) {
  (void)widget;
  (void)data;
  dialog = NULL;
  sub_menu = NULL;
  active_menu = NO_MENU;
}

static void block_cat_rx_if_tune_cb(GtkWidget *widget, gpointer data) {
  if (can_transmit) {
    block_cat_rx_if_tune = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  }
}

static void tcp_autoreporting_cb(GtkWidget *widget, gpointer data) {
  rigctl_tcp_autoreporting = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
}

static void rigctl_value_changed_cb(GtkWidget *widget, gpointer data) {
  if (rigctl_tcp_enable) {
    rigctld_enabled = 0;
    shutdown_tcp_rigctl();
  }
  rigctl_tcp_port = gtk_spin_button_get_value(GTK_SPIN_BUTTON(widget));
  if (rigctl_tcp_enable) {
    launch_tcp_rigctl();
    rigctld_enabled = 1;
  }
}

static void rigctl_debug_cb(GtkWidget *widget, gpointer data) {
  rigctl_debug = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
}

static void rtty_sidetone_level_cb(GtkSpinButton *widget, gpointer data) {
  (void) data;
  tx_set_rtty_sidetone_level(gtk_spin_button_get_value_as_int(widget));
}

static void tci_debug_cb(GtkWidget *widget, gpointer data) {
  tci_debug = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
}

static void tci_enable_cb(GtkWidget *widget, gpointer data) {
  tci_enable = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  if (tci_enable) {
    gtk_widget_set_sensitive(tci_port_select, FALSE);
    launch_tci();
  } else {
    gtk_widget_set_sensitive(tci_port_select, TRUE);
    shutdown_tci();
  }
}

static void tci_port_changed_cb(GtkWidget *widget, gpointer data) {
  if (tci_enable) { shutdown_tci(); }
  tci_port = gtk_spin_button_get_value(GTK_SPIN_BUTTON(widget));
  if (tci_enable) { launch_tci(); }
}

static void tci_txonly_changed_cb(GtkWidget *widget, gpointer data) {
  tci_txonly = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
}

static void rigctl_tcp_enable_cb(GtkWidget *widget, gpointer data) {
  rigctl_tcp_enable = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  if (rigctl_tcp_enable) {
    launch_tcp_rigctl();
    gtk_widget_set_sensitive(rigctld_btn, TRUE);
    gtk_widget_set_sensitive(rigctl_andromeda_btn, TRUE);
    gtk_widget_set_sensitive(rigctl_port_select, FALSE);
    if (use_rigctld) {
      rigctl_tcp_andromeda = 0;
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(rigctl_andromeda_btn), rigctl_tcp_andromeda);
      gtk_widget_set_sensitive(rigctl_andromeda_btn, FALSE);
      rigctld_enabled = 1;
      launch_rigctld_monitor();
    }
  } else {
    rigctld_enabled = 0;
    gtk_widget_set_sensitive(rigctld_btn, FALSE);
    gtk_widget_set_sensitive(rigctl_andromeda_btn, FALSE);
    gtk_widget_set_sensitive(rigctl_port_select, TRUE);
    shutdown_tcp_rigctl();
  }
}

static void rigctld_btn_cb(GtkWidget *widget, gpointer data) {
  use_rigctld = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  if (rigctl_tcp_enable && use_rigctld) {
    rigctl_tcp_andromeda = 0;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(rigctl_andromeda_btn), rigctl_tcp_andromeda);
    rigctld_enabled = 1;
    launch_rigctld_monitor();
    gtk_widget_set_sensitive(rigctl_andromeda_btn, FALSE);
  } else {
    rigctld_enabled = 0;
    gtk_widget_set_sensitive(rigctl_andromeda_btn, TRUE);
  }
}

//
// Note that this call-back is invoked on each and every key stroke
// in the text field
//
static void serial_port_cb(GtkWidget *widget, gpointer data) {
  int id = GPOINTER_TO_INT(data);
  const char *cp = gtk_entry_get_text(GTK_ENTRY(widget));
  //
  // If the serial port is already running, do not allow changes.
  //
  // If the last serial port is marked as a G2-internal port,
  // and if the same port name is used, do not allow changes
  //
  if (SerialPorts[id].enable ||
      (SerialPorts[MAX_SERIAL - 1].g2 && !strcmp(SerialPorts[MAX_SERIAL - 1].port, cp))) {
    gtk_entry_set_text(GTK_ENTRY(widget), SerialPorts[id].port);
  } else {
    // const char *cp = gtk_entry_get_text(GTK_ENTRY(widget));
    // g_strlcpy(SerialPorts[id].port, cp, sizeof(SerialPorts[id].port));
    snprintf(SerialPorts[id].port, sizeof(SerialPorts[id].port), "%s", cp);
  }
}

static void tcp_andromeda_cb(GtkWidget *widget, gpointer data) {
  rigctl_tcp_andromeda = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  if (rigctl_tcp_enable && rigctl_tcp_andromeda) {
    rigctld_enabled = 0;
    use_rigctld = 0;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(rigctld_btn), use_rigctld);
    gtk_widget_set_sensitive(rigctld_btn, FALSE);
  } else {
    gtk_widget_set_sensitive(rigctld_btn, TRUE);
  }
}

//
// Note the following call-backs will never be called for G2-internal serial ports:
//
// - serial_autoreporting_cb
// - andromeda_cb
// - serial_enable_cb
// - baud_cb
//
//
static void serial_autoreporting_cb(GtkWidget *widget, gpointer data) {
  int id = GPOINTER_TO_INT(data);
  SerialPorts[id].autoreporting = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
}

static void andromeda_cb(GtkWidget *widget, gpointer data) {
  int id = GPOINTER_TO_INT(data);
  SerialPorts[id].andromeda = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  if (SerialPorts[id].andromeda) {
    gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[id]), 1);
    SerialPorts[id].baud = B9600;
  }
}

static void serial_ctsTxInhibit_cb(GtkWidget *widget, gpointer data) {
  (void) data;
  int state = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  g_atomic_int_set(&SerialPorts[MAX_SERIAL].ctsTxInhibit, state);
  if (!state) {
    radio_set_serial_tx_inhibit(0);
  }
}

static void serial_enable_cb(GtkWidget *widget, gpointer data) {
  int id = GPOINTER_TO_INT(data);
  if (id < MAX_SERIAL) {
    if ((SerialPorts[id].enable = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget)))) {
      if (launch_serial_rigctl(id) == 0) {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(widget), FALSE);
        SerialPorts[id].enable = 0;
      }
    } else {
      disable_serial_rigctl(id);
    }
  } else {
    SerialPorts[id].enable = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
    if (id == MAX_SERIAL) {
      if (serial_ctsTxInhibit != NULL) {
        gtk_widget_set_sensitive(serial_ctsTxInhibit, SerialPorts[id].enable);
      }
      launch_sertune();
    }
    if (id == MAX_SERIAL + 1) {
      launch_serptt();
    }
  }
  t_print("%s: Serial enable : ID=%d Enabled=%d\n", __func__, id, SerialPorts[id].enable);
}

// Hardware flow control is configured when opening the CAT port.
static void serial_rtscts_cb(GtkWidget *widget, gpointer data) {
  int id = GPOINTER_TO_INT(data);
  int enabled = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  if (SerialPorts[id].rtscts == enabled) { return; }
  SerialPorts[id].rtscts = enabled;
  if (SerialPorts[id].enable) {
    disable_serial_rigctl(id);
    if (!launch_serial_rigctl(id)) {
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(serial_enable[id]), FALSE);
      SerialPorts[id].enable = 0;
    }
  }
}

// Set Baud Rate
static void baud_cb(GtkWidget *widget, gpointer data) {
  int id = GPOINTER_TO_INT(data);
  int bd = gtk_combo_box_get_active(GTK_COMBO_BOX(widget));
  int new;
  //
  // If ANDROMEDA is active, keep 9600
  //
  if (SerialPorts[id].andromeda && SerialPorts[id].baud == B9600) {
    gtk_combo_box_set_active(GTK_COMBO_BOX(widget), 1);
    return;
  }
  //
  // Do nothing if the baud rate is already effective.
  // If a serial client is already running and the baud rate is changed, we close and re-open it
  //
  switch (bd) {
  case 0:
  default:
    new = B4800;
    break;
  case 1:
    new = B9600;
    break;
  case 2:
    new = B19200;
    break;
  case 3:
    new = B38400;
    break;
  }
  if (new == SerialPorts[id].baud) {
    return;
  }
  SerialPorts[id].baud = new;
  if (SerialPorts[id].enable) {
    t_print("%s: closing/re-opening serial port %s\n", __func__, SerialPorts[id].port);
    if (id < MAX_SERIAL) {
      disable_serial_rigctl(id);
      if (launch_serial_rigctl(id) == 0) {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(serial_enable[id]), FALSE);
        SerialPorts[id].enable = 0;
      }
    } else if (id == MAX_SERIAL) {
      stop_sertune();
      launch_sertune();
    } else if (id == MAX_SERIAL + 1) {
      stop_serptt();
      launch_serptt();
    }
  }
  t_print("%s: Baud rate changed: Port=%s Baud=%d\n", __func__, SerialPorts[id].port, SerialPorts[id].baud);
}

static int tci_rxaudio_scale_to_index(double scale) {
  if (fabs(scale - 1.0) < 0.0001) {
    return 0;
  }
  if (fabs(scale - 0.70710678) < 0.0001) {
    return 1;
  }
  if (fabs(scale - 0.50118723) < 0.0001) {
    return 2;
  }
  if (fabs(scale - 0.25118864) < 0.0001) {
    return 3;
  }
  return 1;   // default = -3 dB
}

static void tci_rxaudio_gain_cb(GtkWidget *widget, gpointer data) {
  RECEIVER *rx = (RECEIVER *) data;
  switch (gtk_combo_box_get_active(GTK_COMBO_BOX(widget))) {
  default:
  case 0:
    rx->tci_rxaudio_scale = 1.0;
    break;
  case 1:
    rx->tci_rxaudio_scale = 0.70710678;
    break;
  case 2:
    rx->tci_rxaudio_scale = 0.50118723;
    break;
  case 3:
    rx->tci_rxaudio_scale = 0.25118864;
    break;
  }
  t_print("%s: rx->tci_rxaudio_scale = %0.4f\n", __func__, rx->tci_rxaudio_scale);
}

static int tci_txaudio_gain_db_to_index(int gain_db) {
  return (gain_db == 0) ? 0 : 1;   // default = -3 dB
}

static int tci_txaudio_index_to_gain_db(int index) {
  return (index == 0) ? 0 : -3;
}

static void tci_txaudio_gain_changed_cb(GtkComboBox *combo, gpointer data) {
  (void)data;
  if (transmitter == NULL) {
    return;
  }
  int index = gtk_combo_box_get_active(combo);
  transmitter->tci_tx_audio_gain_db = tci_txaudio_index_to_gain_db(index);
}

static void btn_toggle_cb(GtkWidget *widget, gpointer data) {
  int *value = (int *) data;
  *value = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
}

#ifdef AUDIO_RINGBUFFER
static void chkbtn_toggle_cb(GtkWidget *widget, gpointer data) {
  int *value = (int *) data;
  *value = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  if (!tci_audio_monitor) {
    audio_close_tci_monitor();
  }
}
#endif

void rigctl_menu(GtkWidget *parent) {
  GtkWidget *w;
  dialog = gtk_dialog_new();
  gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(parent));
  gtk_window_set_position(GTK_WINDOW(dialog), GTK_WIN_POS_CENTER_ON_PARENT);
  win_set_bgcolor(dialog, &mwin_bgcolor);
  GtkWidget *headerbar = gtk_header_bar_new();
  gtk_window_set_titlebar(GTK_WINDOW(dialog), headerbar);
  gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(headerbar), TRUE);
  char _title[32];
  snprintf(_title, 32, "%s - CAT/TCI", PGNAME);
  gtk_header_bar_set_title(GTK_HEADER_BAR(headerbar), _title);
  g_signal_connect(dialog, "delete_event", G_CALLBACK(delete_event_cb), NULL);
  g_signal_connect(dialog, "destroy", G_CALLBACK(destroy_cb), NULL);
  GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 5);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
  int row = 0;
  w = gtk_button_new_with_label("Close");
  gtk_widget_set_name(w, "close_button");
  g_signal_connect(w, "clicked", G_CALLBACK(close_cb), NULL);
  gtk_grid_attach(GTK_GRID(grid), w, 0, row, 2, 1);
  //-------------------------------------------------------------------------------------
  w = gtk_check_button_new_with_label("Enable CAT Debug");
  gtk_widget_set_tooltip_text(w,
                              "Enable more debug output for CAT communications\n"
                              "Use it carefully - log level and logfile will be\n"
                              "drastically increased !");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w), rigctl_debug);
  gtk_grid_attach(GTK_GRID(grid), w, 2, row, 1, 1);
  g_signal_connect(w, "toggled", G_CALLBACK(rigctl_debug_cb), NULL);
  //-------------------------------------------------------------------------------------
  w = gtk_check_button_new_with_label("Enable TCI Debug");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w), tci_debug);
  gtk_grid_attach(GTK_GRID(grid), w, 3, row, 1, 1);
  g_signal_connect(w, "toggled", G_CALLBACK(tci_debug_cb), NULL);
  //-------------------------------------------------------------------------------------
  GtkWidget *block_cat_rx_if_tune_btn = gtk_check_button_new_with_label("Block [RX] CAT\ncommand during TUNE");
  gtk_widget_set_tooltip_text(block_cat_rx_if_tune_btn,
                              "When enabled, this option rejects the [RX] CAT command during an active TUNE.\n\n"
                              "Some applications (e.g. iDigi) explicitly send an [RX] CAT command\n"
                              "if they do not switch to [TX] on their own.\n"
                              "In this case, any active TUNE process is stopped immediately.\n");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(block_cat_rx_if_tune_btn), block_cat_rx_if_tune);
  gtk_grid_attach(GTK_GRID(grid), block_cat_rx_if_tune_btn, 4, row, 1, 1);
  g_signal_connect(block_cat_rx_if_tune_btn, "toggled", G_CALLBACK(block_cat_rx_if_tune_cb), NULL);
  row++;
  w = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_set_size_request(w, -1, 3);
  gtk_grid_attach(GTK_GRID(grid), w, 0, row, 7, 1);
  row++;
  w = gtk_label_new("TCP");
  gtk_widget_set_name(w, "boldlabel");
  gtk_widget_set_halign(w, GTK_ALIGN_END);
  gtk_grid_attach(GTK_GRID(grid), w, 0, row, 1, 1);
  rigctl_port_select = gtk_spin_button_new_with_range(1025, 65535, 1);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(rigctl_port_select), (double) rigctl_tcp_port);
  gtk_grid_attach(GTK_GRID(grid), rigctl_port_select, 1, row, 1, 1);
  g_signal_connect(rigctl_port_select, "value_changed", G_CALLBACK(rigctl_value_changed_cb), NULL);
  if (rigctl_tcp_enable) {
    gtk_widget_set_sensitive(rigctl_port_select, FALSE);
  } else {
    gtk_widget_set_sensitive(rigctl_port_select, TRUE);
  }
  //--------------------------------------------------------------------------------
  rigctld_btn = gtk_check_button_new_with_label(" + start rigctld at port 4533");
  gtk_widget_set_name(rigctld_btn, "boldlabel_blue");
  gtk_widget_set_tooltip_text(rigctld_btn,
                              "Start the external rigctld at fixed port 4533\n"
                              "for using deskHPSDR with Hamlib-supported apps\n\n"
                              "⚠️ rigctld needs to be built first from the deskHPSDR source folder using the build-rigctld.sh script\n\n"
                              "Use |Hamlib NET rigctl| as rig selection\n"
                              "and 127.0.0.1:4533 as port in the app\n\n"
                              "CW keying over CAT with rigctld is supported");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(rigctld_btn), use_rigctld);
  gtk_grid_attach(GTK_GRID(grid), rigctld_btn, 3, row, 2, 1);
  g_signal_connect(rigctld_btn, "toggled", G_CALLBACK(rigctld_btn_cb), NULL);
  if (rigctl_tcp_enable && !rigctl_tcp_andromeda) {
    gtk_widget_set_sensitive(rigctld_btn, TRUE);
  } else {
    gtk_widget_set_sensitive(rigctld_btn, FALSE);
  }
  gtk_widget_show(rigctld_btn);
  //
  w = gtk_check_button_new_with_label("Enable");
  gtk_widget_set_name(w, "boldlabel");
  gtk_widget_set_tooltip_text(w,
                              "Enable network CAT port\nwith Kenwood TS2000 emulation as default\n(can be changed to Andromeda SDR emulation)");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w), rigctl_tcp_enable);
  gtk_widget_show(w);
  gtk_grid_attach(GTK_GRID(grid), w, 2, row, 1, 1);
  g_signal_connect(w, "toggled", G_CALLBACK(rigctl_tcp_enable_cb), NULL);
  rigctl_andromeda_btn = gtk_check_button_new_with_label("Andromeda");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(rigctl_andromeda_btn), rigctl_tcp_andromeda);
  gtk_grid_attach(GTK_GRID(grid), rigctl_andromeda_btn, 5, row, 1, 1);
  g_signal_connect(rigctl_andromeda_btn, "toggled", G_CALLBACK(tcp_andromeda_cb), NULL);
  if (rigctl_tcp_enable && !use_rigctld) {
    gtk_widget_set_sensitive(rigctl_andromeda_btn, TRUE);
    gtk_widget_set_tooltip_text(rigctl_andromeda_btn,
                                "Use Apache Labs Andromeda SDR CAT emulation\ninstead of the Kenwood TS2000 CAT emulation");
  } else {
    gtk_widget_set_sensitive(rigctl_andromeda_btn, FALSE);
  }
  gtk_widget_show(rigctl_andromeda_btn);
  w = gtk_check_button_new_with_label("AutoRprt");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w), rigctl_tcp_autoreporting);
  gtk_grid_attach(GTK_GRID(grid), w, 6, row, 1, 1);
  g_signal_connect(w, "toggled", G_CALLBACK(tcp_autoreporting_cb), NULL);
  /* Put the Serial Port stuff here, one port per line */
  for (int i = 0; i < MAX_SERIAL; i++) {
    char str[64];
    row++;
    //
    // If this serial port is used internally in a G2 simply state port name
    //
    snprintf(str, 64, "Serial");
    w = gtk_label_new(str);
    gtk_widget_set_name(w, "boldlabel");
    gtk_widget_set_halign(w, GTK_ALIGN_END);
    gtk_grid_attach(GTK_GRID(grid), w, 0, row, 1, 1);
    //
    // If this serial port is used internally in a G2 simply state port name
    //
    if (!SerialPorts[i].g2) {
      w = gtk_entry_new();
      gtk_entry_set_text(GTK_ENTRY(w), SerialPorts[i].port);
      gtk_grid_attach(GTK_GRID(grid), w, 1, row, 2, 1);
      g_signal_connect(w, "changed", G_CALLBACK(serial_port_cb), GINT_TO_POINTER(i));
      serial_baud[i] = gtk_combo_box_text_new();
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(serial_baud[i]), NULL, "4800 Bd");
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(serial_baud[i]), NULL, "9600 Bd");
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(serial_baud[i]), NULL, "19200 Bd");
      gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(serial_baud[i]), NULL, "38400 Bd");
      switch (SerialPorts[i].baud) {
      case B9600:
        gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[i]), 1);
        break;
      case B19200:
        gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[i]), 2);
        break;
      case B38400:
        gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[i]), 3);
        break;
      default:
        SerialPorts[i].baud = B4800;
        gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[i]), 0);
        break;
      }
      my_combo_attach(GTK_GRID(grid), serial_baud[i], 3, row, 1, 1);
      g_signal_connect(serial_baud[i], "changed", G_CALLBACK(baud_cb), GINT_TO_POINTER(i));
      serial_enable[i] = gtk_check_button_new_with_label("Enable");
      gtk_widget_set_name(serial_enable[i], "boldlabel");
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(serial_enable[i]), SerialPorts[i].enable);
      gtk_grid_attach(GTK_GRID(grid), serial_enable[i], 4, row, 1, 1);
      g_signal_connect(serial_enable[i], "toggled", G_CALLBACK(serial_enable_cb), GINT_TO_POINTER(i));
      w = gtk_check_button_new_with_label("Andromeda");
      gtk_widget_set_tooltip_text(w,
                                  "Use Apache Labs Andromeda SDR CAT emulation\ninstead of the Kenwood TS2000 CAT emulation");
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w), SerialPorts[i].andromeda);
      gtk_grid_attach(GTK_GRID(grid), w, 5, row, 1, 1);
      g_signal_connect(w, "toggled", G_CALLBACK(andromeda_cb), GINT_TO_POINTER(i));
      w = gtk_check_button_new_with_label("AutoRprt");
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w), SerialPorts[i].autoreporting);
      gtk_grid_attach(GTK_GRID(grid), w, 6, row, 1, 1);
      g_signal_connect(w, "toggled", G_CALLBACK(serial_autoreporting_cb), GINT_TO_POINTER(i));
      w = gtk_check_button_new_with_label("RTS/CTS");
      gtk_widget_set_tooltip_text(w, "Enable hardware RTS/CTS flow control for this CAT serial port");
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w), SerialPorts[i].rtscts);
      gtk_grid_attach(GTK_GRID(grid), w, 7, row, 1, 1);
      g_signal_connect(w, "toggled", G_CALLBACK(serial_rtscts_cb), GINT_TO_POINTER(i));
    } else {
      //
      // If the Serial port is used for the G2 panel, just report port name.
      // If it is not enabled, this means the initial launch_serial() failed.
      //
      snprintf(str, 64, "%s %s for G2-internal communication", SerialPorts[i].port,
               SerialPorts[i].enable ? "used" : "failed");
      w = gtk_label_new(str);
      gtk_widget_set_name(w, "boldlabel");
      gtk_widget_set_halign(w, GTK_ALIGN_START);
      gtk_grid_attach(GTK_GRID(grid), w, 1, row, 5, 1);
    }
  }
  //-----------------------------------------------------------------------------------------------------------------
  if (can_transmit) {
    char str[64];
    row++;
    w = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_size_request(w, -1, 3);
    gtk_grid_attach(GTK_GRID(grid), w, 0, row, 7, 1);
    row++;
    snprintf(str, 64, "Serial");
    w = gtk_label_new(str);
    gtk_widget_set_name(w, "boldlabel_blue");
    gtk_widget_set_halign(w, GTK_ALIGN_END);
    gtk_grid_attach(GTK_GRID(grid), w, 0, row, 1, 1);
    w = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(w), SerialPorts[MAX_SERIAL].port);
    gtk_grid_attach(GTK_GRID(grid), w, 1, row, 2, 1);
    g_signal_connect(w, "changed", G_CALLBACK(serial_port_cb), GINT_TO_POINTER(MAX_SERIAL));
    serial_baud[MAX_SERIAL] = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(serial_baud[MAX_SERIAL]), NULL, "4800 Bd");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(serial_baud[MAX_SERIAL]), NULL, "9600 Bd");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(serial_baud[MAX_SERIAL]), NULL, "19200 Bd");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(serial_baud[MAX_SERIAL]), NULL, "38400 Bd");
    switch (SerialPorts[MAX_SERIAL].baud) {
    case B4800:
      gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[MAX_SERIAL]), 0);
      break;
    case B9600:
      gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[MAX_SERIAL]), 1);
      break;
    case B19200:
      gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[MAX_SERIAL]), 2);
      break;
    case B38400:
      gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[MAX_SERIAL]), 3);
      break;
    default:
      SerialPorts[MAX_SERIAL].baud = B9600;
      gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[MAX_SERIAL]), 1);
      break;
    }
    my_combo_attach(GTK_GRID(grid), serial_baud[MAX_SERIAL], 3, row, 1, 1);
    g_signal_connect(serial_baud[MAX_SERIAL], "changed", G_CALLBACK(baud_cb), GINT_TO_POINTER(MAX_SERIAL));
    serial_enable[MAX_SERIAL] =
            gtk_check_button_new_with_label("RTS: TUNE output\nDTR: TX output");
    gtk_widget_set_tooltip_text(serial_enable[MAX_SERIAL],
                                "Output signals on serial port:\n"
                                "RTS: if TUNE ACTIVE +5V, if TUNE OFF 0V\n"
                                "DTR: if TX ACTIVE +5V, if TX OFF 0V");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(serial_enable[MAX_SERIAL]), SerialPorts[MAX_SERIAL].enable);
    gtk_grid_attach(GTK_GRID(grid), serial_enable[MAX_SERIAL], 4, row, 1, 1);
    g_signal_connect(serial_enable[MAX_SERIAL], "toggled", G_CALLBACK(serial_enable_cb), GINT_TO_POINTER(MAX_SERIAL));
    serial_ctsTxInhibit = gtk_check_button_new_with_label("CTS TX Inhibit\n(active low)");
    gtk_widget_set_tooltip_text(serial_ctsTxInhibit,
                                "Input signal on serial port:\n"
                                "Shorten CTS + GND: TX set global to INHIBIT (low active)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(serial_ctsTxInhibit),
                                 g_atomic_int_get(&SerialPorts[MAX_SERIAL].ctsTxInhibit));
    gtk_grid_attach(GTK_GRID(grid), serial_ctsTxInhibit, 5, row, 1, 1);
    g_signal_connect(serial_ctsTxInhibit, "toggled", G_CALLBACK(serial_ctsTxInhibit_cb), NULL);
    gtk_widget_set_sensitive(serial_ctsTxInhibit, SerialPorts[MAX_SERIAL].enable);
    //-----------------------------------------------------------------------------------------------------------------
    //-----------------------------------------------------------------------------------------------------------------
    row++;
    snprintf(str, 64, "Serial");
    w = gtk_label_new(str);
    gtk_widget_set_name(w, "boldlabel_blue");
    gtk_widget_set_halign(w, GTK_ALIGN_END);
    gtk_grid_attach(GTK_GRID(grid), w, 0, row, 1, 1);
    w = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(w), SerialPorts[MAX_SERIAL + 1].port);
    gtk_grid_attach(GTK_GRID(grid), w, 1, row, 2, 1);
    g_signal_connect(w, "changed", G_CALLBACK(serial_port_cb), GINT_TO_POINTER(MAX_SERIAL + 1));
    serial_baud[MAX_SERIAL + 1] = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(serial_baud[MAX_SERIAL + 1]), NULL, "4800 Bd");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(serial_baud[MAX_SERIAL + 1]), NULL, "9600 Bd");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(serial_baud[MAX_SERIAL + 1]), NULL, "19200 Bd");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(serial_baud[MAX_SERIAL + 1]), NULL, "38400 Bd");
    switch (SerialPorts[MAX_SERIAL + 1].baud) {
    case B4800:
      gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[MAX_SERIAL + 1]), 0);
      break;
    case B9600:
      gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[MAX_SERIAL + 1]), 1);
      break;
    case B19200:
      gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[MAX_SERIAL + 1]), 2);
      break;
    case B38400:
      gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[MAX_SERIAL + 1]), 3);
      break;
    default:
      SerialPorts[MAX_SERIAL + 1].baud = B9600;
      gtk_combo_box_set_active(GTK_COMBO_BOX(serial_baud[MAX_SERIAL + 1]), 1);
      break;
    }
    my_combo_attach(GTK_GRID(grid), serial_baud[MAX_SERIAL + 1], 3, row, 1, 1);
    g_signal_connect(serial_baud[MAX_SERIAL + 1], "changed", G_CALLBACK(baud_cb), GINT_TO_POINTER(MAX_SERIAL + 1));
    serial_enable[MAX_SERIAL + 1] =
            gtk_check_button_new_with_label("RTS & CTS\nas PTT Input");
    gtk_widget_set_tooltip_text(serial_enable[MAX_SERIAL + 1],
                                "Shorten RTS + CTS set PTT/MOX active.\n"
                                "(can be used for external footswitch)");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(serial_enable[MAX_SERIAL + 1]), SerialPorts[MAX_SERIAL + 1].enable);
    gtk_grid_attach(GTK_GRID(grid), serial_enable[MAX_SERIAL + 1], 4, row, 1, 1);
    g_signal_connect(serial_enable[MAX_SERIAL + 1], "toggled", G_CALLBACK(serial_enable_cb),
                     GINT_TO_POINTER(MAX_SERIAL + 1));
  }
  //-----------------------------------------------------------------------------------------------------------------
  row++;
  w = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_set_size_request(w, -1, 3);
  gtk_grid_attach(GTK_GRID(grid), w, 0, row, 7, 1);
  row++;
  int col = 0;
  w = gtk_label_new("TCI");
  gtk_widget_set_name(w, "boldlabel");
  gtk_widget_set_halign(w, GTK_ALIGN_END);
  gtk_grid_attach(GTK_GRID(grid), w, col, row, 1, 1);
  col++;
  tci_port_select = gtk_spin_button_new_with_range(1025, 65535, 1);
  gtk_widget_set_tooltip_text(tci_port_select, "Select TCI port\n"
                              "(only accessible if TCI is OFF)");
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(tci_port_select), (double) tci_port);
  gtk_grid_attach(GTK_GRID(grid), tci_port_select, col, row, 1, 1);
  g_signal_connect(tci_port_select, "value_changed", G_CALLBACK(tci_port_changed_cb), NULL);
  if (tci_enable) {
    gtk_widget_set_sensitive(tci_port_select, FALSE);
  } else {
    gtk_widget_set_sensitive(tci_port_select, TRUE);
  }
  col++;
  w = gtk_check_button_new_with_label("Enable");
  gtk_widget_set_name(w, "boldlabel");
  gtk_widget_set_tooltip_text(w, "Enable / Disable TCI\n"
                              "For change the TCI server port TCI\n"
                              "need to be switched OFF");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w), tci_enable);
  gtk_widget_show(w);
  gtk_grid_attach(GTK_GRID(grid), w, col, row, 1, 1);
  g_signal_connect(w, "toggled", G_CALLBACK(tci_enable_cb), NULL);
  //-----------------------------------------------------------------------------------------------------------------
#ifdef __APPLE__
  col++;
  w = gtk_check_button_new_with_label("RumLogNG compatibility");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w), tci_cmd_uppercase);
  gtk_widget_set_tooltip_text(w,
                              "Send all CW specific TCI commands UPPERCASE\n"
                              "since RumLogNG has a problem if send all lowercase.");
  gtk_widget_show(w);
  gtk_grid_attach(GTK_GRID(grid), w, col, row, 1, 1);
  g_signal_connect(w, "toggled", G_CALLBACK(btn_toggle_cb), &tci_cmd_uppercase);
#endif
  //------------------------------------------------------------------------------------------------------------------------
  if (can_transmit && (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL)) {
    col++;
    w = gtk_label_new("RTTY Sidetone (%)");
    gtk_widget_set_name(w, "boldlabel");
    gtk_widget_set_halign(w, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), w, col, row, 1, 1);
    col++;
    GtkWidget *rtty_sidetone = gtk_spin_button_new_with_range(0.0, 100.0, 5.0);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(rtty_sidetone), tx_get_rtty_sidetone_level());
    gtk_widget_set_tooltip_text(rtty_sidetone,
                                "Native RTTY sidetone on the active receiver's local audio device.\n"
                                "0 = off; independent of TX Monitor and RF power.");
    gtk_widget_set_halign(rtty_sidetone, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), rtty_sidetone, col, row, 1, 1);
    g_signal_connect(rtty_sidetone, "value-changed", G_CALLBACK(rtty_sidetone_level_cb), NULL);
  }
  //------------------------------------------------------------------------------------------------------------------------
  col = 1;
  row++;
  w = gtk_label_new("TCI RX Audio ATT");
  gtk_widget_set_name(w, "boldlabel");
  gtk_widget_set_halign(w, GTK_ALIGN_START);
  gtk_grid_attach(GTK_GRID(grid), w, col, row, 1, 1);
  row++;
  GtkWidget *rx_combo = gtk_combo_box_text_new();
  gtk_widget_set_tooltip_text(rx_combo,
                              "Attenuate the sampling amplitude for outgoing TCI audio.\n"
                              "WSJT-X or JTDX should show an input level\n"
                              "around -65db on their RX level scale.");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rx_combo), NULL,  "0 dB");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rx_combo), NULL, "-3 dB");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rx_combo), NULL, "-6 dB");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(rx_combo), NULL, "-12 dB");
  gtk_widget_set_halign(rx_combo, GTK_ALIGN_CENTER);
  gtk_grid_attach(GTK_GRID(grid), rx_combo, col, row, 1, 1);
  if (active_receiver != NULL) {
    gtk_combo_box_set_active(GTK_COMBO_BOX(rx_combo), tci_rxaudio_scale_to_index(active_receiver->tci_rxaudio_scale));
    g_signal_connect(rx_combo, "changed", G_CALLBACK(tci_rxaudio_gain_cb), active_receiver);
  }
  if (can_transmit) {
    col++;
    row--;
    w = gtk_label_new("TCI TX Audio ATT");
    gtk_widget_set_name(w, "boldlabel");
    gtk_widget_set_halign(w, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), w, col, row, 1, 1);
    row++;
    GtkWidget *tx_combo = gtk_combo_box_text_new();
    gtk_widget_set_tooltip_text(tx_combo,
                                "Attenuate the sampling amplitude for incoming TCI audio\n"
                                "sent by an App like WSJT-X or JTDX.\n"
                                "Decrease max. TX POWER !");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(tx_combo), NULL,  "0 dB");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(tx_combo), NULL, "-3 dB");
    gtk_widget_set_halign(tx_combo, GTK_ALIGN_CENTER);
    gtk_grid_attach(GTK_GRID(grid), tx_combo, col, row, 1, 1);
    if (transmitter != NULL) {
      gtk_combo_box_set_active(GTK_COMBO_BOX(tx_combo), tci_txaudio_gain_db_to_index(transmitter->tci_tx_audio_gain_db));
      g_signal_connect(tx_combo, "changed", G_CALLBACK(tci_txaudio_gain_changed_cb), NULL);
    }
  }
  //------------------------------------------------------------------------------------------------------------------------
  row--;
  col++;
  w = gtk_check_button_new_with_label("Report TX Frequency Only");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w), tci_txonly);
  gtk_widget_show(w);
  gtk_grid_attach(GTK_GRID(grid), w, col, row, 1, 1);
  g_signal_connect(w, "toggled", G_CALLBACK(tci_txonly_changed_cb), NULL);
  //------------------------------------------------------------------------------------------------------------------------
  col++;
  w = gtk_check_button_new_with_label("TCI I/Q swap");
  gtk_widget_set_tooltip_text(w,
                              "Swap I and Q sample order in the outgoing TCI IQ stream for client compatibility.\n\n"
                              "Default: OFF (Change it only if required)");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w), tci_iq_swap);
  gtk_widget_show(w);
  gtk_grid_attach(GTK_GRID(grid), w, col, row, 1, 1);
  g_signal_connect(w, "toggled", G_CALLBACK(btn_toggle_cb), &tci_iq_swap);
  //------------------------------------------------------------------------------------------------------------------------
  row++;
  w = gtk_check_button_new_with_label("TCI I/Q conjugate");
  gtk_widget_set_tooltip_text(w,
                              "Invert Q in the outgoing TCI IQ stream to match clients\n"
                              "that expect the opposite spectral orientation, e.g. SDC DIGI/CW decoding.\n\n"
                              "Default: ON (Change it only if required)");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w), tci_iq_conjugate);
  gtk_widget_show(w);
  gtk_grid_attach(GTK_GRID(grid), w, col, row, 1, 1);
  g_signal_connect(w, "toggled", G_CALLBACK(btn_toggle_cb), &tci_iq_conjugate);
  col--;
  //------------------------------------------------------------------------------------------------------------------------
#ifdef AUDIO_RINGBUFFER
  w = gtk_check_button_new_with_label("TCI Audio Monitor");
  gtk_widget_set_tooltip_text(w,
                              "Switch on an audio monitor for incoming TCI Audio\n"
                              "of an application which send TCI audio to deskHPSDR.");
  gtk_widget_set_halign(w, GTK_ALIGN_START);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w), tci_audio_monitor);
  gtk_grid_attach(GTK_GRID(grid), w, col, row, 2, 1);
  g_signal_connect(w, "toggled", G_CALLBACK(chkbtn_toggle_cb), &tci_audio_monitor);
#endif
  //------------------------------------------------------------------------------------------------------------------------
  gtk_container_add(GTK_CONTAINER(content), grid);
  sub_menu = dialog;
  gtk_widget_show_all(dialog);
}
