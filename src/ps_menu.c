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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wdsp.h>

#include "new_menu.h"
#include "radio.h"
#include "toolbar.h"
#include "transmitter.h"
#include "new_protocol.h"
#include "vfo.h"
#include "band.h"
#include "ext.h"
#include "message.h"
#include "sliders.h"
#include "version.h"
#include "main.h"

static GtkWidget *dialog = NULL;
static GtkWidget *feedback_l;
static GtkWidget *correcting_l;
static GtkWidget *get_pk;
static GtkWidget *set_pk;
static GtkWidget *tx_att;
static GtkWidget *tx_att_spin;
static GtkWidget *twotone_b = NULL;
static GtkWidget *noise_b = NULL;

static int running = 0;
static guint info_timer = 0;

#define AMPVIEW_MAX_SAMPLES 4096
#define AMPVIEW_CORRECTION_POINTS 512

static GtkWidget *ampview_dialog = NULL;
static GtkWidget *ampview_area = NULL;
static guint ampview_timer = 0;
static double ampview_x[AMPVIEW_MAX_SAMPLES];
static double ampview_ym[AMPVIEW_MAX_SAMPLES];
static double ampview_yc[AMPVIEW_MAX_SAMPLES];
static double ampview_ys[AMPVIEW_MAX_SAMPLES];
static double ampview_xm_cor[AMPVIEW_CORRECTION_POINTS];
static double ampview_ym_cor[AMPVIEW_CORRECTION_POINTS];
static double ampview_xa_cor[AMPVIEW_CORRECTION_POINTS];
static double ampview_ya_cor[AMPVIEW_CORRECTION_POINTS];
static int ampview_nsamps = 0;
static int ampview_cpts = 0;
static double ampview_phs_ref_deg = 0.0;
static int ampview_feedback_level = 0;
static int ampview_feedback_valid = 0;
static double ampview_getpk = 0.0;
static int ampview_correcting = 0;

#define INFO_SIZE 16

static void store_tx_att_for_current_band(void) {
  int tx_vfo = vfo_get_tx_vfo();
  BANDSETTINGS *bs = band_get_settings(vfo[tx_vfo].band);
  if (bs != NULL) {
    bs->ps_tx_att = transmitter->attenuation;
  }
}

static GtkWidget *entry[INFO_SIZE];

static void ps_off_on(void);

void ps_zero_att_warning_show(GtkWindow *parent) {
  if (!ps_zero_att_warning || transmitter->attenuation != 0) { return; }
  GtkWidget *msg = gtk_message_dialog_new(parent,
                                          GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                          GTK_MESSAGE_WARNING,
                                          GTK_BUTTONS_OK,
                                          NULL);
  gtk_message_dialog_set_markup(GTK_MESSAGE_DIALOG(msg),
                                "<span foreground=\"red\" weight=\"bold\" size=\"15pt\">PureSignal TX Attenuation</span>");
  char ps_warning_wtitle[64];
  char warning_text[512];
  snprintf(ps_warning_wtitle, sizeof(ps_warning_wtitle), "%s - WARNING", PGNAME);
  gtk_window_set_title(GTK_WINDOW(msg), ps_warning_wtitle);
  snprintf(warning_text, sizeof(warning_text),
           "TX attenuation is currently set very low (%d dB).\n\n"
           "Please verify that the PureSignal feedback level is appropriate or execute a new PS calibration.\n\n"
           "A feedback level that is too high may cause ADC overload.\n\n"
           "Note: External attenuation in the feedback path may make %d dB a valid setting.", (int)transmitter->attenuation,
           (int)transmitter->attenuation);
  gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(msg), "%s", warning_text);
  GtkWidget *check = gtk_check_button_new_with_label("Don't show this warning again");
  GtkWidget *area = gtk_message_dialog_get_message_area(GTK_MESSAGE_DIALOG(msg));
  gtk_box_pack_start(GTK_BOX(area), check, FALSE, FALSE, 6);
  gtk_widget_set_halign(check, GTK_ALIGN_CENTER);
  gtk_widget_show(check);
  gtk_dialog_run(GTK_DIALOG(msg));
  if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(check))) {
    ps_zero_att_warning = FALSE;
  }
  gtk_widget_destroy(msg);
}
static void twotone_cb(GtkWidget *widget, gpointer data);
static void noise_cb(GtkWidget *widget, gpointer data);

static void ampview_close(void) {
  if (ampview_timer > 0) {
    g_source_remove(ampview_timer);
    ampview_timer = 0;
  }
  if (ampview_dialog != NULL) {
    GtkWidget *tmp = ampview_dialog;
    ampview_dialog = NULL;
    ampview_area = NULL;
    gtk_widget_destroy(tmp);
  }
}

static gboolean ampview_delete_cb(GtkWidget *widget, GdkEvent *event, gpointer data) {
  (void)widget;
  (void)event;
  (void)data;
  ampview_close();
  return TRUE;
}

static void ampview_destroy_cb(GtkWidget *widget, gpointer data) {
  (void)widget;
  (void)data;
  if (ampview_timer > 0) {
    g_source_remove(ampview_timer);
    ampview_timer = 0;
  }
  ampview_dialog = NULL;
  ampview_area = NULL;
}

static void ampview_draw_text(cairo_t *cr, double x, double y, const char *text,
                              double size, double r, double g, double b) {
  cairo_set_source_rgb(cr, r, g, b);
  cairo_set_font_size(cr, size);
  cairo_move_to(cr, x, y);
  cairo_show_text(cr, text);
}

static double ampview_map_x(double value, double left, double width) {
  return left + width * fmin(fmax(value, 0.0), 1.0);
}

static double ampview_map_magnitude(double value, double top, double height) {
  return top + height * (1.0 - fmin(fmax(value, 0.0), 1.0));
}

static double ampview_map_phase(double value, double top, double height) {
  return top + height * (0.5 - fmin(fmax(value, -180.0), 180.0) / 360.0);
}

static void ampview_feedback_colour(int level, double *r, double *g, double *b) {
  if (level > 181) {
    *r = 0.0;
    *g = 0.35;
    *b = 1.0;
  } else if (level > 128) {
    *r = 0.20;
    *g = 0.85;
    *b = 0.30;
  } else if (level > 90) {
    *r = 1.0;
    *g = 0.85;
    *b = 0.0;
  } else {
    *r = 1.0;
    *g = 0.15;
    *b = 0.15;
  }
}

static void ampview_draw_grid(cairo_t *cr, double left, double top, double width, double height) {
  cairo_set_source_rgb(cr, 0.02, 0.02, 0.02);
  cairo_rectangle(cr, left, top, width, height);
  cairo_fill(cr);
  cairo_set_line_width(cr, 1.0);
  cairo_set_source_rgb(cr, 0.38, 0.38, 0.38);
  for (int i = 0; i <= 5; i++) {
    double x = left + width * (double)i / 5.0;
    double y = top + height * (double)i / 5.0;
    cairo_move_to(cr, x, top);
    cairo_line_to(cr, x, top + height);
    cairo_move_to(cr, left, y);
    cairo_line_to(cr, left + width, y);
  }
  cairo_stroke(cr);
  cairo_set_source_rgb(cr, 0.75, 0.75, 0.75);
  cairo_rectangle(cr, left, top, width, height);
  cairo_stroke(cr);
}

static gboolean ampview_draw_cb(GtkWidget *widget, cairo_t *cr, gpointer data) {
  (void)data;
  int width = gtk_widget_get_allocated_width(widget);
  int height = gtk_widget_get_allocated_height(widget);
  const double left = 92.0;
  const double right = 88.0;
  const double top = 42.0;
  const double bottom = 62.0;
  double graph_width = width - left - right;
  double graph_height = height - top - bottom;
  cairo_set_source_rgb(cr, 0.02, 0.02, 0.02);
  cairo_paint(cr);
  if (graph_width < 180.0 || graph_height < 140.0) {
    return FALSE;
  }
  ampview_draw_grid(cr, left, top, graph_width, graph_height);
  char wdsp_text[32];
  int wdsp_version = GetWDSPVersion();
  snprintf(wdsp_text, sizeof(wdsp_text), "WDSP Version: %d.%02d", wdsp_version / 100, wdsp_version % 100);
  ampview_draw_text(cr, left, 29.0, wdsp_text, 12.0, 0.90, 0.90, 0.90);
  if (ampview_feedback_valid) {
    double r;
    double g;
    double b;
    char feedback_text[48];
    ampview_feedback_colour(ampview_feedback_level, &r, &g, &b);
    snprintf(feedback_text, sizeof(feedback_text), "Feedback Level: %d", ampview_feedback_level);
    cairo_set_source_rgb(cr, r, g, b);
    cairo_set_line_width(cr, 1.5);
    cairo_rectangle(cr, left + graph_width - 168.0, 12.0, 168.0, 24.0);
    cairo_stroke(cr);
    ampview_draw_text(cr, left + graph_width - 158.0, 29.0, feedback_text, 12.0, r, g, b);
    char getpk_text[32];
    snprintf(getpk_text, sizeof(getpk_text), "GetPk: %.3f", ampview_getpk);
    ampview_draw_text(cr, left + graph_width - 278.0, 29.0, getpk_text, 12.0, 0.90, 0.90, 0.90);
    if (ampview_correcting) {
      ampview_draw_text(cr, left + graph_width - 382.0, 29.0, "Correcting", 12.0, 0.20, 0.85, 0.30);
    } else {
      ampview_draw_text(cr, left + graph_width - 382.0, 29.0, "Correcting", 12.0, 1.00, 0.15, 0.15);
    }
  }
  /* Axis labels and values: magnitude on the left, phase on the right. */
  ampview_draw_text(cr, left + graph_width * 0.5 - 42.0, height - 18.0,
                    "Input Magnitude", 11.0, 0.95, 0.70, 0.65);
  ampview_draw_text(cr, 18.0, top + graph_height * 0.5,
                    "Magnitude", 11.0, 0.95, 0.70, 0.65);
  ampview_draw_text(cr, width - 48.0, top + graph_height * 0.5,
                    "Phase", 11.0, 0.95, 0.70, 0.65);
  for (int i = 0; i <= 5; i++) {
    char label[24];
    double frac = (double)i / 5.0;
    double x = left + graph_width * frac;
    double y = top + graph_height * (1.0 - frac);
    snprintf(label, sizeof(label), "%.1f", frac);
    ampview_draw_text(cr, x - 8.0, top + graph_height + 18.0,
                      label, 10.0, 0.95, 0.70, 0.65);
    ampview_draw_text(cr, left - 34.0, y + 4.0,
                      label, 10.0, 0.95, 0.70, 0.65);
    snprintf(label, sizeof(label), "%d", -180 + i * 72);
    ampview_draw_text(cr, left + graph_width + 10.0, top + graph_height * (1.0 - frac) + 4.0,
                      label, 10.0, 0.95, 0.70, 0.65);
  }
  /* Reference lines used by Thetis AmpView: unity magnitude and zero phase. */
  cairo_set_line_width(cr, 1.0);
  cairo_set_source_rgb(cr, 0.65, 0.65, 0.65);
  cairo_move_to(cr, left, top + graph_height);
  cairo_line_to(cr, left + graph_width, top);
  cairo_stroke(cr);
  cairo_set_source_rgb(cr, 0.45, 0.45, 0.45);
  cairo_set_dash(cr, (double[]) {4.0, 4.0}, 2, 0.0);
  cairo_move_to(cr, left, top + graph_height * 0.5);
  cairo_line_to(cr, left + graph_width, top + graph_height * 0.5);
  cairo_stroke(cr);
  cairo_set_dash(cr, NULL, 0, 0.0);
  if (ampview_nsamps > 0) {
    /* Amplifier magnitude: input magnitude versus measured output magnitude. */
    cairo_set_source_rgb(cr, 0.20, 0.65, 1.00);
    for (int i = 0; i < ampview_nsamps; i++) {
      double output = ampview_ym[i] * ampview_x[i];
      double px = ampview_map_x(output, left, graph_width);
      double py = ampview_map_magnitude(ampview_x[i], top, graph_height);
      cairo_rectangle(cr, px, py, 1.4, 1.4);
    }
    cairo_fill(cr);
    /* Amplifier phase, derived from the measured cosine/sine components. */
    cairo_set_source_rgb(cr, 1.00, 0.80, 0.15);
    for (int i = 0; i < ampview_nsamps; i++) {
      double phase = atan2(ampview_ys[i], ampview_yc[i]) * 180.0 / M_PI - ampview_phs_ref_deg;
      while (phase > 180.0) { phase -= 360.0; }
      while (phase < -180.0) { phase += 360.0; }
      double px = ampview_map_x(ampview_x[i], left, graph_width);
      double py = ampview_map_phase(phase, top, graph_height);
      cairo_rectangle(cr, px, py, 1.4, 1.4);
    }
    cairo_fill(cr);
  }
  if (ampview_cpts > 1) {
    /* Magnitude correction. ym_cor is correction gain, not output magnitude. */
    cairo_set_source_rgb(cr, 0.95, 0.20, 0.35);
    cairo_set_line_width(cr, 1.4);
    for (int i = 0; i < ampview_cpts; i++) {
      double magnitude = ampview_ym_cor[i] * ampview_xm_cor[i];
      double px = ampview_map_x(ampview_xm_cor[i], left, graph_width);
      double py = ampview_map_magnitude(magnitude, top, graph_height);
      if (i == 0) { cairo_move_to(cr, px, py); }
      else { cairo_line_to(cr, px, py); }
    }
    cairo_stroke(cr);
    /* WDSP 2.x already supplies an unwrapped and zero-referenced phase correction. */
    cairo_set_source_rgb(cr, 0.20, 0.85, 0.30);
    for (int i = 0; i < ampview_cpts; i++) {
      double px = ampview_map_x(ampview_xa_cor[i], left, graph_width);
      double py = ampview_map_phase(ampview_ya_cor[i], top, graph_height);
      if (i == 0) { cairo_move_to(cr, px, py); }
      else { cairo_line_to(cr, px, py); }
    }
    cairo_stroke(cr);
  }
  /* Compact legend matching Thetis terminology. */
  double legend_x = left + graph_width - 205.0;
  double legend_y = top + graph_height - 72.0;
  cairo_set_line_width(cr, 2.0);
  cairo_set_source_rgb(cr, 0.20, 0.65, 1.00);
  cairo_move_to(cr, legend_x, legend_y);
  cairo_line_to(cr, legend_x + 22.0, legend_y);
  cairo_stroke(cr);
  ampview_draw_text(cr, legend_x + 28.0, legend_y + 4.0, "Mag Amp", 10.0, 0.85, 0.85, 0.85);
  cairo_set_source_rgb(cr, 0.95, 0.20, 0.35);
  cairo_move_to(cr, legend_x + 102.0, legend_y);
  cairo_line_to(cr, legend_x + 124.0, legend_y);
  cairo_stroke(cr);
  ampview_draw_text(cr, legend_x + 130.0, legend_y + 4.0, "Mag Corr", 10.0, 0.85, 0.85, 0.85);
  cairo_set_source_rgb(cr, 1.00, 0.80, 0.15);
  cairo_move_to(cr, legend_x, legend_y + 28.0);
  cairo_line_to(cr, legend_x + 22.0, legend_y + 28.0);
  cairo_stroke(cr);
  ampview_draw_text(cr, legend_x + 28.0, legend_y + 32.0, "Phs Amp", 10.0, 0.85, 0.85, 0.85);
  cairo_set_source_rgb(cr, 0.20, 0.85, 0.30);
  cairo_move_to(cr, legend_x + 102.0, legend_y + 28.0);
  cairo_line_to(cr, legend_x + 124.0, legend_y + 28.0);
  cairo_stroke(cr);
  ampview_draw_text(cr, legend_x + 130.0, legend_y + 32.0, "Phs Corr", 10.0, 0.85, 0.85, 0.85);
  char status[128];
  snprintf(status, sizeof(status), "Samples: %d   Correction points: %d   Phase reference: %.1f deg",
           ampview_nsamps, ampview_cpts, ampview_phs_ref_deg);
  ampview_draw_text(cr, left, height - 4.0, status, 10.0, 0.78, 0.78, 0.78);
  return FALSE;
}

static gboolean ampview_update_cb(gpointer data) {
  (void)data;
  if (ampview_dialog == NULL || ampview_area == NULL) {
    ampview_timer = 0;
    return G_SOURCE_REMOVE;
  }
  tx_ps_getdisp(transmitter, ampview_x, ampview_ym, ampview_yc, ampview_ys,
                ampview_xm_cor, ampview_ym_cor, ampview_xa_cor, ampview_ya_cor,
                &ampview_nsamps, &ampview_cpts, &ampview_phs_ref_deg);
  if (transmitter->puresignal) {
    int info[INFO_SIZE];
    tx_ps_getinfo(transmitter, info);
    ampview_feedback_level = info[4];
    ampview_getpk = tx_ps_getmx(transmitter);
    ampview_correcting = info[14];
    ampview_feedback_valid = 1;
  } else {
    ampview_feedback_valid = 0;
  }
  if (ampview_nsamps < 0 || ampview_nsamps > AMPVIEW_MAX_SAMPLES) { ampview_nsamps = 0; }
  if (ampview_cpts < 0 || ampview_cpts > AMPVIEW_CORRECTION_POINTS) { ampview_cpts = 0; }
  gtk_widget_queue_draw(ampview_area);
  return G_SOURCE_CONTINUE;
}

static void ampview_cb(GtkWidget *widget, gpointer data) {
  (void)widget;
  GtkWindow *parent = GTK_WINDOW(data);
  if (ampview_dialog != NULL) {
    gtk_window_present(GTK_WINDOW(ampview_dialog));
    return;
  }
  char _wtitle[64];
  snprintf(_wtitle, sizeof(_wtitle), "%s by DL1BZ %s - Pure Signal AmpView", PGNAME, build_version);
  ampview_dialog = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_window_set_title(GTK_WINDOW(ampview_dialog), _wtitle);
  int ampview_height = 650;
  if (ampview_height > display_height - 50) { ampview_height = display_height - 50; }
  gtk_window_set_default_size(GTK_WINDOW(ampview_dialog), 1000, ampview_height);
  gtk_window_set_transient_for(GTK_WINDOW(ampview_dialog), parent);
  // gtk_window_set_position(GTK_WINDOW(ampview_dialog), GTK_WIN_POS_CENTER_ON_PARENT);
  gtk_window_set_destroy_with_parent(GTK_WINDOW(ampview_dialog), TRUE);
  win_set_bgcolor(ampview_dialog, &mwin_bgcolor);
  g_signal_connect(ampview_dialog, "delete-event", G_CALLBACK(ampview_delete_cb), NULL);
  g_signal_connect(ampview_dialog, "destroy", G_CALLBACK(ampview_destroy_cb), NULL);
  ampview_area = gtk_drawing_area_new();
  gtk_widget_set_size_request(ampview_area, 700, 520);
  g_signal_connect(ampview_area, "draw", G_CALLBACK(ampview_draw_cb), NULL);
  gtk_container_add(GTK_CONTAINER(ampview_dialog), ampview_area);
  gtk_widget_show_all(ampview_dialog);
  ampview_update_cb(NULL);
  ampview_timer = g_timeout_add(100, ampview_update_cb, NULL);
}

static void cleanup(void) {
  if (dialog != NULL) {
    GtkWidget *tmp = dialog;
    dialog = NULL;
    //
    // Let PS thread terminate before destroying dialog
    //
    running = 0;
    if (info_timer > 0) {
      g_source_remove(info_timer);
      info_timer = 0;
    }
    ampview_close();
    usleep(200000);
    if (transmitter->twotone) {
      tx_set_twotone(transmitter, 0);
    }
    if (transmitter->noise) {
      tx_set_noise(transmitter, 0);
    }
    twotone_b = NULL;
    noise_b = NULL;
    gtk_widget_destroy(tmp);
    sub_menu = NULL;
    active_menu  = NO_MENU;
    radio_save_state();
  }
}

static void close_cb(GtkButton *button, gpointer data) {
  (void)button;
  (void)data;
  radio_mox_update(0);
  cleanup();
}

static gboolean delete_event_cb(GtkWidget *widget, GdkEvent *event, gpointer data) {
  (void)widget;
  (void)event;
  (void)data;
  radio_mox_update(0);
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

static void att_spin_cb(GtkWidget *widget, gpointer data) {
  if (transmitter->auto_on) {
    //
    // The automatic calibration loop updates the spin button to reflect
    // the new attenuation. The required P2 packets are scheduled there.
    //
    return;
  }
  transmitter->attenuation = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(widget));
  store_tx_att_for_current_band();
  schedule_transmit_specific();
  schedule_high_priority();
}

// Diagnostic adjustment of TX/feedback alignment (stored in nanoseconds).
// Apply without resetting PureSignal so successive calibrations can be compared.
static void ps_tx_delay_cb(GtkSpinButton *spin, gpointer data) {
  (void)data;
  double delay_ns = gtk_spin_button_get_value(spin);
  if (delay_ns == transmitter->ps_ampdelay) { return; }
  transmitter->ps_ampdelay = delay_ns;
  tx_ps_setparams(transmitter);
}

static void setpk_cb(GtkWidget *widget, gpointer data) {
  double newpk = -1.0;
  char text[16];
  sscanf(gtk_entry_get_text(GTK_ENTRY(widget)), "%lf", &newpk);
  if (newpk > 0.01 && newpk < 1.01 && fabs(newpk - transmitter->ps_setpk) > 0.001) {
    transmitter->ps_setpk = newpk;
    tx_ps_setparams(transmitter);
    ps_off_on();
  }
  // Display new value
  snprintf(text, sizeof(text), "%6.3f", transmitter->ps_setpk);
  gtk_entry_set_text(GTK_ENTRY(set_pk), text);
}

// Commit SetPk when leaving the entry, just as when pressing Enter.
static gboolean setpk_focus_out_cb(GtkWidget *widget, GdkEventFocus *event, gpointer data) {
  (void)event;
  setpk_cb(widget, data);
  return FALSE;
}

static void clear_fields(void) {
  //
  // This clears most of the text fields and puts
  // the "Feedback" and "Correcting" string in black colour.
  // This will not be re-coloured until a new valid calibration
  // has taken place.
  // This is called when disabling PS, but also when starting a PS calibration.
  // In the latter case, the fields stay cleared until the first successful "new"
  // calibration result is obtained.
  //
  if (dialog == NULL) {
    // e.g. doing a PS calibration and PS menu is not open
    return;
  }
  gtk_label_set_markup(GTK_LABEL(feedback_l), "<span color='black'>Feedback Lvl</span>");
  gtk_label_set_markup(GTK_LABEL(correcting_l), "<span color='black'>Correcting</span>");
  for (int i = 0; i < INFO_SIZE; i++) {
    if (entry[i] != NULL) {
      gtk_entry_set_text(GTK_ENTRY(entry[i]), "");
    }
  }
  gtk_entry_set_text(GTK_ENTRY(get_pk), "");
  gtk_entry_set_text(GTK_ENTRY(tx_att), "");
}

//
// This is called periodically while a PS calibration source
// (Two Tone or Noise) is active. If running PURESIGNAL
// with Auto Attenuate, this thread will adjust the TX-ATT
// value. This thread also
// updates the PS status. If PS is not enabled,
// this is essentially a no-op.
//
int ps_calibration_timer(gpointer arg) {
  guint *timer = (guint *) arg;
  static int state = -1;
  static gint last_hl2_ovf_events = 0;
  static gint64 last_ovf_adjust_us = 0;
  if (!transmitter->twotone && !transmitter->noise) {
    state = -1;
    last_hl2_ovf_events = g_atomic_int_get(&hl2_adc0_ovf_events);
    last_ovf_adjust_us = 0;
    *timer = 0;
    return G_SOURCE_REMOVE;
  }
  if (state < 0) {
    //
    // Initialized PS calibration
    //
    state = 1;          // start with PS reset
    last_hl2_ovf_events = g_atomic_int_get(&hl2_adc0_ovf_events);
    last_ovf_adjust_us = 0;
    clear_fields();     // clear all data until the next calibration has been done
  }
  if (transmitter->puresignal) {
    int tx_att_min;
    int tx_att_max;
    static int old4 = -1;
    static int count = 0;
    int info[INFO_SIZE];
    if (device == DEVICE_HERMES_LITE2) {
      tx_att_min = -29;
      tx_att_max = 31;
    } else {
      tx_att_min = 0;
      tx_att_max = 31;
    }
    tx_ps_getinfo(transmitter, info);
    //
    // newcal is set if the feedback level changed, or if it stayed
    // constant for more than 10 timer cycles. A new calibration alone
    // is not sufficient: info[4] may still describe the feedback level
    // from before the most recent TX attenuation change.
    //
    int newcal = 0;
    if (info[4] != old4 || count > 10) {
      old4 = info[4];
      newcal = 1;
      count = 0;
    } else {
      count++;
    }
    if (!transmitter->auto_on) {
      // Force an immediate feedback evaluation when Auto Attenuate is
      // enabled again, without coupling the PS reset/resume state machine
      // to Auto Attenuate.
      old4 = -1;
      count = 0;
    }
    // P1 reports hardware ADC0 clipping independently of the WDSP feedback
    // level.  Use an atomic event counter: the panadapter clears adc0_p_ovl
    // and must not be able to consume an overflow before PS sees it.
    // Do not use the RX-only RxPGA auto-gain path here.
    if (device == DEVICE_HERMES_LITE2) {
      gint events = g_atomic_int_get(&hl2_adc0_ovf_events);
      if (state == 0 && transmitter->auto_on && radio_is_transmitting()
          && events != last_hl2_ovf_events) {
        gint64 now_us = g_get_monotonic_time();
        if (last_ovf_adjust_us == 0 || now_us - last_ovf_adjust_us >= 500000) {
          int new_att = transmitter->attenuation + 6;
          if (new_att > tx_att_max) { new_att = tx_att_max; }
          last_hl2_ovf_events = events;
          last_ovf_adjust_us = now_us;
          if (new_att != transmitter->attenuation) {
            transmitter->attenuation = new_att;
            store_tx_att_for_current_band();
            schedule_high_priority();
            schedule_transmit_specific();
            // Discard the pre-adjustment WDSP feedback level and recalibrate.
            old4 = -1;
            count = 0;
            state = 1;
            return G_SOURCE_CONTINUE;
          }
        }
      } else if (!transmitter->auto_on || !radio_is_transmitting()) {
        last_hl2_ovf_events = events;
        last_ovf_adjust_us = 0;
      }
    }
    switch (state) {
    case 0:
      //
      // PureSignal calibration must run independently of Auto Attenuate.
      // Auto Attenuate only changes the hardware attenuation after a new
      // calibration result; it must not gate the PS reset/resume sequence.
      //
      if (transmitter->auto_on && newcal
          && ((info[4] > 155 && transmitter->attenuation < tx_att_max)
              || (info[4] < 150 && transmitter->attenuation > tx_att_min))) {
        int delta_att;
        int new_att;
        if (info[4] > 275) {
          // If signal is very strong, increase attenuation by 15 dB
          // Note the value is limited to about 300-350 due to ADC clipping/IQ overflow,
          // so the feedback level might be much stronger than indicated here
          delta_att = 15;
          if (transmitter->attenuation < -15) { delta_att += 15; }
        } else if (info[4] < 25) {
          // If signal is very weak, decrease attenuation by 15 dB
          delta_att = -15;
        } else {
          // calculate new delta, this mostly succeeds in one step
          delta_att = (int) lround(20.0 * log10((double) info[4] / 152.293));
        }
        new_att = transmitter->attenuation + delta_att;
        // keep new value of attenuation in allowed range
        if (new_att < tx_att_min) { new_att = tx_att_min; }
        if (new_att > tx_att_max) { new_att = tx_att_max; }
        // A PS reset is only necessary if the attenuation has actually changed.
        // First update the hardware attenuation, then reset and resume PS in the
        // following timer steps.
        if (transmitter->attenuation != new_att) {
          transmitter->attenuation = new_att;
          store_tx_att_for_current_band();
          schedule_high_priority();
          schedule_transmit_specific();
          state = 1;
        }
      }
      break;
    case 1:
      // Perform a PS reset and proceed to a PS restart.
      state = 2;
      tx_ps_reset(transmitter);
      break;
    case 2:
      // Perform a PS restart and proceed to the calibration loop.
      state = 0;
      tx_ps_resume(transmitter);
      break;
    }
  }
  return G_SOURCE_CONTINUE;
}

//
// This is called periodically so it must be a state machine.
// If this thread is activated without the PS menu being
// active, then no menu elements are accessed.
//
static int info_thread(gpointer arg) {
  int info[INFO_SIZE];
  if (!running) {
    return G_SOURCE_REMOVE;
  }
  if (transmitter->puresignal) {
    gchar label[20];
    double pk;
    static int old5 = 0;  // used to detect an increase of the calibration count
    static int old14 = 0; // used to detect change of "Correcting" status
    tx_ps_getinfo(transmitter, info);
    pk = tx_ps_getmx(transmitter);
    //
    // Set newcal if there is a new calibration
    // Set newcorr if "Correcting" status changed
    //
    int newcal = 0;
    int newcorr = 0;
    if (info[5] !=  old5) {
      old5 = info[5];
      newcal = 1;
    }
    if (info[14] != old14) {
      old14 = info[14];
      newcorr = 1;
    }
    if (newcal) {
      if (info[4] > 181)  {
        gtk_label_set_markup(GTK_LABEL(feedback_l), "<span color='blue'>Feedback Lvl</span>");
      } else if (info[4] > 128)  {
        gtk_label_set_markup(GTK_LABEL(feedback_l), "<span color='green'>Feedback Lvl</span>");
      } else if (info[4] > 90)  {
        gtk_label_set_markup(GTK_LABEL(feedback_l), "<span color='yellow'>Feedback Lvl</span>");
      } else {
        gtk_label_set_markup(GTK_LABEL(feedback_l), "<span color='red'>Feedback Lvl</span>");
      }
    }
    if (newcorr) {
      if (info[14] == 0) {
        gtk_label_set_markup(GTK_LABEL(correcting_l), "<span color='red'>Correcting</span>");
      } else {
        gtk_label_set_markup(GTK_LABEL(correcting_l), "<span color='green'>Correcting</span>");
      }
    }
    //
    // Print PS status into the text boxes (if they exist)
    //
    for (int i = 0; i < INFO_SIZE; i++) {
      if (entry[i] == NULL) { continue; }
      snprintf(label, 20, "%d", info[i]);
      //
      // Translate PS state variable into human-readable string
      //
      if (i == 15) {
        switch (info[15]) {
        case 0:
          g_strlcpy(label, "RESET", 20);
          break;
        case 1:
          g_strlcpy(label, "WAIT", 20);
          break;
        case 2:
          g_strlcpy(label, "MOXDELAY", 20);
          break;
        case 3:
          g_strlcpy(label, "SETUP", 20);
          break;
        case 4:
          g_strlcpy(label, "COLLECT", 20);
          break;
        case 5:
          g_strlcpy(label, "MOXCHECK", 20);
          break;
        case 6:
          g_strlcpy(label, "CALC", 20);
          break;
        case 7:
          g_strlcpy(label, "DELAY", 20);
          break;
        case 8:
          g_strlcpy(label, "STAYON", 20);
          break;
        case 9:
          g_strlcpy(label, "TURNON", 20);
          break;
        }
      }
      gtk_entry_set_text(GTK_ENTRY(entry[i]), label);
    }
    snprintf(label, 20, "%d", transmitter->attenuation);
    gtk_entry_set_text(GTK_ENTRY(tx_att), label);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(tx_att_spin), (double) transmitter->attenuation);
    snprintf(label, 20, "%6.3f", pk);
    gtk_entry_set_text(GTK_ENTRY(get_pk), label);
  }
  return G_SOURCE_CONTINUE;
}

//
// Restart PS:
// PS reset, wait 100 msec, PS resume
//
static void ps_off_on(void) {
  if (transmitter->puresignal) {
    tx_ps_reset(transmitter);
    usleep(100000);
    tx_ps_resume(transmitter);
  }
}

//
// select route for PS feedback signal.
//
static void ps_ant_cb(GtkWidget *widget, gpointer data) {
  int val = gtk_combo_box_get_active(GTK_COMBO_BOX(widget));
  switch (val) {
  case 0:
    receiver[PS_RX_FEEDBACK]->alex_antenna = 0;
    break;
  case 1:
    receiver[PS_RX_FEEDBACK]->alex_antenna = 6;
    break;
  case 2:
    receiver[PS_RX_FEEDBACK]->alex_antenna = 7;
    break;
  }
  schedule_high_priority();
}

static void enable_cb(GtkWidget *widget, gpointer data) {
  if (can_transmit) {
    int val = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
    if (val && !transmitter->puresignal) {
      ps_zero_att_warning_show(GTK_WINDOW(dialog));
    }
    clear_fields();
    tx_ps_onoff(transmitter, val);
    if (val) {
      if (transmitter->auto_on) {
        char label[16];
        snprintf(label, 16, "%d", transmitter->attenuation);
        gtk_entry_set_text(GTK_ENTRY(tx_att), label);
        gtk_widget_show(tx_att);
        gtk_widget_hide(tx_att_spin);
      } else {
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(tx_att_spin), (double) transmitter->attenuation);
        gtk_widget_show(tx_att_spin);
        gtk_widget_hide(tx_att);
      }
    } else {
      gtk_widget_hide(tx_att_spin);
      gtk_widget_show(tx_att);
      gtk_entry_set_text(GTK_ENTRY(tx_att), "");
    }
    update_slider_ps_btn();
  }
}



static void oneshot_cb(GtkWidget *widget, gpointer data) {
  transmitter->ps_oneshot = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  tx_ps_setparams(transmitter);
  ps_off_on();
}


static void tolerance_mode_cb(GtkComboBox *combo, gpointer data) {
  int mode = gtk_combo_box_get_active(combo);
  if (mode < 0 || mode > 2 || mode == transmitter->ps_tolerance_mode) {
    return;
  }
  transmitter->ps_tolerance_mode = mode;
  tx_ps_setparams(transmitter);
  ps_off_on();
}


static void auto_cb(GtkWidget *widget, gpointer data) {
  transmitter->auto_on = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  if (transmitter->puresignal) {
    if (transmitter->auto_on) {
      //
      // automatic attenuation switched on:
      // hide spin-box for manual attenuation
      // show text field for automatic attenuation
      //
      char label[16];
      snprintf(label, 16, "%d", transmitter->attenuation);
      gtk_entry_set_text(GTK_ENTRY(tx_att), label);
      gtk_widget_show(tx_att);
      gtk_widget_hide(tx_att_spin);
    } else {
      //
      // automatic attenuation switched off:
      // show spin-box for manual attenuation
      // hide text field for automatic attenuation
      // set attenuation to value stored in spin button
      //
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(tx_att_spin), (double) transmitter->attenuation);
      gtk_widget_show(tx_att_spin);
      gtk_widget_hide(tx_att);
    }
  } else {
    gtk_widget_show(tx_att);
    gtk_widget_hide(tx_att_spin);
    gtk_entry_set_text(GTK_ENTRY(tx_att), "");
  }
}

static gboolean resume_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  // Set the attenuation to zero if auto-adjusting and resuming.
  // A very high attenuation value here could lead to no PS calculation
  // done in WDSP, and hence no attenuation adjustment.
  // If not auto-adjusting, do not change attenuation value.
  if (transmitter->puresignal) {
    if ((transmitter->twotone || transmitter->noise) && transmitter->auto_on) {
      transmitter->attenuation = 0;
      store_tx_att_for_current_band();
      gtk_spin_button_set_value(GTK_SPIN_BUTTON(tx_att_spin), (double) transmitter->attenuation);
      schedule_high_priority();
      schedule_transmit_specific();
    }
    tx_ps_resume(transmitter);
  }
  return TRUE;
}

static void feedback_cb(GtkWidget *widget, gpointer data) {
  transmitter->feedback = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
}

// cppcheck-suppress constParameterCallback
static gboolean reset_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  if (event->type != GDK_BUTTON_PRESS) {
    return TRUE;
  }
  if (transmitter->puresignal) {
    tx_ps_reset(transmitter);
  }
  return TRUE;
}

static void twotone_cb(GtkWidget *widget, gpointer data) {
  (void)data;
  int state = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  if (state && noise_b != NULL &&
      gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(noise_b))) {
    g_signal_handlers_block_by_func(noise_b, G_CALLBACK(noise_cb), NULL);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(noise_b), FALSE);
    g_signal_handlers_unblock_by_func(noise_b, G_CALLBACK(noise_cb), NULL);
  }
  tx_set_twotone(transmitter, state);
}

static void noise_cb(GtkWidget *widget, gpointer data) {
  (void)data;
  int state = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(widget));
  if (state && twotone_b != NULL &&
      gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(twotone_b))) {
    g_signal_handlers_block_by_func(twotone_b, G_CALLBACK(twotone_cb), NULL);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(twotone_b), FALSE);
    g_signal_handlers_unblock_by_func(twotone_b, G_CALLBACK(twotone_cb), NULL);
  }
  tx_set_noise(transmitter, state);
}

static void noise_level_cb(GtkWidget *widget, gpointer data) {
  (void)data;
  tx_set_noise_level(transmitter, gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(widget)));
}

void ps_menu(GtkWidget *parent) {
  if (dialog != NULL) {
    gtk_window_present(GTK_WINDOW(dialog));
    return;
  }
  int i;
  char text[16];
  dialog = gtk_dialog_new();
  gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(parent));
  gtk_window_set_position(GTK_WINDOW(dialog), GTK_WIN_POS_CENTER_ON_PARENT);
  win_set_bgcolor(dialog, &mwin_bgcolor);
  GtkWidget *headerbar = gtk_header_bar_new();
  gtk_window_set_titlebar(GTK_WINDOW(dialog), headerbar);
  gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(headerbar), TRUE);
  char _title[32];
  snprintf(_title, sizeof(_title), "%s - Pure Signal", PGNAME);
  gtk_header_bar_set_title(GTK_HEADER_BAR(headerbar), _title);
  g_signal_connect(dialog, "delete_event", G_CALLBACK(delete_event_cb), NULL);
  g_signal_connect(dialog, "destroy", G_CALLBACK(destroy_cb), NULL);
  GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_column_spacing(GTK_GRID(grid), 5);
  gtk_grid_set_row_spacing(GTK_GRID(grid), 5);
  int row = 0;
  int col = 0;
  GtkWidget *close_b = gtk_button_new_with_label("Close");
  gtk_widget_set_name(close_b, "close_button");
  g_signal_connect(close_b, "clicked", G_CALLBACK(close_cb), NULL);
  gtk_grid_attach(GTK_GRID(grid), close_b, col, row, 1, 1);
  gtk_widget_set_name(close_b, "close_button");
  col++;
  noise_b = gtk_toggle_button_new_with_label("Noise");
  gtk_widget_set_name(noise_b, "small_toggle_button");
  gtk_widget_set_tooltip_text(noise_b,
                              "Transmit band-limited Gaussian noise at the selected generator level.\n"
                              "Use short test periods because the average PA power is high.");
  gtk_widget_show(noise_b);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(noise_b), transmitter->noise);
  gtk_grid_attach(GTK_GRID(grid), noise_b, col, row, 1, 1);
  g_signal_connect(noise_b, "toggled", G_CALLBACK(noise_cb), NULL);
  col++;
  GtkWidget *noise_level = gtk_spin_button_new_with_range(-12.0, 3.0, 1.0);
  gtk_widget_set_name(noise_level, "small_button");
  gtk_entry_set_width_chars(GTK_ENTRY(noise_level), 3);
  gtk_entry_set_max_width_chars(GTK_ENTRY(noise_level), 3);
  gtk_widget_set_hexpand(noise_level, FALSE);
  gtk_widget_set_halign(noise_level, GTK_ALIGN_START);
  gtk_spin_button_set_digits(GTK_SPIN_BUTTON(noise_level), 0);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(noise_level), (double) transmitter->noise_level_db);
  gtk_widget_set_tooltip_text(noise_level,
                              "Gaussian noise generator level in dB (-12 to +3 dB).\n"
                              "Changes take effect immediately while Noise is active.");
  // gtk_widget_set_size_request(noise_level, 40, -1);
  gtk_grid_attach(GTK_GRID(grid), noise_level, col, row, 1, 1);
  g_signal_connect(noise_level, "value-changed", G_CALLBACK(noise_level_cb), NULL);
  col += 3;
  GtkWidget *ampview_b = gtk_button_new_with_label("AmpView");
  gtk_widget_set_name(ampview_b, "small_button");
  gtk_widget_set_tooltip_text(ampview_b,
                              "Show the PureSignal amplifier AM/AM and AM/PM characteristics.");
  gtk_widget_set_size_request(ampview_b, 80, -1);
  // gtk_widget_set_margin_start(ampview_b, 0);
  // gtk_widget_set_margin_end(ampview_b, 0);
  gtk_grid_attach(GTK_GRID(grid), ampview_b, col, row, 1, 1);
  g_signal_connect(ampview_b, "clicked", G_CALLBACK(ampview_cb), dialog);
  row++;
  col = 0;
  GtkWidget *enable_b = gtk_check_button_new_with_label("Enable PS");
  gtk_widget_set_name(enable_b, "boldlabel");
  gtk_widget_set_tooltip_text(enable_b, "Enable PureSignal [ADP = Adaptive Predistortion]");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(enable_b), transmitter->puresignal);
  gtk_grid_attach(GTK_GRID(grid), enable_b, col, row, 1, 1);
  g_signal_connect(enable_b, "toggled", G_CALLBACK(enable_cb), NULL);
  col++;
  twotone_b = gtk_toggle_button_new_with_label("Two Tone");
  gtk_widget_set_name(twotone_b, "small_toggle_button");
  gtk_widget_show(twotone_b);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(twotone_b), transmitter->twotone);
  gtk_grid_attach(GTK_GRID(grid), twotone_b, col, row, 1, 1);
  g_signal_connect(twotone_b, "toggled", G_CALLBACK(twotone_cb), NULL);
  col++;
  GtkWidget *auto_b = gtk_check_button_new_with_label("Auto Attenuate");
  gtk_widget_set_name(auto_b, "boldlabel");
  gtk_widget_set_tooltip_text(auto_b, "Automatically adjusts TX attenuation during PS calibration (Two Tone or Noise).");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(auto_b), transmitter->auto_on);
  gtk_grid_attach(GTK_GRID(grid), auto_b, col, row, 1, 1);
  g_signal_connect(auto_b, "toggled", G_CALLBACK(auto_cb), NULL);
  col++;
  GtkWidget *reset_b = gtk_button_new_with_label("OFF");
  gtk_widget_show(reset_b);
  gtk_grid_attach(GTK_GRID(grid), reset_b, col, row, 1, 1);
  g_signal_connect(reset_b, "button-press-event", G_CALLBACK(reset_cb), NULL);
  col++;
  GtkWidget *resume_b = gtk_button_new_with_label("Restart");
  gtk_grid_attach(GTK_GRID(grid), resume_b, col, row, 1, 1);
  g_signal_connect(resume_b, "button-press-event", G_CALLBACK(resume_cb), NULL);
  col++;
  GtkWidget *feedback_b = gtk_toggle_button_new_with_label("MON");
  gtk_widget_set_name(feedback_b, "small_toggle_button");
  gtk_widget_set_tooltip_text(feedback_b, "Show the received PureSignal feedback signal on the TX panadapter\n"
                              "instead of the transmitted signal.\n"
                              "This only changes the display and does not affect correction.");
  gtk_widget_show(feedback_b);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(feedback_b), transmitter->feedback);
  gtk_grid_attach(GTK_GRID(grid), feedback_b, col, row, 1, 1);
  g_signal_connect(feedback_b, "toggled", G_CALLBACK(feedback_cb), NULL);
  row++;
  col = 0;
  //
  // Selection of feedback path for PureSignal
  //
  // AUTO               Using internal feedback (to ADC0)
  // EXT1               Using EXT1 jacket (to ADC0), ANAN-7000: still uses AUTO
  // BYPASS             Using BYPASS. Not available with ANAN-100/200 up to Rev. 16 filter boards
  //
  // In fact, we provide the possibility of using EXT1 only to support these older
  // (before February, 2015) ANAN-100/200 devices.
  //
  GtkWidget *ps_ant_label = gtk_label_new("PS FeedBk ANT:");
  gtk_widget_set_name(ps_ant_label, "boldlabel");
  gtk_widget_show(ps_ant_label);
  gtk_grid_attach(GTK_GRID(grid), ps_ant_label, col, row, 1, 1);
  col++;
  GtkWidget *ps_ant_combo = gtk_combo_box_text_new();
  gtk_widget_set_tooltip_text(ps_ant_combo, "Select Ant input for feedback PS-RX.\n"
                              "Available ant paths depend on the radio and filter board,\n"
                              "choose the path that matches the actual feedback RX wiring.");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ps_ant_combo), NULL, "Internal");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ps_ant_combo), NULL, "Ext1");
  gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(ps_ant_combo), NULL, "ByPass");
  switch (receiver[PS_RX_FEEDBACK]->alex_antenna) {
  case 0:
    gtk_combo_box_set_active(GTK_COMBO_BOX(ps_ant_combo), 0);
    break;
  case 6:
    gtk_combo_box_set_active(GTK_COMBO_BOX(ps_ant_combo), 1);
    break;
  case 7:
    gtk_combo_box_set_active(GTK_COMBO_BOX(ps_ant_combo), 2);
    break;
  }
  my_combo_attach(GTK_GRID(grid), ps_ant_combo, col, row, 1, 1);
  g_signal_connect(ps_ant_combo, "changed", G_CALLBACK(ps_ant_cb), NULL);
  col++;
  GtkWidget *oneshot_b = gtk_check_button_new_with_label("OneShot");
  gtk_widget_set_name(oneshot_b, "boldlabel");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(oneshot_b), transmitter->ps_oneshot);
  gtk_grid_attach(GTK_GRID(grid), oneshot_b, col, row, 1, 1);
  g_signal_connect(oneshot_b, "toggled", G_CALLBACK(oneshot_cb), NULL);
  col++;
  GtkWidget *tolerance_label = gtk_label_new("PS Stability:");
  gtk_widget_set_name(tolerance_label, "boldlabel");
  gtk_widget_set_halign(tolerance_label, GTK_ALIGN_END);
  gtk_grid_attach(GTK_GRID(grid), tolerance_label, col, row, 1, 1);
  col++;
  GtkWidget *tolerance_combo = gtk_combo_box_text_new();
  gtk_widget_set_tooltip_text(tolerance_combo,
                              "PureSignal 3 compression/deadlock check threshold.\n"
                              "Strict : 0.06 (Highest solution validation, WDSP 2.00 default)\n"
                              "Medium : 0.04 (Balanced stability and output power)\n"
                              "Relaxed: 0.02 (More tolerant of highly compressed power amplifiers)");
  gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(tolerance_combo), "Strict");
  gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(tolerance_combo), "Medium");
  gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(tolerance_combo), "Relaxed");
  gtk_combo_box_set_active(GTK_COMBO_BOX(tolerance_combo), transmitter->ps_tolerance_mode);
  my_combo_attach(GTK_GRID(grid), tolerance_combo, col, row, 1, 1);
  g_signal_connect(tolerance_combo, "changed", G_CALLBACK(tolerance_mode_cb), NULL);
  row++;
  col = 2;
  GtkWidget *delay_label = gtk_label_new("PS TX Delay (ns):");
  gtk_widget_set_name(delay_label, "boldlabel");
  gtk_widget_set_halign(delay_label, GTK_ALIGN_START);
  gtk_grid_attach(GTK_GRID(grid), delay_label, col, row, 2, 1);
  col += 1;
  GtkWidget *delay_spin = gtk_spin_button_new_with_range(-10000.0, 10000.0, 50.0);
  gtk_widget_set_name(delay_spin, "small_button");
  gtk_spin_button_set_digits(GTK_SPIN_BUTTON(delay_spin), 0);
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(delay_spin), transmitter->ps_ampdelay);
  gtk_widget_set_tooltip_text(delay_spin,
                              "PureSignal TX/feedback timing adjustment in nanoseconds.\n"
                              "Positive values delay TX; negative values delay RX.\n"
                              "For diagnosis, compare identity deviations after each change.");
  gtk_grid_attach(GTK_GRID(grid), delay_spin, col, row, 1, 1);
  g_signal_connect(delay_spin, "value-changed", G_CALLBACK(ps_tx_delay_cb), NULL);
  row++;
  col = 0;
  feedback_l = gtk_label_new("Feedback Lvl");
  gtk_widget_set_name(feedback_l, "boldlabel");
  gtk_widget_show(feedback_l);
  gtk_grid_attach(GTK_GRID(grid), feedback_l, col, row, 1, 1);
  col++;
  correcting_l = gtk_label_new("Correcting");
  gtk_widget_set_name(correcting_l, "boldlabel");
  gtk_widget_show(correcting_l);
  gtk_grid_attach(GTK_GRID(grid), correcting_l, col, row, 1, 1);
  col++;
  GtkWidget *fb_note = gtk_label_new("[Optimal feedback level between 140..165]");
  gtk_widget_set_halign(fb_note, GTK_ALIGN_START);
  gtk_widget_show(fb_note);
  gtk_grid_attach(GTK_GRID(grid), fb_note, col, row, 2, 1);
  row++;
  col = 0;
  for (i = 0; i < INFO_SIZE; i++) {
    int display = 1;
    switch (i) {
    case 4:
      g_strlcpy(text, "feedbk", 16);
      break;
    case 5:
      g_strlcpy(text, "cor.cnt", 16);
      break;
    case 6:
      g_strlcpy(text, "sln.chk", 16);
      break;
    case 13:
      g_strlcpy(text, "dg.cnt", 16);
      break;
    case 15:
      g_strlcpy(text, "status", 16);
      break;
    default:
      display = 0;
      break;
    }
    if (display) {
      GtkWidget *lbl = gtk_label_new(text);
      gtk_widget_set_name(lbl, "boldlabel");
      entry[i] = gtk_entry_new();
      gtk_entry_set_max_length(GTK_ENTRY(entry[i]), 10);
      gtk_grid_attach(GTK_GRID(grid), lbl, col, row, 1, 1);
      col++;
      gtk_grid_attach(GTK_GRID(grid), entry[i], col, row, 1, 1);
      gtk_entry_set_width_chars(GTK_ENTRY(entry[i]), 10);
      col++;
      if (col >= 6) {
        row++;
        col = 0;
      }
    } else {
      entry[i] = NULL;
    }
  }
  row++;
  col = 0;
  GtkWidget *lbl = gtk_label_new("GetPk");
  gtk_widget_set_name(lbl, "boldlabel");
  gtk_grid_attach(GTK_GRID(grid), lbl, col, row, 1, 1);
  col++;
  get_pk = gtk_entry_new();
  gtk_grid_attach(GTK_GRID(grid), get_pk, col, row, 1, 1);
  gtk_entry_set_width_chars(GTK_ENTRY(get_pk), 10);
  col++;
  //------------------------------------------------------------------------
  lbl = gtk_label_new("SetPk");
  gtk_widget_set_name(lbl, "boldlabel");
  gtk_grid_attach(GTK_GRID(grid), lbl, col, row, 1, 1);
  col++;
  set_pk = gtk_entry_new();
  snprintf(text, sizeof(text), "%6.3f", transmitter->ps_setpk);
  gtk_entry_set_text(GTK_ENTRY(set_pk), text);
  gtk_grid_attach(GTK_GRID(grid), set_pk, col, row, 1, 1);
  gtk_entry_set_width_chars(GTK_ENTRY(set_pk), 10);
  g_signal_connect(set_pk, "activate", G_CALLBACK(setpk_cb), NULL);
  g_signal_connect(set_pk, "focus-out-event", G_CALLBACK(setpk_focus_out_cb), NULL);
  //------------------------------------------------------------------------
  col++;
  lbl = gtk_label_new("TX ATT");
  gtk_widget_set_name(lbl, "boldlabel");
  gtk_grid_attach(GTK_GRID(grid), lbl, col, row, 1, 1);
  col++;
  tx_att = gtk_entry_new();
  gtk_grid_attach(GTK_GRID(grid), tx_att, col, row, 1, 1);
  snprintf(text, 16, "%d", transmitter->attenuation);
  gtk_entry_set_text(GTK_ENTRY(tx_att), text);
  gtk_entry_set_width_chars(GTK_ENTRY(tx_att), 10);
  if (device == DEVICE_HERMES_LITE2) {
    tx_att_spin = gtk_spin_button_new_with_range(-29.0, 31.0, 1.0);
  } else {
    tx_att_spin = gtk_spin_button_new_with_range(0.0, 31.0, 1.0);
  }
  gtk_spin_button_set_value(GTK_SPIN_BUTTON(tx_att_spin), (double) transmitter->attenuation);
  gtk_grid_attach(GTK_GRID(grid), tx_att_spin, col, row, 1, 1);
  g_signal_connect(tx_att_spin, "value-changed", G_CALLBACK(att_spin_cb), NULL);
  gtk_container_add(GTK_CONTAINER(content), grid);
  sub_menu = dialog;
  running = 1;
  info_timer = g_timeout_add((guint) 250, info_thread, NULL);
  gtk_widget_show_all(dialog);
  //
  // If using auto-attenuattion, hide the
  // "manual attenuation" label and spin button
  //
  if (transmitter->puresignal) {
    if (transmitter->auto_on) {
      gtk_widget_hide(tx_att_spin);
      gtk_widget_show(tx_att);
    } else {
      gtk_widget_hide(tx_att);
      gtk_widget_show(tx_att_spin);
    }
  } else if (duplex) {
    gtk_widget_hide(tx_att);
    gtk_widget_show(tx_att_spin);
  } else {
    gtk_widget_hide(tx_att_spin);
    gtk_widget_show(tx_att);
    gtk_entry_set_text(GTK_ENTRY(tx_att), "");
  }
}

