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
#include <stdlib.h>
#include <string.h>

#include "new_menu.h"
#include "band.h"
#include "filter.h"
#include "mode.h"
#include "xvtr_menu.h"
#include "radio.h"
#include "vfo.h"
#include "message.h"
#include "toolbar.h"

static GtkWidget *dialog = NULL;
static GtkWidget *title[BANDS + XVTRS];
static GtkWidget *min_frequency[BANDS + XVTRS];
static GtkWidget *max_frequency[BANDS + XVTRS];
static GtkWidget *lo_frequency[BANDS + XVTRS];
static GtkWidget *lo_error[BANDS + XVTRS];
static GtkWidget *gain[BANDS + XVTRS];
static GtkWidget *disable_pa[BANDS + XVTRS];

static void save_xvtr(void) {
  for (int i = BANDS; i < BANDS + XVTRS; i++) {
    const char *txt;
    char f[16];
    BAND *xvtr = band_get_band(i);
    BANDSTACK *bandstack = xvtr->bandstack;
    txt = gtk_entry_get_text(GTK_ENTRY(title[i]));
    g_strlcpy(xvtr->title, txt, sizeof(xvtr->title));
    if (strlen(txt) != 0) {
      txt = gtk_entry_get_text(GTK_ENTRY(min_frequency[i]));
      xvtr->frequencyMin = (long long)(atof(txt) * 1000000.0);
      txt = gtk_entry_get_text(GTK_ENTRY(max_frequency[i]));
      xvtr->frequencyMax = (long long)(atof(txt) * 1000000.0);
      txt = gtk_entry_get_text(GTK_ENTRY(lo_frequency[i]));
      xvtr->frequencyLO = (long long)(atof(txt) * 1000000.0);
      txt = gtk_entry_get_text(GTK_ENTRY(lo_error[i]));
      xvtr->errorLO = atoll(txt);
      txt = gtk_entry_get_text(GTK_ENTRY(gain[i]));
      xvtr->gain = atoi(txt);
      if (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL) {
        xvtr->disablePA = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(disable_pa[i]));
      }
      //
      // Patch up the frequencies:
      // frequencyMax must be at most frequencyLO + max radio frequency
      // frequencyMin must be at least frequencyLO + min radio frequency
      //
      if ((xvtr->frequencyMin < xvtr->frequencyLO + radio->frequency_min) ||
          (xvtr->frequencyMin > xvtr->frequencyLO + radio->frequency_max)) {
        xvtr->frequencyMin = xvtr->frequencyLO + radio->frequency_min;
        //t_print("XVTR band %s MinFrequency changed to %lld\n", txt, xvtr->frequencyMin);
      }
      if (xvtr->frequencyMax < xvtr->frequencyMin) {
        xvtr->frequencyMax = xvtr->frequencyMin + 1000000LL;
        //t_print("XVTR band %s MaxFrequency changed to %lld\n", txt, xvtr->frequencyMax);
      }
      if (xvtr->frequencyMax > xvtr->frequencyLO + radio->frequency_max) {
        xvtr->frequencyMax = xvtr->frequencyLO + radio->frequency_max;
        //t_print("XVTR band %s MaxFrequency changed to %lld\n", txt, xvtr->frequencyMax);
      }
      //
      // Initialize all bandstack entries where the frequency is not inside the
      // transverter band
      //
      for (int b = 0; b < bandstack->entries; b++) {
        BANDSTACK_ENTRY *entry = &bandstack->entry[b];
        if (entry->frequency < xvtr->frequencyMin || entry->frequency > xvtr->frequencyMax) {
          entry->frequency = xvtr->frequencyMin + ((xvtr->frequencyMax - xvtr->frequencyMin) / 2);
          entry->mode = modeUSB;
          entry->filter = filterF6;
        }
      }
    } else {
      xvtr->frequencyMin = 0;
      xvtr->frequencyMax = 0;
      xvtr->frequencyLO = 0;
      xvtr->errorLO = 0;
      xvtr->disablePA = 1;
    }
    //
    // Update all the text fields
    //
    gtk_entry_set_text(GTK_ENTRY(title[i]), xvtr->title);
    snprintf(f, 16, "%5.3f", (double) xvtr->frequencyMin / 1000000.0);
    gtk_entry_set_text(GTK_ENTRY(min_frequency[i]), f);
    snprintf(f, 16, "%5.3f", (double) xvtr->frequencyMax / 1000000.0);
    gtk_entry_set_text(GTK_ENTRY(max_frequency[i]), f);
    snprintf(f, 16, "%5.3f", (double) xvtr->frequencyLO / 1000000.0);
    gtk_entry_set_text(GTK_ENTRY(lo_frequency[i]), f);
    snprintf(f, 16, "%lld", xvtr->errorLO);
    gtk_entry_set_text(GTK_ENTRY(lo_error[i]), f);
    snprintf(f, 16, "%d", xvtr->gain);
    gtk_entry_set_text(GTK_ENTRY(gain[i]), f);
    if (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL) {
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(disable_pa[i]), xvtr->disablePA);
    }
  }
  vfo_xvtr_changed();
  update_toolbar_labels();
}

void pa_disable_cb(GtkWidget *widget, gpointer data) {
  int i = GPOINTER_TO_INT(data);
  BAND *xvtr = band_get_band(i);
  xvtr->disablePA = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
}

static void cleanup(void) {
  if (dialog != NULL) {
    GtkWidget *tmp = dialog;
    dialog = NULL;
    save_xvtr();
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

static gboolean update_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  save_xvtr();
  return TRUE;
}

static gboolean reset_cb(GtkWidget *widget, GdkEvent *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  int i = GPOINTER_TO_INT(data);
  BAND *xvtr = band_get_band(i);
  BANDSTACK *bandstack = xvtr->bandstack;
  //
  // If this XVTR is currently active, leave it before clearing the slot.
  // This avoids leaving a VFO on an empty transverter definition.
  //
  for (int v = 0; v < MAX_VFOS; v++) {
    if (vfo[v].band == i) {
      vfo_band_changed(v, bandGen);
    }
  }
  //
  // Reset the editable XVTR parameters.
  //
  gtk_entry_set_text(GTK_ENTRY(title[i]), "");
  gtk_entry_set_text(GTK_ENTRY(min_frequency[i]), "0.000");
  gtk_entry_set_text(GTK_ENTRY(max_frequency[i]), "0.000");
  gtk_entry_set_text(GTK_ENTRY(lo_frequency[i]), "0.000");
  gtk_entry_set_text(GTK_ENTRY(lo_error[i]), "0");
  gtk_entry_set_text(GTK_ENTRY(gain[i]), "0");
  if (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL) {
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(disable_pa[i]), TRUE);
  }
  //
  // Reset the XVTR bandstack as well, so a later reconfiguration of this
  // slot starts from the same state as a previously unused XVTR slot.
  //
  bandstack->current_entry = 0;
  for (int b = 0; b < bandstack->entries; b++) {
    BANDSTACK_ENTRY *entry = &bandstack->entry[b];
    entry->frequency = 0;
    entry->ctun = 0;
    entry->ctun_frequency = 0;
    entry->mode = modeUSB;
    entry->filter = filterF6;
    entry->deviation = 2500;
    entry->ctcss_enabled = 0;
    entry->ctcss = 0;
  }
  save_xvtr();
  return TRUE;
}

void xvtr_menu(GtkWidget *parent) {
  int i;
  char f[16];
  dialog = gtk_dialog_new();
  gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(parent));
  gtk_window_set_position(GTK_WINDOW(dialog), GTK_WIN_POS_CENTER_ON_PARENT);
  win_set_bgcolor(dialog, &mwin_bgcolor);
  GtkWidget *headerbar = gtk_header_bar_new();
  gtk_window_set_titlebar(GTK_WINDOW(dialog), headerbar);
  gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(headerbar), TRUE);
  char _titel[32];
  snprintf(_titel, 32, "%s - XVTR", PGNAME);
  gtk_header_bar_set_title(GTK_HEADER_BAR(headerbar), _titel);
  g_signal_connect(dialog, "delete_event", G_CALLBACK(delete_event_cb), NULL);
  g_signal_connect(dialog, "destroy", G_CALLBACK(destroy_cb), NULL);
  GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
  gtk_grid_set_row_homogeneous(GTK_GRID(grid), FALSE);
  gtk_grid_set_column_homogeneous(GTK_GRID(grid), FALSE);
  GtkWidget *close_b = gtk_button_new_with_label("Close");
  gtk_widget_set_name(close_b, "close_button");
  g_signal_connect(close_b, "clicked", G_CALLBACK(close_cb), NULL);
  gtk_grid_attach(GTK_GRID(grid), close_b, 0, 0, 1, 1);
  GtkWidget *update_b = gtk_button_new_with_label("Update");
  g_signal_connect(update_b, "button-press-event", G_CALLBACK(update_cb), NULL);
  gtk_grid_attach(GTK_GRID(grid), update_b, 1, 0, 1, 1);
  GtkWidget *label = gtk_label_new("Title");
  gtk_widget_set_name(label, "boldlabel");
  gtk_grid_attach(GTK_GRID(grid), label, 0, 1, 1, 1);
  label = gtk_label_new("Min Frq(MHz)");
  gtk_widget_set_name(label, "boldlabel");
  gtk_grid_attach(GTK_GRID(grid), label, 1, 1, 1, 1);
  label = gtk_label_new("Max Frq(MHz)");
  gtk_widget_set_name(label, "boldlabel");
  gtk_grid_attach(GTK_GRID(grid), label, 2, 1, 1, 1);
  label = gtk_label_new("LO Frq(MHz)");
  gtk_widget_set_name(label, "boldlabel");
  gtk_grid_attach(GTK_GRID(grid), label, 3, 1, 1, 1);
  label = gtk_label_new("LO Err(Hz)");
  gtk_widget_set_name(label, "boldlabel");
  gtk_grid_attach(GTK_GRID(grid), label, 4, 1, 1, 1);
  label = gtk_label_new("Gain (dB)");
  gtk_widget_set_name(label, "boldlabel");
  gtk_grid_attach(GTK_GRID(grid), label, 5, 1, 1, 1);
  if (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL) {
    label = gtk_label_new("Disable PA");
    gtk_widget_set_name(label, "boldlabel");
    gtk_grid_attach(GTK_GRID(grid), label, 6, 1, 1, 1);
  }
  label = gtk_label_new("Reset");
  gtk_widget_set_name(label, "boldlabel");
  gtk_grid_attach(GTK_GRID(grid), label, 7, 1, 1, 1);
  //
  // Note  no signal connect for the text fields:
  // this will lead to intermediate frequency values that are unreasonable.
  // Set all parameters only when leaving the menu, except for disablePA
  // which can be applied immediately
  //
  for (i = BANDS; i < BANDS + XVTRS; i++) {
    const BAND *xvtr = band_get_band(i);
    title[i] = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(title[i]), 6);
    gtk_entry_set_max_length(GTK_ENTRY(title[i]), 6);
    gtk_entry_set_text(GTK_ENTRY(title[i]), xvtr->title);
    gtk_grid_attach(GTK_GRID(grid), title[i], 0, i + 2, 1, 1);
    min_frequency[i] = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(min_frequency[i]), 7);
    snprintf(f, 16, "%5.3f", (double) xvtr->frequencyMin / 1000000.0);
    gtk_entry_set_text(GTK_ENTRY(min_frequency[i]), f);
    gtk_grid_attach(GTK_GRID(grid), min_frequency[i], 1, i + 2, 1, 1);
    max_frequency[i] = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(max_frequency[i]), 7);
    snprintf(f, 16, "%5.3f", (double) xvtr->frequencyMax / 1000000.0);
    gtk_entry_set_text(GTK_ENTRY(max_frequency[i]), f);
    gtk_grid_attach(GTK_GRID(grid), max_frequency[i], 2, i + 2, 1, 1);
    lo_frequency[i] = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(lo_frequency[i]), 7);
    snprintf(f, 16, "%5.3f", (double) xvtr->frequencyLO / 1000000.0);
    gtk_entry_set_text(GTK_ENTRY(lo_frequency[i]), f);
    gtk_grid_attach(GTK_GRID(grid), lo_frequency[i], 3, i + 2, 1, 1);
    lo_error[i] = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(lo_error[i]), 9);
    snprintf(f, 16, "%lld", xvtr->errorLO);
    gtk_entry_set_text(GTK_ENTRY(lo_error[i]), f);
    gtk_grid_attach(GTK_GRID(grid), lo_error[i], 4, i + 2, 1, 1);
    gain[i] = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(gain[i]), 3);
    snprintf(f, 16, "%d", xvtr->gain);
    gtk_entry_set_text(GTK_ENTRY(gain[i]), f);
    gtk_grid_attach(GTK_GRID(grid), gain[i], 5, i + 2, 1, 1);
    if (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL) {
      disable_pa[i] = gtk_check_button_new();
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(disable_pa[i]), xvtr->disablePA);
      gtk_grid_attach(GTK_GRID(grid), disable_pa[i], 6, i + 2, 1, 1);
      gtk_widget_set_halign(disable_pa[i], GTK_ALIGN_CENTER);
      g_signal_connect(disable_pa[i], "toggled", G_CALLBACK(pa_disable_cb), GINT_TO_POINTER(i));
    }
    GtkWidget *reset_b = gtk_button_new_with_label("Reset");
    g_signal_connect(reset_b, "button-press-event", G_CALLBACK(reset_cb), GINT_TO_POINTER(i));
    gtk_grid_attach(GTK_GRID(grid), reset_b, 7, i + 2, 1, 1);
  }
  gtk_container_add(GTK_CONTAINER(content), grid);
  sub_menu = dialog;
  gtk_widget_show_all(dialog);
}
