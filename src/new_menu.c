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
#include <string.h>

#include "audio.h"
#include "new_menu.h"
#include "about_menu.h"
#include "exit_menu.h"
#include "radio_menu.h"
#include "rx_menu.h"
#include "ant_menu.h"
#include "display_menu.h"
#include "pa_menu.h"
#include "rigctl_menu.h"
#include "oc_menu.h"
#include "cw_menu.h"
#include "store_menu.h"
#include "xvtr_menu.h"
#include "protocols.h"
#include "equalizer_menu.h"
#include "radio.h"
#include "meter_menu.h"
#include "band_menu.h"
#include "bandstack_menu.h"
#include "mode_menu.h"
#include "filter_menu.h"
#include "noise_menu.h"
#include "agc_menu.h"
#include "vox_menu.h"
#include "diversity_menu.h"
#include "tx_menu.h"
#include "ps_menu.h"
#include "switch_menu.h"
#include "toolbar_menu.h"
#include "vfo_menu.h"
#include "fft_menu.h"
#include "main.h"
#include "message.h"
#include "actions.h"
#include "extras_menu.h"
#include "ddc_menu.h"
#include "controller_mapping.h"
#include "old_protocol.h"
#include "new_protocol.h"
#include "mode.h"
#include "vfo.h"
#include "startup.h"
#ifdef MIDI
  #include "midi_layer.h"
  #include "midi_menu.h"
#endif
#include "screen_menu.h"
#ifdef SATURN
  #include "saturn_menu.h"
#endif

GtkWidget *main_menu = NULL;
GtkWidget *sub_menu = NULL;
static GtkWidget *restart_b = NULL;
static GtkWidget *opened_submenu = NULL;
static guint restore_main_menu_source = 0;

int active_menu = NO_MENU;

int menu_active_receiver_changed(void *data) {
  if (sub_menu != NULL) {
    if (!vfo_menu_close(sub_menu) && !noise_menu_close(sub_menu)) {
      gtk_window_close(GTK_WINDOW(sub_menu));
    }
  }
  return FALSE;
}

static void cancel_main_menu_restore(void) {
  if (restore_main_menu_source != 0) {
    g_source_remove(restore_main_menu_source);
    restore_main_menu_source = 0;
  }
}

static void cleanup(void) {
  cancel_main_menu_restore();
  opened_submenu = NULL;
  if (main_menu != NULL) {
    gtk_widget_destroy(main_menu);
    main_menu = NULL;
  }
  if (sub_menu != NULL) {
    if (!vfo_menu_close(sub_menu) && !noise_menu_close(sub_menu)) {
      gtk_window_close(GTK_WINDOW(sub_menu));
    }
  }
  active_menu = NO_MENU;
  // radio_save_state();
}

typedef enum {
  MAIN_SUBMENU_ABOUT,
  MAIN_SUBMENU_RADIO,
  MAIN_SUBMENU_RX,
  MAIN_SUBMENU_ANT,
  MAIN_SUBMENU_DISPLAY,
  MAIN_SUBMENU_PA,
  MAIN_SUBMENU_RIGCTL,
  MAIN_SUBMENU_TOOLBAR,
  MAIN_SUBMENU_CW,
  MAIN_SUBMENU_OC,
  MAIN_SUBMENU_EXTRAS,
  MAIN_SUBMENU_DDC,
  MAIN_SUBMENU_XVTR,
  MAIN_SUBMENU_DISCOVERY,
  MAIN_SUBMENU_EQUALIZER,
  MAIN_SUBMENU_METER,
  MAIN_SUBMENU_MODE,
  MAIN_SUBMENU_FILTER,
  MAIN_SUBMENU_NOISE,
  MAIN_SUBMENU_VFO,
  MAIN_SUBMENU_BAND,
  MAIN_SUBMENU_BANDSTACK,
  MAIN_SUBMENU_STORE,
  MAIN_SUBMENU_AGC,
  MAIN_SUBMENU_VOX,
  MAIN_SUBMENU_DSP,
  MAIN_SUBMENU_SCREEN,
  MAIN_SUBMENU_DIVERSITY,
  MAIN_SUBMENU_TX,
  MAIN_SUBMENU_PS,
#ifdef MIDI
  MAIN_SUBMENU_MIDI,
#endif
#ifdef SATURN
  MAIN_SUBMENU_SATURN,
#endif
} MAIN_SUBMENU;

static gboolean restore_main_menu_idle(gpointer data) {
  (void)data;
  restore_main_menu_source = 0;
  if (main_menu == NULL && opened_submenu == NULL && sub_menu == NULL) {
    new_menu();
  }
  return G_SOURCE_REMOVE;
}

static void schedule_main_menu_restore(void) {
  cancel_main_menu_restore();
  restore_main_menu_source = g_idle_add(restore_main_menu_idle, NULL);
}

static void return_to_main_menu_cb(GtkWidget *widget, gpointer data) {
  (void)data;
  if (widget == opened_submenu) {
    opened_submenu = NULL;
    schedule_main_menu_restore();
  }
}

static void open_submenu_from_main(MAIN_SUBMENU menu) {
  if (main_menu == NULL || opened_submenu != NULL) {
    return;
  }
  cancel_main_menu_restore();
  gtk_widget_destroy(main_menu);
  /* destroy_cb() clears main_menu; the submenu now owns the transition. */
  switch (menu) {
#ifdef SATURN
  case MAIN_SUBMENU_SATURN:
    saturn_menu(top_window);
    break;
#endif
  case MAIN_SUBMENU_ABOUT:
    about_menu(top_window);
    break;
  case MAIN_SUBMENU_RADIO:
    radio_menu(top_window);
    break;
  case MAIN_SUBMENU_RX:
    rx_menu(top_window);
    break;
  case MAIN_SUBMENU_ANT:
    ant_menu(top_window);
    break;
  case MAIN_SUBMENU_DISPLAY:
    display_menu(top_window);
    break;
  case MAIN_SUBMENU_PA:
    pa_menu(top_window);
    break;
  case MAIN_SUBMENU_RIGCTL:
    rigctl_menu(top_window);
    break;
  case MAIN_SUBMENU_TOOLBAR:
    toolbar_menu(top_window);
    break;
  case MAIN_SUBMENU_CW:
    cw_menu(top_window);
    break;
  case MAIN_SUBMENU_OC:
    oc_menu(top_window);
    break;
  case MAIN_SUBMENU_EXTRAS:
    extras_menu(top_window);
    break;
  case MAIN_SUBMENU_DDC:
    ddc_menu(top_window);
    break;
  case MAIN_SUBMENU_XVTR:
    xvtr_menu(top_window);
    break;
  case MAIN_SUBMENU_DISCOVERY:
    (void)configure_protocols(top_window);
    break;
  case MAIN_SUBMENU_EQUALIZER:
    equalizer_menu(top_window);
    break;
  case MAIN_SUBMENU_METER:
    meter_menu(top_window);
    break;
  case MAIN_SUBMENU_MODE:
    mode_menu(top_window);
    active_menu = MODE_MENU;
    break;
  case MAIN_SUBMENU_FILTER:
    filter_menu(top_window);
    active_menu = FILTER_MENU;
    break;
  case MAIN_SUBMENU_NOISE:
    noise_menu(top_window);
    active_menu = NOISE_MENU;
    break;
  case MAIN_SUBMENU_VFO:
    vfo_menu(top_window, active_receiver->id);
    active_menu = VFO_MENU;
    break;
  case MAIN_SUBMENU_BAND:
    band_menu(top_window);
    active_menu = BAND_MENU;
    break;
  case MAIN_SUBMENU_BANDSTACK:
    bandstack_menu(top_window);
    active_menu = BANDSTACK_MENU;
    break;
  case MAIN_SUBMENU_STORE:
    store_menu(top_window);
    active_menu = STORE_MENU;
    break;
  case MAIN_SUBMENU_AGC:
    agc_menu(top_window);
    active_menu = AGC_MENU;
    break;
  case MAIN_SUBMENU_VOX:
    vox_menu(top_window);
    break;
  case MAIN_SUBMENU_DSP:
    fft_menu(top_window);
    break;
  case MAIN_SUBMENU_SCREEN:
    screen_menu(top_window);
    break;
  case MAIN_SUBMENU_DIVERSITY:
    diversity_menu(top_window);
    break;
  case MAIN_SUBMENU_TX:
    if (can_transmit) {
      tx_menu(top_window);
    }
    break;
  case MAIN_SUBMENU_PS:
    if (can_transmit) {
      ps_menu(top_window);
    }
    break;
#ifdef MIDI
  case MAIN_SUBMENU_MIDI:
    midi_menu(top_window);
    break;
#endif
  }
  if (sub_menu != NULL) {
    opened_submenu = sub_menu;
    g_signal_connect_after(opened_submenu, "destroy",
                           G_CALLBACK(return_to_main_menu_cb), NULL);
    gtk_window_present(GTK_WINDOW(opened_submenu));
  } else {
    schedule_main_menu_restore();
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
  main_menu = NULL;
  active_menu = NO_MENU;
}

//
// The "Restart" button restarts the protocol
// This may help to recover from certain error conditions
// Hitting this button automatically closes the menu window via cleanup()
//
// cppcheck-suppress constParameterCallback
static gboolean restart_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  cleanup();
  radio_protocol_restart();
  return TRUE;
}

//
// This functionality may be useful in full-screen-mode where there is
// no top bar with an "Iconify" button.
//
static gboolean minimize_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  cleanup();
  gtk_window_iconify(GTK_WINDOW(top_window));
  return TRUE;
}

#ifdef SATURN
// cppcheck-suppress constParameterCallback
static gboolean saturn_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_SATURN);
  return TRUE;
}

#endif

static gboolean about_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_ABOUT);
  return TRUE;
}

static gboolean radio_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_RADIO);
  return TRUE;
}

// cppcheck-suppress constParameterCallback
static gboolean rx_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_RX);
  return TRUE;
}

static gboolean ant_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_ANT);
  return TRUE;
}

static gboolean display_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_DISPLAY);
  return TRUE;
}

static gboolean pa_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_PA);
  return TRUE;
}

static gboolean rigctl_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_RIGCTL);
  return TRUE;
}

static gboolean toolbar_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_TOOLBAR);
  return TRUE;
}

static gboolean cw_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_CW);
  return TRUE;
}

static gboolean oc_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_OC);
  return TRUE;
}

static gboolean extras_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_EXTRAS);
  return TRUE;
}

static void ddc_cb(GtkButton *button, gpointer data) {
  (void)button;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_DDC);
}


static gboolean xvtr_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_XVTR);
  return TRUE;
}

static gboolean discovery_options_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_DISCOVERY);
  return TRUE;
}

static gboolean equalizer_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_EQUALIZER);
  return TRUE;
}

void start_rx(void) {
  cleanup();
  rx_menu(top_window);
}

void start_meter(void) {
  cleanup();
  meter_menu(top_window);
}

// cppcheck-suppress constParameterCallback
static gboolean meter_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_METER);
  return TRUE;
}

void start_band(void) {
  int old_menu = active_menu;
  cleanup();
  if (old_menu != BAND_MENU) {
    band_menu(top_window);
    active_menu = BAND_MENU;
  }
}

void start_bandstack(void) {
  int old_menu = active_menu;
  cleanup();
  if (old_menu != BANDSTACK_MENU) {
    bandstack_menu(top_window);
    active_menu = BANDSTACK_MENU;
  }
}

void start_mode(void) {
  int old_menu = active_menu;
  cleanup();
  if (old_menu != MODE_MENU) {
    mode_menu(top_window);
    active_menu = MODE_MENU;
  }
}

void start_filter(void) {
  int old_menu = active_menu;
  cleanup();
  if (old_menu != FILTER_MENU) {
    filter_menu(top_window);
    active_menu = FILTER_MENU;
  }
}

// cppcheck-suppress constParameterCallback
static gboolean mode_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_MODE);
  return TRUE;
}

// cppcheck-suppress constParameterCallback
static gboolean filter_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_FILTER);
  return TRUE;
}

// cppcheck-suppress constParameterCallback
static gboolean noise_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_NOISE);
  return TRUE;
}

// cppcheck-suppress constParameterCallback
static gboolean vfo_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_VFO);
  return TRUE;
}

// cppcheck-suppress constParameterCallback
static gboolean band_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_BAND);
  return TRUE;
}

// cppcheck-suppress constParameterCallback
static gboolean bstk_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_BANDSTACK);
  return TRUE;
}

// cppcheck-suppress constParameterCallback
static gboolean store_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_STORE);
  return TRUE;
}

void start_noise(void) {
  int old_menu = active_menu;
  cleanup();
  if (old_menu != NOISE_MENU) {
    noise_menu(top_window);
    active_menu = NOISE_MENU;
  }
}

// cppcheck-suppress constParameterCallback
static gboolean agc_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_AGC);
  return TRUE;
}

void start_agc(void) {
  int old_menu = active_menu;
  cleanup();
  if (old_menu != AGC_MENU) {
    agc_menu(top_window);
    active_menu = AGC_MENU;
  }
}

void start_vox(void) {
  cleanup();
  vox_menu(top_window);
}

// cppcheck-suppress constParameterCallback
static gboolean vox_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_VOX);
  return TRUE;
}

void start_dsp(void) {
  cleanup();
  fft_menu(top_window);
}

// cppcheck-suppress constParameterCallback
static gboolean dsp_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_DSP);
  return TRUE;
}

void start_diversity(void) {
  cleanup();
  diversity_menu(top_window);
}

static gboolean screen_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_SCREEN);
  return TRUE;
}

// cppcheck-suppress constParameterCallback
static gboolean diversity_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_DIVERSITY);
  return TRUE;
}

void start_vfo(int vfo) {
  int old_menu = active_menu;
  cleanup();
  if (old_menu != VFO_MENU) {
    vfo_menu(top_window, vfo);
    active_menu = VFO_MENU;
  }
}

void start_store(void) {
  int old_menu = active_menu;
  cleanup();
  if (old_menu != STORE_MENU) {
    store_menu(top_window);
    active_menu = STORE_MENU;
  }
}

void start_tx(void) {
  cleanup();
  if (can_transmit) {
    tx_menu(top_window);
  }
}

// cppcheck-suppress constParameterCallback
static gboolean tx_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_TX);
  return TRUE;
}

void start_ps(void) {
  cleanup();
  if (can_transmit) {
    ps_menu(top_window);
  }
}

// cppcheck-suppress constParameterCallback
static gboolean ps_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_PS);
  return TRUE;
}

#ifdef MIDI
void start_midi(void) {
  cleanup();
  midi_menu(top_window);
}

// cppcheck-suppress constParameterCallback
static gboolean midi_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  (void)widget;
  (void)event;
  (void)data;
  open_submenu_from_main(MAIN_SUBMENU_MIDI);
  return TRUE;
}

#endif

void new_menu(void) {
  cancel_main_menu_restore();
  int col, row, maxrow;
  int _mode = vfo_get_tx_mode();
  if (sub_menu != NULL) {
    /* A directly opened submenu has no return callback yet.  Treat this
       explicit main-menu request as a transition back to the main menu. */
    if (opened_submenu == NULL) {
      opened_submenu = sub_menu;
      g_signal_connect_after(opened_submenu, "destroy",
                             G_CALLBACK(return_to_main_menu_cb), NULL);
    }
    if (!vfo_menu_close(sub_menu) && !noise_menu_close(sub_menu)) {
      gtk_window_close(GTK_WINDOW(sub_menu));
    }
    return;
  }
  if (main_menu == NULL) {
    main_menu = gtk_dialog_new();
    gtk_window_set_transient_for(GTK_WINDOW(main_menu), GTK_WINDOW(top_window));
    gtk_window_set_position(GTK_WINDOW(main_menu), GTK_WIN_POS_CENTER_ON_PARENT);
    win_set_bgcolor(main_menu, &mwin_bgcolor);
    GtkWidget *headerbar = gtk_header_bar_new();
    gtk_window_set_titlebar(GTK_WINDOW(main_menu), headerbar);
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(headerbar), TRUE);
    char _title[296];
    snprintf(_title, sizeof(_title), "%s - Menu [%s]", PGNAME, workdir);
    gtk_header_bar_set_title(GTK_HEADER_BAR(headerbar), _title);
    g_signal_connect(main_menu, "delete_event", G_CALLBACK(delete_event_cb), NULL);
    g_signal_connect(main_menu, "destroy", G_CALLBACK(destroy_cb), NULL);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(main_menu));
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_row_homogeneous(GTK_GRID(grid), FALSE);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    //
    // First row is reserved for Close/Restart/Exit
    //
    GtkWidget *close_b = gtk_button_new_with_label("Close");
    gtk_widget_set_name(close_b, "close_button");
    g_signal_connect(close_b, "clicked", G_CALLBACK(close_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), close_b, 0, 0, 2, 1);
    if (protocol == ORIGINAL_PROTOCOL) {
      restart_b = gtk_button_new_with_label("Restart Protocol P1");
    } else if (protocol == NEW_PROTOCOL) {
      restart_b = gtk_button_new_with_label("Restart Protocol P2");
    } else {
      restart_b = gtk_button_new_with_label("Restart Protocol");
    }
    gtk_widget_set_tooltip_text(restart_b,
                                "Restart / Reinitialize the current\nrunning OpenHPSDR Protocol");
    g_signal_connect(restart_b, "button-press-event", G_CALLBACK(restart_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), restart_b, 2, 0, 2, 1);
    GtkWidget *minimize_b = gtk_button_new_with_label("Iconify");
    g_signal_connect(minimize_b, "button-press-event", G_CALLBACK(minimize_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), minimize_b, 4, 0, 2, 1);
    //
    // Insert small separation between top column the the "many buttons"
    //
    GtkWidget *TopSeparator = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_size_request(TopSeparator, -1, 3);
    gtk_grid_attach(GTK_GRID(grid), TopSeparator, 0, 1, 6, 1);
    row = maxrow = 2;
    col = 0;
    //
    // First Column: Menus related to the Radio in general.
    //               Radio/Screen/Display/Meter/XVTR/Discovery
    //
    GtkWidget *radio_b = gtk_button_new_with_label("SDR Device");
    gtk_widget_set_tooltip_text(radio_b,
                                "Device specific Settings for your SDR Device");
    g_signal_connect(radio_b, "button-press-event", G_CALLBACK(radio_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), radio_b, col, row, 1, 1);
    row++;
    GtkWidget *screen_b = gtk_button_new_with_label("Screen");
    g_signal_connect(screen_b, "button-press-event", G_CALLBACK(screen_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), screen_b, col, row, 1, 1);
    row++;
    GtkWidget *display_b = gtk_button_new_with_label("Display");
    g_signal_connect(display_b, "button-press-event", G_CALLBACK(display_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), display_b, col, row, 1, 1);
    row++;
    GtkWidget *meter_b = gtk_button_new_with_label("Meter");
    g_signal_connect(meter_b, "button-press-event", G_CALLBACK(meter_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), meter_b, col, row, 1, 1);
    row++;
    GtkWidget *xvtr_b = gtk_button_new_with_label("XVTR");
    g_signal_connect(xvtr_b, "button-press-event", G_CALLBACK(xvtr_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), xvtr_b, col, row, 1, 1);
    row++;
    GtkWidget *discovery_b = gtk_button_new_with_label("Discovery");
    gtk_widget_set_tooltip_text(discovery_b,
                                "Configure SDR discovery and startup options");
    g_signal_connect(discovery_b, "button-press-event", G_CALLBACK(discovery_options_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), discovery_b, col, row, 1, 1);
    row++;
#ifdef SATURN
    if (have_saturn_xdma) { // only display on the xdma client
      GtkWidget *saturn_b = gtk_button_new_with_label("Saturn");
      g_signal_connect(saturn_b, "button-press-event", G_CALLBACK(saturn_cb), NULL);
      gtk_grid_attach(GTK_GRID(grid), saturn_b, col, row, 1, 1);
      row++;
    }
#endif
    // cppcheck-suppress knownConditionTrueFalse
    if (row > maxrow) { maxrow = row; }
    row = 2;
    col++;
    //
    // Second column: VFO-related menus
    //                FREQ, BAND, BStack, MODE, MEM
    //
    GtkWidget *vfo_b = gtk_button_new_with_label("VFO");
    g_signal_connect(vfo_b, "button-press-event", G_CALLBACK(vfo_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), vfo_b, col, row++, 1, 1);
    GtkWidget *band_b = gtk_button_new_with_label("Band");
    g_signal_connect(band_b, "button-press-event", G_CALLBACK(band_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), band_b, col, row++, 1, 1);
    GtkWidget *bstk_b = gtk_button_new_with_label("BandStack");
    g_signal_connect(bstk_b, "button-press-event", G_CALLBACK(bstk_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), bstk_b, col, row++, 1, 1);
    GtkWidget *mode_b = gtk_button_new_with_label("Mode");
    g_signal_connect(mode_b, "button-press-event", G_CALLBACK(mode_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), mode_b, col, row++, 1, 1);
    GtkWidget *store_b = gtk_button_new_with_label("Memory");
    g_signal_connect(store_b, "button-press-event", G_CALLBACK(store_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), store_b, col, row++, 1, 1);
    // cppcheck-suppress knownConditionTrueFalse
    if (row > maxrow) { maxrow = row; }
    row = 2;
    col++;
    //
    // Third column:  RX-related menus
    //                RX/Filter/Noise/AGC/Diversity
    //
    GtkWidget *rx_b = gtk_button_new_with_label("RX");
    g_signal_connect(rx_b, "button-press-event", G_CALLBACK(rx_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), rx_b, col, row, 1, 1);
    row++;
    GtkWidget *filter_b = gtk_button_new_with_label("RX Filter");
    g_signal_connect(filter_b, "button-press-event", G_CALLBACK(filter_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), filter_b, col, row, 1, 1);
    row++;
    GtkWidget *noise_b = gtk_button_new_with_label("Noise");
    g_signal_connect(noise_b, "button-press-event", G_CALLBACK(noise_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), noise_b, col, row, 1, 1);
    row++;
    GtkWidget *agc_b = gtk_button_new_with_label("AGC");
    g_signal_connect(agc_b, "button-press-event", G_CALLBACK(agc_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), agc_b, col, row, 1, 1);
    row++;
    if (RECEIVERS == 2 && n_adc > 1) {
      GtkWidget *diversity_b = gtk_button_new_with_label("Diversity");
      g_signal_connect(diversity_b, "button-press-event", G_CALLBACK(diversity_cb), NULL);
      gtk_grid_attach(GTK_GRID(grid), diversity_b, col, row, 1, 1);
      row++;
    }
    if (row > maxrow) { maxrow = row; }
    row = 2;
    col++;
    //
    // Fourth column:  TX-related menus
    //                 TX, PA, VOX, PS, CW
    //
    if (can_transmit) {
      GtkWidget *tx_b = gtk_button_new_with_label("TX");
      g_signal_connect(tx_b, "button-press-event", G_CALLBACK(tx_cb), NULL);
      gtk_grid_attach(GTK_GRID(grid), tx_b, col, row, 1, 1);
      row++;
      GtkWidget *pa_b = gtk_button_new_with_label("PA");
      g_signal_connect(pa_b, "button-press-event", G_CALLBACK(pa_cb), NULL);
      gtk_grid_attach(GTK_GRID(grid), pa_b, col, row, 1, 1);
      row++;
      GtkWidget *vox_b = gtk_button_new_with_label("VOX");
      g_signal_connect(vox_b, "button-press-event", G_CALLBACK(vox_cb), NULL);
      gtk_grid_attach(GTK_GRID(grid), vox_b, col, row, 1, 1);
      row++;
      if (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL) {
        GtkWidget *ps_b = gtk_button_new_with_label("PS");
        g_signal_connect(ps_b, "button-press-event", G_CALLBACK(ps_cb), NULL);
        gtk_grid_attach(GTK_GRID(grid), ps_b, col, row, 1, 1);
        row++;
      }
    }
    GtkWidget *cw_b = gtk_button_new_with_label("CW");
    g_signal_connect(cw_b, "button-press-event", G_CALLBACK(cw_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), cw_b, col, row, 1, 1);
    row++;
    if (row > maxrow) { maxrow = row; }
    row = 2;
    col++;
    //
    // Fifth column: Menus for RX and TX
    //               DSP, Equalizer, Meter, Ant, OC
    //
    GtkWidget *dsp_b = gtk_button_new_with_label("DSP");
    g_signal_connect(dsp_b, "button-press-event", G_CALLBACK(dsp_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), dsp_b, col, row, 1, 1);
    row++;
    GtkWidget *equalizer_b = gtk_button_new_with_label("WDSP EQ");
    if (_mode == modeDIGU || _mode == modeDIGL) {
      gtk_widget_set_sensitive(equalizer_b, FALSE);
    } else {
      gtk_widget_set_sensitive(equalizer_b, TRUE);
    }
    g_signal_connect(equalizer_b, "button-press-event", G_CALLBACK(equalizer_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), equalizer_b, col, row, 1, 1);
    row++;
    GtkWidget *ant_b = gtk_button_new_with_label("Ant");
    g_signal_connect(ant_b, "button-press-event", G_CALLBACK(ant_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), ant_b, col, row, 1, 1);
    if (protocol == NEW_PROTOCOL &&
        (device == NEW_DEVICE_HERMES || device == NEW_DEVICE_ANGELIA)) {
      row++;
      GtkWidget *ddc_b = gtk_button_new_with_label("P2 ADC/DDC");
      gtk_widget_set_tooltip_text(ddc_b, "Advanced Protocol 2 ADC/DDC assignment");
      g_signal_connect(ddc_b, "clicked", G_CALLBACK(ddc_cb), NULL);
      gtk_grid_attach(GTK_GRID(grid), ddc_b, col, row, 1, 1);
    }
    row++;
    if (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL) {
      GtkWidget *oc_b = gtk_button_new_with_label("OC Output");
      gtk_widget_set_tooltip_text(oc_b,
                                  "Open Collector Output\n"
                                  "(if supported by SDR device)");
      // gtk_widget_set_no_show_all(oc_b, hermes_mode == HERMES_MODE_BRICK);
      g_signal_connect(oc_b, "button-press-event", G_CALLBACK(oc_cb), NULL);
      gtk_grid_attach(GTK_GRID(grid), oc_b, col, row, 1, 1);
      /*
      if (hermes_mode == HERMES_MODE_BRICK) {
        gtk_widget_hide(oc_b);
      } else {
        gtk_widget_show(oc_b);
      }
      */
      row++;
    }
    GtkWidget *extras_b = gtk_button_new_with_label("Extras");
    g_signal_connect(extras_b, "button-press-event", G_CALLBACK(extras_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), extras_b, col, row, 1, 1);
    row++;
    if (row > maxrow) { maxrow = row; }
    row = 2;
    col++;
    //
    // Sixth column: Menus for controlling deskHPSDR
    //               Toolbar, RigCtl, MIDI, Encoders, Switches
    //
    GtkWidget *toolbar_b = gtk_button_new_with_label("Toolbar");
    g_signal_connect(toolbar_b, "button-press-event", G_CALLBACK(toolbar_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), toolbar_b, col, row, 1, 1);
    row++;
    GtkWidget *rigctl_b = gtk_button_new_with_label("CAT/TCI");
    g_signal_connect(rigctl_b, "button-press-event", G_CALLBACK(rigctl_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), rigctl_b, col, row, 1, 1);
    row++;
#ifdef MIDI
    GtkWidget *midi_b = gtk_button_new_with_label("MIDI");
    g_signal_connect(midi_b, "button-press-event", G_CALLBACK(midi_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), midi_b, col, row, 1, 1);
    row++;
#endif
    // cppcheck-suppress redundantAssignment
    row = maxrow;
    //
    // Insert small separation between the "many buttons" and the bottom row
    //
    GtkWidget *BotSeparator = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_size_request(BotSeparator, -1, 3);
    gtk_grid_attach(GTK_GRID(grid), BotSeparator, 0, row, 6, 1);
    row++;
    //
    // Last row: About and Iconify Button
    //
    GtkWidget *about_b = gtk_button_new_with_label("About");
    g_signal_connect(about_b, "button-press-event", G_CALLBACK(about_cb), NULL);
    gtk_grid_attach(GTK_GRID(grid), about_b, 2, row, 2, 1);
    gtk_container_add(GTK_CONTAINER(content), grid);
    gtk_widget_show_all(main_menu);
  } else {
    gtk_widget_destroy(main_menu);
    main_menu = NULL;
  }
}
