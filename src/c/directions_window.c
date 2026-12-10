#include "directions_window.h"
#include "detail_window.h"
#include "model.h"
#include "comms.h"
#include "map_layer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Window *s_window = NULL;
static Layer *s_canvas = NULL;
static int16_t s_dest_idx = 0;
static int16_t s_sel_idx = 0;
static int16_t s_scroll_y = 0;

// Route Map sub-window
static Window *s_route_win = NULL;
static MapLayer *s_route_map = NULL;
static AppTimer *s_route_map_timer = NULL;
static int16_t s_route_focus_leg = -1; // -1 = full route, >= 0 = walking leg index

static void route_map_timer_cb(void *ctx) {
  s_route_map_timer = NULL;
  if (!s_route_map) return;
  if (map_layer_needs_road_fetch(s_route_map)) {
    int32_t clat = 0, clon = 0;
    map_layer_get_center(s_route_map, &clat, &clon);
    comms_request_map_region(clat, clon, map_layer_get_fetch_radius_m(s_route_map));
  }
}

static void schedule_route_map_fetch(uint32_t delay_ms) {
  if (s_route_map_timer) {
    app_timer_cancel(s_route_map_timer);
    s_route_map_timer = NULL;
  }
  if (!s_route_map || !map_layer_needs_road_fetch(s_route_map)) return;
  if (delay_ms == 0) {
    route_map_timer_cb(NULL);
  } else {
    s_route_map_timer = app_timer_register(delay_ms, route_map_timer_cb, NULL);
  }
}

static void focus_route_map(void) {
  if (!s_route_map) return;
  AppState *st = model_get();
  const DirectionsData *dir = &st->directions;
  if (s_route_focus_leg >= 0 && s_route_focus_leg < (int16_t)dir->leg_count) {
    const DirLeg *leg = &dir->legs[s_route_focus_leg];
    map_layer_center_on_route_range(
        s_route_map, leg->poly_start, leg->poly_count,
        leg->stop_lat_e5, leg->stop_lon_e5,
        leg->title[0] ? leg->title : "Walk");
  } else {
    map_layer_center_on_route(s_route_map);
  }
}

static void directions_window_refresh(void) {
  AppState *st = model_get();
  vibes_short_pulse();
  comms_request_directions(s_dest_idx, (int16_t)st->directions.itin_idx);
  if (s_canvas) layer_mark_dirty(s_canvas);
  if (s_route_map) layer_mark_dirty(s_route_map);
}

#ifdef PBL_TOUCH
static bool s_touch_active = false;
static int16_t s_last_tx = 0;
static int16_t s_last_ty = 0;

static void route_touch_handler(const TouchEvent *event, void *context) {
  if (!s_route_map || event->non_navigational) return;
  switch (event->type) {
    case TouchEvent_Touchdown:
      s_touch_active = true;
      s_last_tx = event->x;
      s_last_ty = event->y;
      if (s_route_map_timer) {
        app_timer_cancel(s_route_map_timer);
        s_route_map_timer = NULL;
      }
      break;
    case TouchEvent_PositionUpdate:
      if (s_touch_active) {
        int16_t dx = event->x - s_last_tx;
        int16_t dy = event->y - s_last_ty;
        if (dx != 0 || dy != 0) {
          map_layer_pan_by_pixels(s_route_map, dx, dy);
          s_last_tx = event->x;
          s_last_ty = event->y;
        }
      }
      break;
    case TouchEvent_Liftoff:
      if (s_touch_active) {
        s_touch_active = false;
        schedule_route_map_fetch(220);
      }
      break;
  }
}
#endif

static void route_up_click(ClickRecognizerRef recognizer, void *context) {
  if (s_route_map && map_layer_zoom_in(s_route_map)) {
    schedule_route_map_fetch(220);
  }
}

static void route_down_click(ClickRecognizerRef recognizer, void *context) {
  if (s_route_map && map_layer_zoom_out(s_route_map)) {
    schedule_route_map_fetch(220);
  }
}

static void route_select_click(ClickRecognizerRef recognizer, void *context) {
  if (s_route_map) {
    focus_route_map();
    schedule_route_map_fetch(220);
  }
}

static void route_select_long(ClickRecognizerRef recognizer, void *context) {
  directions_window_refresh();
}

static void route_click_config(void *context) {
  window_single_click_subscribe(BUTTON_ID_UP, route_up_click);
  window_single_click_subscribe(BUTTON_ID_DOWN, route_down_click);
  window_single_click_subscribe(BUTTON_ID_SELECT, route_select_click);
  window_long_click_subscribe(BUTTON_ID_SELECT, 600, route_select_long, NULL);
}

static void route_win_load(Window *win) {
  Layer *root = window_get_root_layer(win);
  GRect bounds = layer_get_bounds(root);
  s_route_map = map_layer_create(bounds);
  map_layer_set_mode(s_route_map, MAP_MODE_FULL_ROUTE);
  focus_route_map();
  layer_add_child(root, s_route_map);
  schedule_route_map_fetch(0);
}

static void route_win_appear(Window *win) {
  if (s_route_map) {
    map_layer_set_active(s_route_map, true);
  }
#ifdef PBL_TOUCH
  window_set_touch_bridge_disabled(win, true);
  if (touch_service_is_enabled()) {
    touch_service_subscribe(route_touch_handler, NULL);
  }
#endif
}

static void route_win_disappear(Window *win) {
  if (s_route_map) {
    map_layer_set_active(s_route_map, false);
  }
#ifdef PBL_TOUCH
  s_touch_active = false;
  touch_service_unsubscribe();
  window_set_touch_bridge_disabled(win, false);
#endif
}

static void route_win_unload(Window *win) {
  if (s_route_map_timer) {
    app_timer_cancel(s_route_map_timer);
    s_route_map_timer = NULL;
  }
  map_layer_destroy(s_route_map);
  s_route_map = NULL;
  window_destroy(s_route_win);
  s_route_win = NULL;
}

static void push_route_map(int16_t focus_leg_idx) {
  s_route_focus_leg = focus_leg_idx;
  if (!s_route_win) {
    s_route_win = window_create();
    window_set_click_config_provider(s_route_win, route_click_config);
    window_set_window_handlers(s_route_win, (WindowHandlers) {
      .load = route_win_load,
      .appear = route_win_appear,
      .disappear = route_win_disappear,
      .unload = route_win_unload
    });
  } else {
    focus_route_map();
    schedule_route_map_fetch(0);
  }
  window_stack_push(s_route_win, true);
}

static int16_t dir_header_height(GRect bounds) {
  return (bounds.size.w >= 180) ? 48 : 42;
}

static int16_t leg_row_height(int16_t idx, uint8_t count) {
  if (idx == (int16_t)count) return 38;
  return 54;
}

static void ensure_visible(GRect bounds) {
  AppState *st = model_get();
  int16_t header_h = dir_header_height(bounds);
  int16_t view_h = bounds.size.h - header_h;
  int16_t total_rows = (int16_t)st->directions.leg_count + 1;

  int16_t y_top = 0;
  for (int16_t i = 0; i < s_sel_idx && i < total_rows; i++) {
    y_top += leg_row_height(i, st->directions.leg_count);
  }
  int16_t y_bot = y_top + leg_row_height(s_sel_idx, st->directions.leg_count);

  if (y_top < s_scroll_y) {
    s_scroll_y = y_top;
  } else if (y_bot > s_scroll_y + view_h) {
    s_scroll_y = y_bot - view_h;
  }
  if (s_scroll_y < 0) s_scroll_y = 0;
}

static void canvas_update_proc(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);
  AppState *st = model_get();
  const DirectionsData *dir = &st->directions;

  GFont f14 = fonts_get_system_font(FONT_KEY_GOTHIC_14);
  GFont f14b = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
  GFont f18b = fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD);
  bool wide = (bounds.size.w >= 180);
  int16_t header_h = dir_header_height(bounds);

  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  int16_t y = header_h - s_scroll_y;
  if (dir->loading) {
    graphics_context_set_text_color(ctx, GColorDarkGray);
    graphics_draw_text(ctx, "Planning Ireland transit route...", f18b,
                       GRect(12, header_h + 34, bounds.size.w - 24, 54),
                       GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
  } else {
    int16_t total_rows = (int16_t)dir->leg_count + 1;
    if (dir->leg_count == 0) {
      graphics_context_set_text_color(ctx, GColorDarkGray);
      graphics_draw_text(ctx, "No transit route found right now.", f14b,
                         GRect(12, header_h + 16, bounds.size.w - 24, 40),
                         GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
      y += 60;
    }

    for (int16_t i = 0; i < total_rows; i++) {
      int16_t rh = leg_row_height(i, dir->leg_count);
      if (y + rh > header_h && y < bounds.size.h) {
        bool selected = (i == s_sel_idx);

        if (i == (int16_t)dir->leg_count) {
          GColor bg = selected ? GColorDarkGreen : GColorBlack;
          graphics_context_set_fill_color(ctx, bg);
          graphics_fill_rect(ctx, GRect(6, y + 4, bounds.size.w - 12, rh - 8), 4, GCornersAll);
          graphics_context_set_text_color(ctx, GColorWhite);
          graphics_draw_text(ctx, "Show full route", f14b,
                             GRect(10, y + 9, bounds.size.w - 20, 20),
                             GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
        } else {
          const DirLeg *leg = &dir->legs[i];
          GColor mcol = model_mode_color(leg->mode);

          if (selected) {
            graphics_context_set_fill_color(ctx, GColorBlack);
            graphics_fill_rect(ctx, GRect(0, y, bounds.size.w, rh), 0, GCornerNone);
          } else {
            graphics_context_set_fill_color(ctx, GColorLightGray);
            graphics_fill_rect(ctx, GRect(24, y + rh - 1, bounds.size.w - 24, 1), 0, GCornerNone);
          }

          // Vertical Pebble Timeline Track on left (x = 13)
          int16_t track_x = 13;
          graphics_context_set_stroke_color(ctx, mcol);
          graphics_context_set_stroke_width(ctx, (leg->mode == MODE_WALK) ? 1 : 3);
          if (leg->mode == MODE_WALK) {
            for (int16_t dy = y + 14; dy < y + rh - 2; dy += 6) {
              graphics_draw_line(ctx, GPoint(track_x, dy), GPoint(track_x, dy + 3));
            }
          } else {
            graphics_draw_line(ctx, GPoint(track_x, y + 10), GPoint(track_x, y + rh));
          }
          // Stop node circle
          graphics_context_set_fill_color(ctx, mcol);
          graphics_fill_circle(ctx, GPoint(track_x, y + 14), 5);
          graphics_context_set_fill_color(ctx, GColorWhite);
          graphics_fill_circle(ctx, GPoint(track_x, y + 14), 2);

          // Mode / route badge + duration
          int16_t rx = 24;
          int16_t pill_w = (bounds.size.w >= 180) ? 46 : 38;
          graphics_context_set_fill_color(ctx, mcol);
          graphics_fill_rect(ctx, GRect(rx, y + 5, pill_w, 16), 3, GCornersAll);
          graphics_context_set_text_color(ctx, GColorWhite);
          graphics_draw_text(ctx, leg->badge[0] ? leg->badge : model_mode_short(leg->mode),
                             f14b, GRect(rx + 1, y + 4, pill_w - 2, 16),
                             GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);

          char dur_buf[24];
          if (leg->mode == MODE_WALK) {
            char dist_s[10];
            model_format_distance(leg->distance_m, dist_s, sizeof(dist_s));
            snprintf(dur_buf, sizeof(dur_buf), "%um · %s", (unsigned)leg->duration_min, dist_s);
          } else {
            snprintf(dur_buf, sizeof(dur_buf), "%um%s", (unsigned)leg->duration_min,
                     leg->is_live ? " · LIVE" : "");
          }
          graphics_context_set_text_color(ctx, selected
                                                   ? (leg->is_live ? GColorMintGreen : GColorChromeYellow)
                                                   : (leg->is_live ? GColorDarkGreen : GColorDarkGray));
          graphics_draw_text(ctx, dur_buf, f14b,
                             GRect(rx + pill_w + 5, y + 4, bounds.size.w - rx - pill_w - 10, 16),
                             GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

          // Main instruction / stop title
          graphics_context_set_text_color(ctx, selected ? GColorWhite : GColorBlack);
          graphics_draw_text(ctx, leg->title, f14b,
                             GRect(rx, y + 21, bounds.size.w - rx - 6, 16),
                             GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

          // Subtitle (alighting / time range / headsign)
          graphics_context_set_text_color(ctx, selected ? GColorLightGray : GColorDarkGray);
          graphics_draw_text(ctx, leg->subtitle, f14,
                             GRect(rx, y + 36, bounds.size.w - rx - 6, 16),
                             GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
        }
      }
      y += rh;
    }
  }

  // Top Header Banner
  graphics_context_set_fill_color(ctx, GColorCobaltBlue);
  graphics_fill_rect(ctx, GRect(0, 0, bounds.size.w, header_h), 0, GCornerNone);
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, GRect(0, header_h - 2, bounds.size.w, 2), 0, GCornerNone);

  int16_t pad_x = 6;
  int16_t pill_w = 40;
  int16_t pill_h = 16;
  int16_t pill_x = bounds.size.w - pad_x - pill_w;
  int16_t pill_y = wide ? 5 : 3;

  // Line 1: Destination name (left) + current time pill (right)
  char hdr_top[36];
  snprintf(hdr_top, sizeof(hdr_top), "%s", dir->dest_name[0] ? dir->dest_name : "Destination");
  graphics_context_set_text_color(ctx, GColorWhite);
  graphics_draw_text(ctx, hdr_top, wide ? f18b : f14b,
                     GRect(pad_x, wide ? 1 : 2, pill_x - pad_x - 4, wide ? 22 : 18),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

  time_t now = time(NULL);
  struct tm *lt = localtime(&now);
  char clock_buf[8];
  if (lt) {
    strftime(clock_buf, sizeof(clock_buf), clock_is_24h_style() ? "%H:%M" : "%I:%M", lt);
  } else {
    snprintf(clock_buf, sizeof(clock_buf), "--:--");
  }
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, GRect(pill_x, pill_y, pill_w, pill_h), 3, GCornersAll);
  graphics_context_set_text_color(ctx, GColorWhite);
  graphics_draw_text(ctx, clock_buf, f14b,
                     GRect(pill_x + 2, pill_y - 2, pill_w - 4, pill_h + 2),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);

  // Line 2: Depart (left border) + Arrive (right border)
  int16_t row2_y = header_h - (wide ? 21 : 19);
  graphics_context_set_text_color(ctx, GColorMintGreen);
  if (dir->loading) {
    graphics_draw_text(ctx, "Searching TFI network...", f14b,
                       GRect(pad_x, row2_y, bounds.size.w - pad_x * 2, 16),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
  } else {
    GFont row2_font = wide ? f14b : f14;
    int16_t half_w = (bounds.size.w - pad_x * 2) / 2 + 4;
    char dep_buf[20];
    char arr_buf[20];
    snprintf(dep_buf, sizeof(dep_buf), "Depart: %s",
             dir->depart_time[0] ? dir->depart_time : "--:--");
    snprintf(arr_buf, sizeof(arr_buf), "Arrive: %s",
             dir->arrive_time[0] ? dir->arrive_time : "--:--");
    graphics_draw_text(ctx, dep_buf, row2_font,
                       GRect(pad_x, row2_y, half_w, 16),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
    graphics_draw_text(ctx, arr_buf, row2_font,
                       GRect(bounds.size.w - pad_x - half_w, row2_y, half_w, 16),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentRight, NULL);
  }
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
  if (s_sel_idx < (int16_t)st->directions.leg_count) {
    s_sel_idx++;
    ensure_visible(layer_get_bounds(s_canvas));
    layer_mark_dirty(s_canvas);
  }
}

static void select_click_handler(ClickRecognizerRef recognizer, void *context) {
  AppState *st = model_get();
  const DirectionsData *dir = &st->directions;
  if (dir->loading) return;

  if (s_sel_idx == (int16_t)dir->leg_count) {
    push_route_map(-1);
  } else if (s_sel_idx >= 0 && s_sel_idx < (int16_t)dir->leg_count) {
    const DirLeg *leg = &dir->legs[s_sel_idx];
    if (leg->mode == MODE_WALK) {
      push_route_map(s_sel_idx);
    } else if (leg->stop_lat_e5 != 0 || leg->stop_lon_e5 != 0) {
      comms_request_stop_detail(-1, leg->stop_name[0] ? leg->stop_name : leg->title,
                                leg->stop_lat_e5, leg->stop_lon_e5);
      detail_window_push();
    } else {
      push_route_map(s_sel_idx);
    }
  }
}

static void select_long_handler(ClickRecognizerRef recognizer, void *context) {
  directions_window_refresh();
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
  s_scroll_y = 0;

  s_canvas = layer_create(bounds);
  layer_set_update_proc(s_canvas, canvas_update_proc);
  layer_add_child(root, s_canvas);
}

static void window_unload(Window *window) {
  layer_destroy(s_canvas);
  s_canvas = NULL;
  window_destroy(s_window);
  s_window = NULL;
}

void directions_window_push(int16_t dest_idx) {
  s_dest_idx = dest_idx;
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

void directions_window_on_data(uint32_t flags) {
  if (s_canvas && (flags & (UPDATE_DIRECTIONS | UPDATE_STATUS))) {
    AppState *st = model_get();
    if (s_sel_idx > (int16_t)st->directions.leg_count) {
      s_sel_idx = 0;
    }
    ensure_visible(layer_get_bounds(s_canvas));
    layer_mark_dirty(s_canvas);
  }
  if (s_route_map && (flags & (UPDATE_DIRECTIONS | UPDATE_MAP))) {
    if ((flags & UPDATE_DIRECTIONS) && map_layer_get_mode(s_route_map) == MAP_MODE_FULL_ROUTE) {
      focus_route_map();
      schedule_route_map_fetch(220);
    } else {
      layer_mark_dirty(s_route_map);
    }
  }
}

void directions_window_on_tick(void) {
  if (s_canvas) layer_mark_dirty(s_canvas);
  if (s_route_map) layer_mark_dirty(s_route_map);
}

bool directions_window_refresh_if_top(void) {
  Window *top = window_stack_get_top_window();
  if (top && (top == s_window || top == s_route_win)) {
    directions_window_refresh();
    return true;
  }
  return false;
}
