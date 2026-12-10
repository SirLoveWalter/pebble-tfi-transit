#include "detail_window.h"
#include "model.h"
#include "comms.h"
#include <stdio.h>
#include <string.h>

#define DETAIL_MARQUEE_STEP_MS     140
#define DETAIL_MARQUEE_PAUSE_TICKS 10

static Window *s_window = NULL;
static Layer *s_canvas = NULL;
static Layer *s_title_layer = NULL;

static int16_t s_sel_idx = 0;
static int16_t s_expanded_idx = -1;
static int16_t s_scroll_y = 0;
static bool s_needs_initial_pos = true;
static bool s_saved_flash = false;
static char s_flash_text[20];
static AppTimer *s_flash_timer = NULL;

// Single-line header horizontal marquee state
static AppTimer *s_marquee_timer = NULL;
static char s_title_buf[36];
static int16_t s_title_text_w = 0;
static int16_t s_title_avail_w = 100;
static int16_t s_walk_w = 50;
static int16_t s_marquee_px = 0;
static int16_t s_marquee_max_px = 0;
static int8_t s_marquee_dir = 1;
static uint8_t s_marquee_pause = DETAIL_MARQUEE_PAUSE_TICKS;
static bool s_is_active = false;

static int16_t header_height(GRect bounds) {
  return (bounds.size.w >= 180) ? 28 : 24;
}

static int16_t base_row_height(GRect bounds) {
  return (bounds.size.w >= 180) ? 48 : 36;
}

static int16_t row_height(int16_t idx, uint8_t count, GRect bounds) {
  if (idx == (int16_t)count) return 38; // Save Destination action row
  int16_t base = base_row_height(bounds);
  return (idx == s_expanded_idx) ? (base + 38) : base;
}

static void marquee_timer_cb(void *ctx) {
  s_marquee_timer = NULL;
  if (!s_is_active || s_marquee_max_px <= 0 || !s_title_layer) {
    return;
  }

  if (s_marquee_pause > 0) {
    s_marquee_pause--;
  } else {
    s_marquee_px += s_marquee_dir;
    if (s_marquee_px >= s_marquee_max_px) {
      s_marquee_px = s_marquee_max_px;
      s_marquee_dir = -1;
      s_marquee_pause = DETAIL_MARQUEE_PAUSE_TICKS;
    } else if (s_marquee_px <= 0) {
      s_marquee_px = 0;
      s_marquee_dir = 1;
      s_marquee_pause = DETAIL_MARQUEE_PAUSE_TICKS;
    }
    layer_mark_dirty(s_title_layer);
  }

  s_marquee_timer = app_timer_register(DETAIL_MARQUEE_STEP_MS, marquee_timer_cb, NULL);
}

static void sync_marquee_timer(void) {
  if (s_marquee_timer) {
    app_timer_cancel(s_marquee_timer);
    s_marquee_timer = NULL;
  }
  if (s_is_active && s_marquee_max_px > 0) {
    s_marquee_timer = app_timer_register(DETAIL_MARQUEE_STEP_MS, marquee_timer_cb, NULL);
  }
}

static void update_title_layout(void) {
  if (!s_canvas || !s_title_layer) return;
  GRect bounds = layer_get_bounds(s_canvas);
  AppState *st = model_get();
  const StopDetail *det = &st->detail;

  bool wide = (bounds.size.w >= 180);
  int16_t hh = header_height(bounds);
  GFont f14b = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
  GFont title_font = fonts_get_system_font(wide ? FONT_KEY_GOTHIC_18_BOLD : FONT_KEY_GOTHIC_14_BOLD);

  uint16_t wm = (det->walk_min > 0) ? det->walk_min : 1;
  char walk_buf[16];
  snprintf(walk_buf, sizeof(walk_buf), "%um walk", (unsigned)wm);
  GSize walk_sz = graphics_text_layout_get_content_size(
      walk_buf, f14b, GRect(0, 0, 120, 20), GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft);
  int16_t walk_w = walk_sz.w + 2;
  if (walk_w < 46) walk_w = 46;
  s_walk_w = walk_w;

  int16_t avail_w = bounds.size.w - 6 - (walk_w + 6) - 8;
  if (avail_w < 40) avail_w = 40;
  s_title_avail_w = avail_w;

  const char *src_name = det->stop_name[0] ? det->stop_name : "Stop ETAs";
  bool changed = (strcmp(s_title_buf, src_name) != 0);
  if (changed) {
    snprintf(s_title_buf, sizeof(s_title_buf), "%s", src_name);
  }

  GSize tsz = graphics_text_layout_get_content_size(
      s_title_buf, title_font, GRect(0, 0, 500, 26),
      GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft);
  int16_t tw = tsz.w;
  if (tw < 10) tw = 10;
  s_title_text_w = tw;

  if (tw > avail_w) {
    s_marquee_max_px = (tw - avail_w) + 4;
  } else {
    s_marquee_max_px = 0;
  }

  if (changed || s_marquee_max_px == 0) {
    s_marquee_px = 0;
    s_marquee_dir = 1;
    s_marquee_pause = DETAIL_MARQUEE_PAUSE_TICKS;
  } else if (s_marquee_px > s_marquee_max_px) {
    s_marquee_px = s_marquee_max_px;
  }

  layer_set_frame(s_title_layer, GRect(6, 0, avail_w, hh - 2));
  layer_mark_dirty(s_title_layer);
  sync_marquee_timer();
}

static void title_update_proc(Layer *layer, GContext *ctx) {
  if (!s_title_buf[0]) return;
  GRect lb = layer_get_bounds(layer);
  GRect full = s_canvas ? layer_get_bounds(s_canvas) : lb;
  bool wide = (full.size.w >= 180);
  GFont title_font = fonts_get_system_font(wide ? FONT_KEY_GOTHIC_18_BOLD : FONT_KEY_GOTHIC_14_BOLD);
  int16_t ty = wide ? 1 : 2;

  graphics_context_set_text_color(ctx, GColorWhite);
  if (s_marquee_max_px > 0) {
    graphics_draw_text(ctx, s_title_buf, title_font,
                       GRect(-s_marquee_px, ty, s_title_text_w + 10, 22),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
  } else {
    graphics_draw_text(ctx, s_title_buf, title_font,
                       GRect(0, ty, lb.size.w, 22),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
  }
}

static void ensure_visible(GRect bounds) {
  AppState *st = model_get();
  int16_t hh = header_height(bounds);
  int16_t view_h = bounds.size.h - hh;
  int16_t total_rows = (int16_t)st->detail.count + 1;

  int16_t y_top = 0;
  for (int16_t i = 0; i < s_sel_idx && i < total_rows; i++) {
    y_top += row_height(i, st->detail.count, bounds);
  }
  int16_t y_bot = y_top + row_height(s_sel_idx, st->detail.count, bounds);

  if (y_top < s_scroll_y) {
    s_scroll_y = y_top;
  } else if (y_bot > s_scroll_y + view_h) {
    s_scroll_y = y_bot - view_h;
  }
  if (s_scroll_y < 0) s_scroll_y = 0;
}

static void position_on_upcoming(GRect bounds) {
  AppState *st = model_get();
  if (st->detail.count == 0) return;
  int16_t first_up = -1;
  for (uint8_t i = 0; i < st->detail.count; i++) {
    if (st->detail.items[i].eta_mins >= 0) {
      first_up = (int16_t)i;
      break;
    }
  }
  if (first_up < 0) {
    first_up = (int16_t)st->detail.count - 1;
  }
  s_sel_idx = first_up;

  int16_t hh = header_height(bounds);
  int16_t view_h = bounds.size.h - hh;
  int16_t base_rh = base_row_height(bounds);
  int16_t sel_y = first_up * base_rh;
  int16_t desired_scroll = (first_up > 0) ? (sel_y - base_rh) : 0;
  if (desired_scroll < 0) desired_scroll = 0;
  if (sel_y + base_rh > desired_scroll + view_h) {
    desired_scroll = sel_y + base_rh - view_h;
  }
  s_scroll_y = desired_scroll;

  if (st->detail.expected_count > 0 && st->detail.count >= st->detail.expected_count) {
    s_needs_initial_pos = false;
  }
}

static void flash_timer_cb(void *ctx) {
  s_flash_timer = NULL;
  s_saved_flash = false;
  if (s_canvas) layer_mark_dirty(s_canvas);
}

static void canvas_update_proc(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);
  AppState *st = model_get();
  const StopDetail *det = &st->detail;

  GFont f14 = fonts_get_system_font(FONT_KEY_GOTHIC_14);
  GFont f14b = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
  GFont f18b = fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD);
  GFont f24b = fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD);

  bool wide = (bounds.size.w >= 180);
  int16_t hh = header_height(bounds);
  int16_t base_rh = base_row_height(bounds);

  // Background
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  // Scrollable list area (clipped naturally under top header bar)
  int16_t y = hh - s_scroll_y;
  if (det->loading) {
    graphics_context_set_text_color(ctx, GColorDarkGray);
    graphics_draw_text(ctx, "Fetching live TFI departures...", f18b,
                       GRect(12, hh + 42, bounds.size.w - 24, 48),
                       GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
  } else {
    int16_t total_rows = (int16_t)det->count + 1;
    if (det->count == 0) {
      graphics_context_set_text_color(ctx, GColorDarkGray);
      graphics_draw_text(ctx, "No recent or upcoming departures.", f14b,
                         GRect(10, hh + 14, bounds.size.w - 20, 36),
                         GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
      y += 56;
    }

    for (int16_t i = 0; i < total_rows; i++) {
      int16_t rh = row_height(i, det->count, bounds);
      if (y + rh > hh && y < bounds.size.h) {
        bool selected = (i == s_sel_idx);

        if (i == (int16_t)det->count) {
          // Save Stop Action Row
          GColor bg = s_saved_flash ? GColorDarkGreen
                                    : (selected ? (det->is_saved ? GColorRed : GColorDarkGreen)
                                                : GColorLightGray);
          GColor fg = (s_saved_flash || selected) ? GColorWhite : GColorBlack;
          graphics_context_set_fill_color(ctx, bg);
          graphics_fill_rect(ctx, GRect(6, y + 4, bounds.size.w - 12, rh - 8), 4, GCornersAll);
          graphics_context_set_text_color(ctx, fg);
          const char *label = s_saved_flash
                                  ? (s_flash_text[0] ? s_flash_text : "Stop saved!")
                                  : (det->is_saved ? "Remove saved stop" : "Save stop");
          graphics_draw_text(ctx, label, f14b,
                             GRect(10, y + 9, bounds.size.w - 20, 20),
                             GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
        } else {
          const StopDetailItem *it = &det->items[i];
          GColor mcol = model_mode_color(it->mode);
          bool is_past = (it->eta_mins < 0 && it->eta_mins > ETA_UNKNOWN);

          if (selected) {
            graphics_context_set_fill_color(ctx, GColorBlack);
            graphics_fill_rect(ctx, GRect(0, y, bounds.size.w, rh), 0, GCornerNone);
          } else {
            graphics_context_set_fill_color(ctx, GColorLightGray);
            graphics_fill_rect(ctx, GRect(0, y + rh - 1, bounds.size.w, 1), 0, GCornerNone);
          }

          // Large route badge on left matching landing list
          int16_t pill_w = wide ? 50 : 36;
          int16_t pill_h = wide ? 34 : 26;
          GRect pill = GRect(wide ? 6 : 4, y + (base_rh - pill_h) / 2, pill_w, pill_h);
          graphics_context_set_fill_color(ctx, mcol);
          graphics_fill_rect(ctx, pill, 4, GCornersAll);
          graphics_context_set_text_color(ctx, GColorWhite);

          const char *badge = it->route[0] ? it->route : model_mode_short(it->mode);
          size_t blen = strlen(badge);
          GFont badge_font = f14b;
          int16_t badge_y_off = wide ? 8 : 5;
          if (wide) {
            if (blen <= 3) {
              badge_font = f24b;
              badge_y_off = 1;
            } else if (blen == 4) {
              badge_font = f18b;
              badge_y_off = 5;
            }
          } else {
            if (blen <= 3) {
              badge_font = f18b;
              badge_y_off = 2;
            }
          }
          graphics_draw_text(ctx, badge, badge_font,
                             GRect(pill.origin.x + 1, pill.origin.y + badge_y_off,
                                   pill_w - 2, pill_h),
                             GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);

          // ETA right column
          int16_t eta_w = wide ? 46 : 36;
          int16_t eta_x = bounds.size.w - eta_w - 4;
          bool delayed = (it->delay_min > 0);
          GColor eta_col;
          if (it->cancelled || (delayed && !is_past)) {
            eta_col = GColorRed;
          } else if (is_past) {
            eta_col = selected ? GColorLightGray : GColorDarkGray;
          } else if (it->eta_mins == 0) {
            eta_col = selected ? GColorMintGreen : GColorDarkGreen;
          } else {
            eta_col = selected ? GColorWhite : GColorBlack;
          }
          GColor unit_col = (it->cancelled || (delayed && !is_past))
                                ? GColorRed
                                : (selected ? GColorLightGray : GColorDarkGray);

          if (it->cancelled) {
            graphics_context_set_text_color(ctx, GColorRed);
            graphics_draw_text(ctx, "CANC", f18b,
                               GRect(eta_x, y + (base_rh - 22) / 2, eta_w, 22),
                               GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
          } else if (it->eta_mins <= ETA_UNKNOWN) {
            graphics_context_set_text_color(ctx, eta_col);
            graphics_draw_text(ctx, "--", wide ? f24b : f18b,
                               GRect(eta_x, y + (base_rh - 26) / 2, eta_w, 26),
                               GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
          } else if (is_past) {
            char past_num[10];
            snprintf(past_num, sizeof(past_num), "%dm", (int)(-it->eta_mins));
            graphics_context_set_text_color(ctx, eta_col);
            graphics_draw_text(ctx, past_num, wide ? f18b : f14b,
                               GRect(eta_x, y + (wide ? 4 : 2), eta_w, 20),
                               GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
            graphics_draw_text(ctx, "ago", f14b,
                               GRect(eta_x, y + (wide ? 25 : 18), eta_w, 16),
                               GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
          } else if (it->eta_mins == 0) {
            graphics_context_set_text_color(ctx, eta_col);
            graphics_draw_text(ctx, "DUE", f18b,
                               GRect(eta_x, y + (wide ? 5 : 2), eta_w, 20),
                               GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
            graphics_draw_text(ctx, "now", f14b,
                               GRect(eta_x, y + (wide ? 26 : 18), eta_w, 16),
                               GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
          } else if (it->eta_mins < 60) {
            char min_num[8];
            snprintf(min_num, sizeof(min_num), "%d", (int)it->eta_mins);
            graphics_context_set_text_color(ctx, eta_col);
            graphics_draw_text(ctx, min_num, wide ? f24b : f18b,
                               GRect(eta_x, y + (wide ? 1 : 0), eta_w, 26),
                               GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
            graphics_context_set_text_color(ctx, unit_col);
            graphics_draw_text(ctx, "min", f14b,
                               GRect(eta_x, y + (wide ? 27 : 18), eta_w, 16),
                               GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
          } else {
            char hr_buf[10];
            snprintf(hr_buf, sizeof(hr_buf), "%dh%02d",
                     (int)(it->eta_mins / 60), (int)(it->eta_mins % 60));
            graphics_context_set_text_color(ctx, eta_col);
            graphics_draw_text(ctx, hr_buf, f18b,
                               GRect(eta_x, y + (base_rh - 22) / 2, eta_w, 22),
                               GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
          }

          if (it->is_live && !it->cancelled && it->eta_mins >= 0) {
            GColor dot_col = delayed ? GColorRed : (selected ? GColorMintGreen : GColorDarkGreen);
            graphics_context_set_fill_color(ctx, dot_col);
            graphics_fill_circle(ctx, GPoint(eta_x + 4, y + (wide ? 35 : 26)), 2);
          }

          // Headsign & Clock/Status center column
          int16_t tx = wide ? 62 : 44;
          int16_t tw = eta_x - tx - 2;
          graphics_context_set_text_color(ctx, selected ? GColorWhite : GColorBlack);
          graphics_draw_text(ctx, it->headsign[0] ? it->headsign : "Terminus",
                             wide ? f18b : f14b,
                             GRect(tx, y + (wide ? 5 : 2), tw, wide ? 22 : 16),
                             GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

          char sub[32];
          const char *clk = it->clock_str[0] ? it->clock_str : "--:--";
          if (it->cancelled) {
            snprintf(sub, sizeof(sub), "%s · CANC", clk);
          } else if (is_past) {
            snprintf(sub, sizeof(sub), "%s · Left", clk);
          } else if (it->is_live) {
            snprintf(sub, sizeof(sub), "%s · LIVE", clk);
          } else {
            snprintf(sub, sizeof(sub), "%s · Sched", clk);
          }
          GColor sub_col = it->cancelled ? GColorRed
                           : (is_past ? (selected ? GColorLightGray : GColorDarkGray)
                                      : (selected ? (it->is_live ? GColorMintGreen : GColorLightGray)
                                                  : (it->is_live ? GColorDarkGreen : GColorDarkGray)));
          graphics_context_set_text_color(ctx, sub_col);
          graphics_draw_text(ctx, sub, f14,
                             GRect(tx, y + (wide ? 26 : 18), tw, 16),
                             GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

          // Expanded more info drawer
          if (i == s_expanded_idx) {
            graphics_context_set_fill_color(ctx, GColorOxfordBlue);
            graphics_fill_rect(ctx, GRect(4, y + base_rh, bounds.size.w - 8, 36), 3, GCornersAll);
            char org[36];
            snprintf(org, sizeof(org), "From: %s", it->origin[0] ? it->origin : "Start of route");
            graphics_context_set_text_color(ctx, GColorWhite);
            graphics_draw_text(ctx, org, f14,
                               GRect(10, y + base_rh + 2, bounds.size.w - 20, 16),
                               GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

            char st_str[16];
            if (it->cancelled) {
              snprintf(st_str, sizeof(st_str), "Cancelled");
            } else if (is_past) {
              snprintf(st_str, sizeof(st_str), "Departed");
            } else if (it->is_live && it->delay_min > 0) {
              snprintf(st_str, sizeof(st_str), "+%dm late", (int)it->delay_min);
            } else if (it->is_live && it->delay_min < 0) {
              snprintf(st_str, sizeof(st_str), "%dm early", (int)(-it->delay_min));
            } else if (it->is_live) {
              snprintf(st_str, sizeof(st_str), "On time");
            } else {
              snprintf(st_str, sizeof(st_str), "Scheduled");
            }

            char info2[40];
            snprintf(info2, sizeof(info2), "%s · %s · %s",
                     model_mode_short(it->mode), clk, st_str);
            graphics_context_set_text_color(ctx, GColorChromeYellow);
            graphics_draw_text(ctx, info2, f14,
                               GRect(10, y + base_rh + 18, bounds.size.w - 20, 16),
                               GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
          }
        }
      }
      y += rh;
    }
  }

  // Single-line Top Header Banner (drawn last so rows clip under it; name drawn by child marquee layer)
  GColor hdr_bg = model_mode_color(det->mode);
  graphics_context_set_fill_color(ctx, hdr_bg);
  graphics_fill_rect(ctx, GRect(0, 0, bounds.size.w, hh), 0, GCornerNone);
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, GRect(0, hh - 2, bounds.size.w, 2), 0, GCornerNone);

  uint16_t wm = (det->walk_min > 0) ? det->walk_min : 1;
  char walk_buf[16];
  snprintf(walk_buf, sizeof(walk_buf), "%um walk", (unsigned)wm);
  graphics_context_set_text_color(ctx, GColorWhite);
  graphics_draw_text(ctx, walk_buf, f14b,
                     GRect(bounds.size.w - s_walk_w - 6, wide ? 4 : 2, s_walk_w, 18),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentRight, NULL);
}

static void up_click_handler(ClickRecognizerRef recognizer, void *context) {
  s_needs_initial_pos = false;
  if (s_sel_idx > 0) {
    s_sel_idx--;
    ensure_visible(layer_get_bounds(s_canvas));
    layer_mark_dirty(s_canvas);
  }
}

static void down_click_handler(ClickRecognizerRef recognizer, void *context) {
  s_needs_initial_pos = false;
  AppState *st = model_get();
  int16_t max_idx = (int16_t)st->detail.count; // includes Save row
  if (s_sel_idx < max_idx) {
    s_sel_idx++;
    ensure_visible(layer_get_bounds(s_canvas));
    layer_mark_dirty(s_canvas);
  }
}

static void select_click_handler(ClickRecognizerRef recognizer, void *context) {
  s_needs_initial_pos = false;
  AppState *st = model_get();
  if (s_sel_idx == (int16_t)st->detail.count) {
    bool want_save = !st->detail.is_saved;
    comms_request_save_stop(want_save, st->detail.stop_name, st->detail.mode,
                            st->detail.lat_e5, st->detail.lon_e5);
    st->detail.is_saved = want_save;
    snprintf(s_flash_text, sizeof(s_flash_text), want_save ? "Stop saved!" : "Removed!");
    s_saved_flash = true;
    vibes_short_pulse();
    if (s_flash_timer) app_timer_cancel(s_flash_timer);
    s_flash_timer = app_timer_register(2000, flash_timer_cb, NULL);
    layer_mark_dirty(s_canvas);
    return;
  }
  s_expanded_idx = (s_expanded_idx == s_sel_idx) ? -1 : s_sel_idx;
  ensure_visible(layer_get_bounds(s_canvas));
  layer_mark_dirty(s_canvas);
}

static void detail_window_refresh(void) {
  AppState *st = model_get();
  s_needs_initial_pos = true;
  vibes_short_pulse();
  comms_request_stop_detail(st->detail.nearby_idx, st->detail.stop_name,
                            st->detail.lat_e5, st->detail.lon_e5);
  if (s_canvas) layer_mark_dirty(s_canvas);
}

bool detail_window_refresh_if_top(void) {
  if (s_window && window_stack_get_top_window() == s_window) {
    detail_window_refresh();
    return true;
  }
  return false;
}

static void select_long_handler(ClickRecognizerRef recognizer, void *context) {
  detail_window_refresh();
}

static void click_config_provider(void *context) {
  window_single_repeating_click_subscribe(BUTTON_ID_UP, 120, up_click_handler);
  window_single_repeating_click_subscribe(BUTTON_ID_DOWN, 120, down_click_handler);
  window_single_click_subscribe(BUTTON_ID_SELECT, select_click_handler);
  window_long_click_subscribe(BUTTON_ID_SELECT, 600, select_long_handler, NULL);
}

static void window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  GRect bounds = layer_get_bounds(root);
  s_sel_idx = 0;
  s_expanded_idx = -1;
  s_scroll_y = 0;
  s_needs_initial_pos = true;
  s_saved_flash = false;
  s_flash_text[0] = '\0';
  s_title_buf[0] = '\0';
  s_marquee_px = 0;
  s_marquee_max_px = 0;
  s_marquee_dir = 1;
  s_marquee_pause = DETAIL_MARQUEE_PAUSE_TICKS;

  s_canvas = layer_create(bounds);
  layer_set_update_proc(s_canvas, canvas_update_proc);
  layer_add_child(root, s_canvas);

  s_title_layer = layer_create(GRect(6, 0, bounds.size.w - 64, header_height(bounds) - 2));
  layer_set_clips(s_title_layer, true);
  layer_set_update_proc(s_title_layer, title_update_proc);
  layer_add_child(root, s_title_layer);

  update_title_layout();
}

static void window_appear(Window *window) {
  s_is_active = true;
  sync_marquee_timer();
}

static void window_disappear(Window *window) {
  s_is_active = false;
  sync_marquee_timer();
}

static void window_unload(Window *window) {
  s_is_active = false;
  if (s_flash_timer) {
    app_timer_cancel(s_flash_timer);
    s_flash_timer = NULL;
  }
  if (s_marquee_timer) {
    app_timer_cancel(s_marquee_timer);
    s_marquee_timer = NULL;
  }
  if (s_title_layer) {
    layer_destroy(s_title_layer);
    s_title_layer = NULL;
  }
  layer_destroy(s_canvas);
  s_canvas = NULL;
  window_destroy(s_window);
  s_window = NULL;
}

void detail_window_push(void) {
  if (!s_window) {
    s_window = window_create();
    window_set_click_config_provider(s_window, click_config_provider);
    window_set_window_handlers(s_window, (WindowHandlers) {
      .load = window_load,
      .appear = window_appear,
      .disappear = window_disappear,
      .unload = window_unload
    });
  }
  window_stack_push(s_window, true);
}

void detail_window_on_data(uint32_t flags) {
  if (s_canvas && (flags & (UPDATE_DETAIL | UPDATE_STATUS))) {
    AppState *st = model_get();
    GRect b = layer_get_bounds(s_canvas);
    update_title_layout();
    if (s_needs_initial_pos && !st->detail.loading && st->detail.count > 0) {
      position_on_upcoming(b);
    } else {
      if (s_sel_idx > (int16_t)st->detail.count) {
        s_sel_idx = 0;
      }
      ensure_visible(b);
    }
    layer_mark_dirty(s_canvas);
  }
}
