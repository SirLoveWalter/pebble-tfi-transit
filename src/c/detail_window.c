#include "detail_window.h"
#include "model.h"
#include "comms.h"
#include <stdio.h>
#include <string.h>

static Window *s_window = NULL;
static Layer *s_canvas = NULL;
static int16_t s_sel_idx = 0;
static int16_t s_expanded_idx = -1;
static int16_t s_scroll_y = 0;
static bool s_saved_flash = false;
static AppTimer *s_flash_timer = NULL;

static int16_t row_height(int16_t idx, uint8_t count) {
  if (idx == (int16_t)count) return 38; // Save Destination action row
  return (idx == s_expanded_idx) ? 84 : 44;
}

static void ensure_visible(GRect bounds) {
  AppState *st = model_get();
  int16_t header_h = (bounds.size.h >= 200) ? 52 : 44;
  int16_t view_h = bounds.size.h - header_h;
  int16_t total_rows = (int16_t)st->detail.count + 1;

  int16_t y_top = 0;
  for (int16_t i = 0; i < s_sel_idx && i < total_rows; i++) {
    y_top += row_height(i, st->detail.count);
  }
  int16_t y_bot = y_top + row_height(s_sel_idx, st->detail.count);

  if (y_top < s_scroll_y) {
    s_scroll_y = y_top;
  } else if (y_bot > s_scroll_y + view_h) {
    s_scroll_y = y_bot - view_h;
  }
  if (s_scroll_y < 0) s_scroll_y = 0;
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
  GFont f_eta = fonts_get_system_font((bounds.size.w >= 180) ? FONT_KEY_GOTHIC_24_BOLD
                                                            : FONT_KEY_GOTHIC_18_BOLD);

  int16_t header_h = (bounds.size.h >= 200) ? 52 : 44;

  // Background
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  // Scrollable list area (drawn first, clipped naturally under header)
  int16_t y = header_h - s_scroll_y;
  if (det->loading) {
    graphics_context_set_text_color(ctx, GColorDarkGray);
    graphics_draw_text(ctx, "Fetching live TFI departures...", f18b,
                       GRect(12, header_h + 36, bounds.size.w - 24, 48),
                       GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
  } else {
    int16_t total_rows = (int16_t)det->count + 1;
    if (det->count == 0) {
      graphics_context_set_text_color(ctx, GColorDarkGray);
      graphics_draw_text(ctx, "No upcoming departures in next 90m.", f14b,
                         GRect(10, header_h + 12, bounds.size.w - 20, 36),
                         GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
      y += 54;
    }

    for (int16_t i = 0; i < total_rows; i++) {
      int16_t rh = row_height(i, det->count);
      if (y + rh > header_h && y < bounds.size.h) {
        bool selected = (i == s_sel_idx);

        if (i == (int16_t)det->count) {
          // Save Destination Action Row
          GColor bg = selected ? GColorCobaltBlue : GColorLightGray;
          GColor fg = selected ? GColorWhite : GColorBlack;
          graphics_context_set_fill_color(ctx, bg);
          graphics_fill_rect(ctx, GRect(6, y + 4, bounds.size.w - 12, rh - 8), 4, GCornersAll);
          graphics_context_set_text_color(ctx, fg);
          const char *label = s_saved_flash ? "Saved to Destinations!" : "+ Save as Destination";
          graphics_draw_text(ctx, label, f14b,
                             GRect(10, y + 9, bounds.size.w - 20, 20),
                             GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
        } else {
          const StopDetailItem *it = &det->items[i];
          GColor mcol = model_mode_color(it->mode);

          if (selected) {
            graphics_context_set_fill_color(ctx, GColorBlack);
            graphics_fill_rect(ctx, GRect(0, y, bounds.size.w, rh), 0, GCornerNone);
            graphics_context_set_fill_color(ctx, mcol);
            graphics_fill_rect(ctx, GRect(0, y, 4, rh), 0, GCornerNone);
          } else {
            graphics_context_set_fill_color(ctx, GColorLightGray);
            graphics_fill_rect(ctx, GRect(0, y + rh - 1, bounds.size.w, 1), 0, GCornerNone);
          }

          // Route pill left
          int16_t pill_w = (bounds.size.w >= 180) ? 40 : 34;
          GRect pill = GRect(7, y + 6, pill_w, 20);
          graphics_context_set_fill_color(ctx, mcol);
          graphics_fill_rect(ctx, pill, 3, GCornersAll);
          graphics_context_set_text_color(ctx, GColorWhite);
          graphics_draw_text(ctx, it->route[0] ? it->route : model_mode_short(it->mode),
                             f14b, GRect(pill.origin.x + 1, pill.origin.y + 1, pill_w - 2, 18),
                             GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);

          // ETA countdown right
          char eta_buf[10];
          model_format_eta(it->eta_mins, it->cancelled, eta_buf, sizeof(eta_buf));
          int16_t eta_w = (bounds.size.w >= 180) ? 48 : 38;
          GColor eta_col = it->cancelled
                               ? GColorRed
                               : (selected
                                      ? (it->eta_mins == 0 ? GColorChromeYellow : GColorMintGreen)
                                      : (it->eta_mins == 0 ? GColorRed : GColorBlack));
          graphics_context_set_text_color(ctx, eta_col);
          graphics_draw_text(ctx, eta_buf, f_eta,
                             GRect(bounds.size.w - eta_w - 5, y + 2, eta_w, 28),
                             GTextOverflowModeTrailingEllipsis, GTextAlignmentRight, NULL);

          // Headsign & Clock/Delay
          int16_t tx = 7 + pill_w + 5;
          int16_t tw = bounds.size.w - tx - eta_w - 7;
          graphics_context_set_text_color(ctx, selected ? GColorWhite : GColorBlack);
          graphics_draw_text(ctx, it->headsign[0] ? it->headsign : "Terminus",
                             f18b, GRect(tx, y + 2, tw, 22),
                             GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

          char sub[34];
          if (it->cancelled) {
            snprintf(sub, sizeof(sub), "%s · CANCELLED", it->clock_str[0] ? it->clock_str : "--:--");
          } else if (it->is_live) {
            if (it->delay_min > 0) {
              snprintf(sub, sizeof(sub), "%s · LIVE +%dm", it->clock_str, (int)it->delay_min);
            } else if (it->delay_min < 0) {
              snprintf(sub, sizeof(sub), "%s · LIVE %dm", it->clock_str, (int)it->delay_min);
            } else {
              snprintf(sub, sizeof(sub), "%s · LIVE On time", it->clock_str);
            }
          } else {
            snprintf(sub, sizeof(sub), "%s · Scheduled", it->clock_str[0] ? it->clock_str : "--:--");
          }
          GColor sub_col = it->cancelled ? GColorRed
                           : (selected ? (it->is_live ? GColorMintGreen : GColorLightGray)
                                       : (it->is_live ? GColorDarkGreen : GColorDarkGray));
          graphics_context_set_text_color(ctx, sub_col);
          graphics_draw_text(ctx, sub, f14, GRect(tx, y + 24, tw + 16, 16),
                             GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

          // Expanded more info drawer
          if (i == s_expanded_idx) {
            graphics_context_set_fill_color(ctx, GColorOxfordBlue);
            graphics_fill_rect(ctx, GRect(4, y + 43, bounds.size.w - 8, 37), 3, GCornersAll);
            char org[36];
            snprintf(org, sizeof(org), "From: %s", it->origin[0] ? it->origin : "Start of route");
            graphics_context_set_text_color(ctx, GColorWhite);
            graphics_draw_text(ctx, org, f14, GRect(10, y + 45, bounds.size.w - 20, 16),
                               GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

            char info2[36];
            snprintf(info2, sizeof(info2), "%s · ETA %s · SEL hide",
                     model_mode_short(it->mode), it->clock_str[0] ? it->clock_str : "--:--");
            graphics_context_set_text_color(ctx, GColorChromeYellow);
            graphics_draw_text(ctx, info2, f14, GRect(10, y + 61, bounds.size.w - 20, 16),
                               GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
          }
        }
      }
      y += rh;
    }
  }

  // Top Header Banner (drawn last so scrolled rows clip cleanly beneath it)
  GColor hdr_bg = model_mode_color(det->mode);
  graphics_context_set_fill_color(ctx, hdr_bg);
  graphics_fill_rect(ctx, GRect(0, 0, bounds.size.w, header_h), 0, GCornerNone);
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, GRect(0, header_h - 2, bounds.size.w, 2), 0, GCornerNone);

  graphics_context_set_text_color(ctx, GColorWhite);
  graphics_draw_text(ctx, det->stop_name[0] ? det->stop_name : "Stop ETAs", f18b,
                     GRect(8, 3, bounds.size.w - 16, 24),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

  graphics_context_set_text_color(ctx, GColorMintGreen);
  graphics_draw_text(ctx, det->subtitle[0] ? det->subtitle : "Ireland Public Transport", f14b,
                     GRect(8, header_h - 22, bounds.size.w - 16, 18),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
}

static void up_click_handler(ClickRecognizerRef recognizer, void *context) {
  if (s_sel_idx > 0) {
    s_sel_idx--;
    ensure_visible(layer_get_bounds(s_canvas));
    layer_mark_dirty(s_canvas);
  }
}

static void down_click_handler(ClickRecognizerRef recognizer, void *context) {
  AppState *st = model_get();
  int16_t max_idx = (int16_t)st->detail.count; // includes Save row
  if (s_sel_idx < max_idx) {
    s_sel_idx++;
    ensure_visible(layer_get_bounds(s_canvas));
    layer_mark_dirty(s_canvas);
  }
}

static void select_click_handler(ClickRecognizerRef recognizer, void *context) {
  AppState *st = model_get();
  if (s_sel_idx == (int16_t)st->detail.count) {
    comms_request_save_dest(false, st->detail.stop_name, st->detail.subtitle,
                            st->detail.lat_e5, st->detail.lon_e5);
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

static void select_long_handler(ClickRecognizerRef recognizer, void *context) {
  AppState *st = model_get();
  vibes_short_pulse();
  comms_request_stop_detail(-1, st->detail.stop_name, st->detail.lat_e5, st->detail.lon_e5);
  layer_mark_dirty(s_canvas);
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
  s_saved_flash = false;

  s_canvas = layer_create(bounds);
  layer_set_update_proc(s_canvas, canvas_update_proc);
  layer_add_child(root, s_canvas);
}

static void window_unload(Window *window) {
  if (s_flash_timer) {
    app_timer_cancel(s_flash_timer);
    s_flash_timer = NULL;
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
      .unload = window_unload
    });
  }
  window_stack_push(s_window, true);
}

void detail_window_on_data(uint32_t flags) {
  if (s_canvas && (flags & (UPDATE_DETAIL | UPDATE_STATUS))) {
    AppState *st = model_get();
    if (s_sel_idx > (int16_t)st->detail.count) {
      s_sel_idx = 0;
    }
    ensure_visible(layer_get_bounds(s_canvas));
    layer_mark_dirty(s_canvas);
  }
}
