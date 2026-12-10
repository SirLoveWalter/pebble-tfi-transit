#include "main_window.h"
#include "model.h"
#include "comms.h"
#include "map_layer.h"
#include "detail_window.h"
#include "directions_window.h"
#include <stdio.h>
#include <stdlib.h>

typedef enum {
  MODE_LANDING = 0,
  MODE_NEARBY_LIST = 1,
  MODE_DESTINATIONS = 2,
  MODE_FULL_MAP = 3
} MainViewMode;

static Window *s_window = NULL;
static MapLayer *s_map_layer = NULL;
static Layer *s_nearby_layer = NULL;
static Layer *s_dest_layer = NULL;

static MainViewMode s_mode = MODE_LANDING;
static int16_t s_nearby_idx = 0;
static int16_t s_nearby_scroll_y = 0;
static int16_t s_dest_idx = 0;
static int16_t s_dest_scroll_y = 0;

static bool s_save_toast = false;
static AppTimer *s_toast_timer = NULL;
static AppTimer *s_vehicle_timer = NULL;
static AppTimer *s_pan_fetch_timer = NULL;
static AppTimer *s_saved_map_timer = NULL;
static int32_t s_saved_fetch_lat_e5 = 0;
static int32_t s_saved_fetch_lon_e5 = 0;
static bool s_window_visible = false;

#define SAVED_DIVIDER_H 5

typedef enum {
  SAVED_ROW_ACTION = 0,
  SAVED_ROW_DEST = 1,
  SAVED_ROW_STOP = 2
} SavedRowKind;

#ifdef PBL_TOUCH
static bool s_touch_down = false;
static int16_t s_touch_start_x = 0;
static int16_t s_touch_start_y = 0;
static int16_t s_touch_last_x = 0;
static int16_t s_touch_last_y = 0;
static int16_t s_touch_total_move = 0;
#endif

static int16_t list_header_h(GRect bounds) {
  return (bounds.size.w >= 180) ? 22 : 18;
}

static int16_t nearby_row_h(GRect bounds) {
  return (bounds.size.w >= 180) ? 48 : 36;
}

static int16_t dest_row_h(GRect bounds) {
  return (bounds.size.w >= 180) ? 43 : 32;
}

static void ensure_nearby_visible(void) {
  if (!s_nearby_layer) return;
  GRect b = layer_get_bounds(s_nearby_layer);
  int16_t rh = nearby_row_h(b);
  int16_t view_h = b.size.h;
  if (view_h <= 0) return;
  int16_t top = s_nearby_idx * rh;
  int16_t bot = top + rh;
  if (top < s_nearby_scroll_y) {
    s_nearby_scroll_y = top;
  } else if (bot > s_nearby_scroll_y + view_h) {
    s_nearby_scroll_y = bot - view_h;
  }
  if (s_nearby_scroll_y < 0) s_nearby_scroll_y = 0;
}

static int16_t saved_total_rows(const AppState *st) {
  return (int16_t)1 + (int16_t)st->dest_count + (int16_t)st->saved_stop_count;
}

static bool saved_has_divider(const AppState *st) {
  return (st->dest_count > 0 && st->saved_stop_count > 0);
}

static SavedRowKind saved_classify_row(int16_t visual_row, const AppState *st, int16_t *out_idx) {
  int16_t total = saved_total_rows(st);
  if (visual_row <= 0) {
    if (out_idx) *out_idx = -1;
    return SAVED_ROW_ACTION;
  }
  if (visual_row <= (int16_t)st->dest_count) {
    if (out_idx) *out_idx = (int16_t)st->dest_count - visual_row;
    return SAVED_ROW_DEST;
  }
  if (visual_row < total) {
    if (out_idx) *out_idx = (total - 1) - visual_row;
    return SAVED_ROW_STOP;
  }
  if (out_idx) *out_idx = -1;
  return SAVED_ROW_ACTION;
}

static int16_t saved_row_height(int16_t visual_row, const AppState *st, GRect bounds) {
  SavedRowKind kind = saved_classify_row(visual_row, st, NULL);
  return (kind == SAVED_ROW_STOP) ? nearby_row_h(bounds) : dest_row_h(bounds);
}

static int16_t saved_content_height(const AppState *st, GRect bounds) {
  int16_t total = saved_total_rows(st);
  int16_t h = 0;
  for (int16_t i = 0; i < total; i++) {
    h += saved_row_height(i, st, bounds);
  }
  if (saved_has_divider(st)) h += SAVED_DIVIDER_H;
  return h;
}

static int16_t saved_row_top(int16_t visual_row, const AppState *st, GRect bounds) {
  int16_t y = 0;
  bool has_div = saved_has_divider(st);
  for (int16_t i = 0; i < visual_row; i++) {
    y += saved_row_height(i, st, bounds);
    if (has_div && i == (int16_t)st->dest_count) {
      y += SAVED_DIVIDER_H;
    }
  }
  return y;
}

static void ensure_dest_visible(void) {
  if (!s_dest_layer) return;
  AppState *st = model_get();
  GRect b = layer_get_bounds(s_dest_layer);
  int16_t hh = list_header_h(b);
  int16_t view_h = b.size.h - hh;
  if (view_h <= 0) return;
  int16_t total_h = saved_content_height(st, b);
  if (total_h <= view_h) {
    s_dest_scroll_y = 0;
    return;
  }
  int16_t top = saved_row_top(s_dest_idx, st, b);
  int16_t rh = saved_row_height(s_dest_idx, st, b);
  int16_t bot = top + rh;
  if (s_dest_idx == (int16_t)st->dest_count + 1 && saved_has_divider(st)) {
    int16_t adj_top = top - SAVED_DIVIDER_H;
    if (adj_top < s_dest_scroll_y) s_dest_scroll_y = adj_top;
  }
  if (top < s_dest_scroll_y) {
    s_dest_scroll_y = top;
  } else if (bot > s_dest_scroll_y + view_h) {
    s_dest_scroll_y = bot - view_h;
  }
  int16_t max_scroll = total_h - view_h;
  if (s_dest_scroll_y > max_scroll) s_dest_scroll_y = max_scroll;
  if (s_dest_scroll_y < 0) s_dest_scroll_y = 0;
}

static void saved_map_timer_cb(void *ctx) {
  s_saved_map_timer = NULL;
  if (s_mode != MODE_DESTINATIONS || !s_map_layer) return;
  comms_request_map_region(s_saved_fetch_lat_e5, s_saved_fetch_lon_e5,
                           map_layer_get_fetch_radius_m(s_map_layer));
}

static void restore_user_map_if_far(void) {
  AppState *st = model_get();
  int16_t rdx = 0, rdy = 0;
  model_latlon_to_meters(st->user_lat_e5, st->user_lon_e5,
                         st->roads_origin_lat_e5, st->roads_origin_lon_e5, &rdx, &rdy);
  if (abs(rdx) > 350 || abs(rdy) > 350) {
    comms_request_map_region(st->user_lat_e5, st->user_lon_e5, 900);
  }
}

static void sync_saved_selection_to_map(void) {
  if (!s_map_layer) return;
  AppState *st = model_get();
  int16_t item_idx = -1;
  SavedRowKind kind = saved_classify_row(s_dest_idx, st, &item_idx);
  if (kind == SAVED_ROW_STOP && item_idx >= 0 && item_idx < (int16_t)st->saved_stop_count) {
    const NearbyItem *ss = &st->saved_stops[item_idx];
    map_layer_set_highlighted_dest(s_map_layer, -1);
    map_layer_set_highlighted_saved_stop(s_map_layer, item_idx);

    int16_t rdx = 0, rdy = 0;
    model_latlon_to_meters(ss->lat_e5, ss->lon_e5,
                           st->roads_origin_lat_e5, st->roads_origin_lon_e5, &rdx, &rdy);
    if (abs(rdx) > 350 || abs(rdy) > 350) {
      s_saved_fetch_lat_e5 = ss->lat_e5;
      s_saved_fetch_lon_e5 = ss->lon_e5;
      if (s_saved_map_timer) app_timer_cancel(s_saved_map_timer);
      s_saved_map_timer = app_timer_register(280, saved_map_timer_cb, NULL);
    } else if (s_saved_map_timer) {
      app_timer_cancel(s_saved_map_timer);
      s_saved_map_timer = NULL;
    }
  } else {
    if (s_saved_map_timer) {
      app_timer_cancel(s_saved_map_timer);
      s_saved_map_timer = NULL;
    }
    map_layer_set_highlighted_saved_stop(s_map_layer, -1);
    map_layer_set_highlighted_dest(s_map_layer, (kind == SAVED_ROW_DEST) ? item_idx : -1);
    map_layer_center_on_user(s_map_layer);
    restore_user_map_if_far();
  }
}

#ifdef PBL_TOUCH
static void pan_fetch_timer_cb(void *ctx) {
  s_pan_fetch_timer = NULL;
  if (s_mode != MODE_FULL_MAP || !s_map_layer) return;
  AppState *st = model_get();
  int32_t clat = 0, clon = 0;
  map_layer_get_center(s_map_layer, &clat, &clon);
  int16_t dx = 0, dy = 0;
  model_latlon_to_meters(clat, clon, st->roads_origin_lat_e5, st->roads_origin_lon_e5, &dx, &dy);
  int32_t dist2 = (int32_t)dx * dx + (int32_t)dy * dy;
  if (dist2 > 260 * 260) {
    comms_request_map_region(clat, clon, map_layer_get_fetch_radius_m(s_map_layer));
  }
}
#endif

static void vehicle_refresh_timer_cb(void *ctx) {
  s_vehicle_timer = NULL;
  if (s_mode == MODE_FULL_MAP && s_window_visible && s_map_layer) {
    int32_t clat = 0, clon = 0;
    map_layer_get_center(s_map_layer, &clat, &clon);
    comms_request_refresh_vehicles(clat, clon, map_layer_get_fetch_radius_m(s_map_layer));
    s_vehicle_timer = app_timer_register(25000, vehicle_refresh_timer_cb, NULL);
  }
}

static void toast_timer_cb(void *ctx) {
  s_toast_timer = NULL;
  s_save_toast = false;
  if (s_dest_layer) layer_mark_dirty(s_dest_layer);
}

static void update_touch_subscription(void) {
  if (!s_window) return;
#ifdef PBL_TOUCH
  if (s_mode == MODE_FULL_MAP && s_window_visible) {
    window_set_touch_bridge_disabled(s_window, true);
    if (touch_service_is_enabled()) {
      // Unsubscribe first to ensure no duplicate subscription
      touch_service_unsubscribe();
      extern void main_map_touch_handler(const TouchEvent *event, void *context);
      touch_service_subscribe(main_map_touch_handler, NULL);
    }
  } else {
    s_touch_down = false;
    touch_service_unsubscribe();
    window_set_touch_bridge_disabled(s_window, false);
  }
#endif
}

#ifdef PBL_TOUCH
void main_map_touch_handler(const TouchEvent *event, void *context) {
  if (s_mode != MODE_FULL_MAP || !s_map_layer || event->non_navigational) return;
  switch (event->type) {
    case TouchEvent_Touchdown:
      s_touch_down = true;
      s_touch_start_x = event->x;
      s_touch_start_y = event->y;
      s_touch_last_x = event->x;
      s_touch_last_y = event->y;
      s_touch_total_move = 0;
      if (s_pan_fetch_timer) {
        app_timer_cancel(s_pan_fetch_timer);
        s_pan_fetch_timer = NULL;
      }
      break;
    case TouchEvent_PositionUpdate:
      if (s_touch_down) {
        int16_t dx = event->x - s_touch_last_x;
        int16_t dy = event->y - s_touch_last_y;
        s_touch_total_move += (int16_t)(abs(dx) + abs(dy));
        if (dx != 0 || dy != 0) {
          map_layer_pan_by_pixels(s_map_layer, dx, dy);
          s_touch_last_x = event->x;
          s_touch_last_y = event->y;
        }
      }
      break;
    case TouchEvent_Liftoff:
      if (s_touch_down) {
        s_touch_down = false;
        if (s_touch_total_move < 10) {
          if (map_layer_handle_tap(s_map_layer, event->x, event->y)) {
            // Subtle tactile tap feedback on pin selection
            vibes_enqueue_custom_pattern((VibePattern) {
              .durations = (uint32_t[]){ 20 },
              .num_segments = 1
            });
          }
        } else {
          if (s_pan_fetch_timer) app_timer_cancel(s_pan_fetch_timer);
          s_pan_fetch_timer = app_timer_register(240, pan_fetch_timer_cb, NULL);
        }
      }
      break;
  }
}
#endif

static void animate_layer_to(Layer *layer, GRect target, bool animate) {
  if (!layer) return;
  GRect current = layer_get_frame(layer);
  if (grect_equal(&current, &target)) return;
  if (!animate) {
    layer_set_frame(layer, target);
    return;
  }
  PropertyAnimation *anim = property_animation_create_layer_frame(layer, &current, &target);
  if (!anim) {
    layer_set_frame(layer, target);
    return;
  }
  Animation *a = property_animation_get_animation(anim);
  animation_set_duration(a, 200);
  animation_set_curve(a, AnimationCurveEaseOut);
  animation_schedule(a);
}

static void apply_mode(MainViewMode new_mode, bool animate) {
  if (!s_window) return;
  GRect b = layer_get_bounds(window_get_root_layer(s_window));
  int16_t w = b.size.w;
  int16_t h = b.size.h;
  int16_t h_third = h / 3;
  int16_t h_two_thirds = h - h_third;

  s_mode = new_mode;
  animation_unschedule_all();

  if (s_vehicle_timer) {
    app_timer_cancel(s_vehicle_timer);
    s_vehicle_timer = NULL;
  }
  if (s_pan_fetch_timer) {
    app_timer_cancel(s_pan_fetch_timer);
    s_pan_fetch_timer = NULL;
  }
  if (s_saved_map_timer) {
    app_timer_cancel(s_saved_map_timer);
    s_saved_map_timer = NULL;
  }

  switch (s_mode) {
    case MODE_LANDING:
      map_layer_set_mode(s_map_layer, MAP_MODE_TOP_FOCUSED);
      map_layer_set_highlighted_nearby(s_map_layer, -1);
      map_layer_set_highlighted_saved_stop(s_map_layer, -1);
      map_layer_center_on_user(s_map_layer);
      restore_user_map_if_far();
      animate_layer_to(s_map_layer, GRect(0, 0, w, h_third), animate);
      animate_layer_to(s_nearby_layer, GRect(0, h_third, w, h_two_thirds), animate);
      animate_layer_to(s_dest_layer, GRect(0, -h_two_thirds, w, h_two_thirds), animate);
      break;

    case MODE_NEARBY_LIST:
      map_layer_set_mode(s_map_layer, MAP_MODE_TOP_PASSIVE);
      map_layer_set_highlighted_saved_stop(s_map_layer, -1);
      map_layer_set_highlighted_nearby(s_map_layer, s_nearby_idx);
      restore_user_map_if_far();
      animate_layer_to(s_map_layer, GRect(0, 0, w, h_third), animate);
      animate_layer_to(s_nearby_layer, GRect(0, h_third, w, h_two_thirds), animate);
      animate_layer_to(s_dest_layer, GRect(0, -h_two_thirds, w, h_two_thirds), animate);
      break;

    case MODE_DESTINATIONS:
      map_layer_set_mode(s_map_layer, MAP_MODE_BOTTOM_PASSIVE);
      sync_saved_selection_to_map();
      animate_layer_to(s_dest_layer, GRect(0, 0, w, h_two_thirds), animate);
      animate_layer_to(s_map_layer, GRect(0, h_two_thirds, w, h_third), animate);
      animate_layer_to(s_nearby_layer, GRect(0, h, w, h_two_thirds), animate);
      break;

    case MODE_FULL_MAP:
      map_layer_set_mode(s_map_layer, MAP_MODE_FULL_EXPLORE);
      map_layer_set_highlighted_saved_stop(s_map_layer, -1);
      map_layer_clear_selection(s_map_layer);
      animate_layer_to(s_map_layer, GRect(0, 0, w, h), animate);
      animate_layer_to(s_nearby_layer, GRect(0, h, w, h_two_thirds), animate);
      animate_layer_to(s_dest_layer, GRect(0, -h_two_thirds, w, h_two_thirds), animate);
      s_vehicle_timer = app_timer_register(25000, vehicle_refresh_timer_cb, NULL);
      break;
  }

  update_touch_subscription();
  layer_mark_dirty(s_nearby_layer);
  layer_mark_dirty(s_dest_layer);
  layer_mark_dirty(s_map_layer);
}

static void draw_stop_row(GContext *ctx, const NearbyItem *it, int16_t y, int16_t w,
                          int16_t rh, bool wide, bool selected, bool draw_bottom_sep) {
  GFont f14 = fonts_get_system_font(FONT_KEY_GOTHIC_14);
  GFont f14b = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
  GFont f18b = fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD);
  GFont f24b = fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD);

  GColor mcol = model_mode_color(it->mode);

  if (selected) {
    graphics_context_set_fill_color(ctx, GColorBlack);
    graphics_fill_rect(ctx, GRect(0, y, w, rh), 0, GCornerNone);
  } else if (draw_bottom_sep) {
    graphics_context_set_fill_color(ctx, GColorLightGray);
    graphics_fill_rect(ctx, GRect(0, y + rh - 1, w, 1), 0, GCornerNone);
  }

  // Large route badge on left (no distance below)
  int16_t pill_w = wide ? 50 : 36;
  int16_t pill_h = wide ? 34 : 26;
  GRect pill = GRect(wide ? 6 : 4, y + (rh - pill_h) / 2, pill_w, pill_h);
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

  // Minutes-until-arrival right column (no clock hour, no "+Nm" delay text; red if delayed)
  int16_t eta_w = wide ? 46 : 36;
  int16_t eta_x = w - eta_w - 4;
  bool delayed = (it->delay_min > 0);
  GColor eta_col;
  if (it->cancelled || delayed) {
    eta_col = GColorRed;
  } else if (it->eta_mins == 0) {
    eta_col = selected ? GColorMintGreen : GColorDarkGreen;
  } else {
    eta_col = selected ? GColorWhite : GColorBlack;
  }
  GColor unit_col = (it->cancelled || delayed)
                        ? GColorRed
                        : (selected ? GColorLightGray : GColorDarkGray);

  if (it->cancelled) {
    graphics_context_set_text_color(ctx, GColorRed);
    graphics_draw_text(ctx, "CANC", f18b,
                       GRect(eta_x, y + (rh - 22) / 2, eta_w, 22),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
  } else if (it->eta_mins <= ETA_UNKNOWN) {
    graphics_context_set_text_color(ctx, eta_col);
    graphics_draw_text(ctx, "--", wide ? f24b : f18b,
                       GRect(eta_x, y + (rh - 26) / 2, eta_w, 26),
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
                       GRect(eta_x, y + (rh - 22) / 2, eta_w, 22),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
  }

  if (it->is_live && !it->cancelled && it->eta_mins >= 0) {
    GColor dot_col = delayed ? GColorRed : (selected ? GColorMintGreen : GColorDarkGreen);
    graphics_context_set_fill_color(ctx, dot_col);
    graphics_fill_circle(ctx, GPoint(eta_x + 4, y + (wide ? 35 : 26)), 2);
  }

  // Stop Name & Headsign center column
  int16_t tx = (wide ? 62 : 44);
  int16_t tw = eta_x - tx - 2;
  graphics_context_set_text_color(ctx, selected ? GColorWhite : GColorBlack);
  graphics_draw_text(ctx, it->stop_name, wide ? f18b : f14b,
                     GRect(tx, y + (wide ? 5 : 2), tw, wide ? 22 : 16),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

  char sub[34];
  if (it->headsign[0]) {
    snprintf(sub, sizeof(sub), "%s", it->headsign);
  } else {
    snprintf(sub, sizeof(sub), "%s · %s", model_mode_short(it->mode),
             it->stop_code[0] ? it->stop_code : "Tap for ETAs");
  }
  graphics_context_set_text_color(ctx, selected ? GColorMintGreen : GColorDarkGray);
  graphics_draw_text(ctx, sub, f14,
                     GRect(tx, y + (wide ? 26 : 18), tw, 15),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
}

static void draw_nearby_layer(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);
  AppState *st = model_get();
  bool list_focused = (s_mode == MODE_NEARBY_LIST);

  GFont f14 = fonts_get_system_font(FONT_KEY_GOTHIC_14);
  GFont f14b = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);

  int16_t rh = nearby_row_h(bounds);
  bool wide = (bounds.size.w >= 180);

  // White paper background
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  int16_t y = -s_nearby_scroll_y;
  if (st->nearby_count == 0) {
    graphics_context_set_text_color(ctx, GColorDarkGray);
    const char *msg = st->nearby_loading ? "Finding nearest Irish transit stops..."
                                         : (st->status_msg[0] ? st->status_msg : "No stops nearby");
    graphics_draw_text(ctx, msg, f14b,
                       GRect(10, bounds.size.h / 2 - 34, bounds.size.w - 20, 44),
                       GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
    graphics_draw_text(ctx, "Hold SEL to refresh · UP Saved", f14,
                       GRect(10, bounds.size.h / 2 + 12, bounds.size.w - 20, 34),
                       GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
    return;
  }

  for (uint8_t i = 0; i < st->nearby_count; i++) {
    if (y + rh > 0 && y < bounds.size.h) {
      bool selected = (list_focused && (int16_t)i == s_nearby_idx);
      draw_stop_row(ctx, &st->nearby[i], y, bounds.size.w, rh, wide, selected, true);
    }
    y += rh;
  }
}

static void draw_dest_icon(GContext *ctx, uint8_t cat, GRect box, bool selected) {
  GColor bg = GColorCobaltBlue;
  switch (cat) {
    case CAT_HOME: bg = GColorDarkGreen; break;
    case CAT_WORK: bg = GColorOrange; break;
    case CAT_AIRPORT: bg = GColorVividCerulean; break;
    case CAT_RAIL: bg = GColorCobaltBlue; break;
    case CAT_UNI: bg = GColorPurple; break;
    default: bg = GColorRed; break;
  }
  graphics_context_set_fill_color(ctx, bg);
  graphics_fill_rect(ctx, box, 4, GCornersAll);

  // Crisp minimalist glyph inside icon badge
  graphics_context_set_fill_color(ctx, GColorWhite);
  int16_t cx = box.origin.x + box.size.w / 2;
  int16_t cy = box.origin.y + box.size.h / 2;
  if (cat == CAT_HOME) {
    graphics_fill_rect(ctx, GRect(cx - 5, cy - 1, 10, 7), 0, GCornerNone);
    graphics_fill_rect(ctx, GRect(cx - 7, cy - 4, 14, 3), 0, GCornerNone);
    graphics_fill_rect(ctx, GRect(cx - 3, cy - 7, 6, 3), 0, GCornerNone);
  } else if (cat == CAT_RAIL) {
    graphics_fill_rect(ctx, GRect(cx - 5, cy - 6, 10, 11), 2, GCornersAll);
    graphics_context_set_fill_color(ctx, bg);
    graphics_fill_rect(ctx, GRect(cx - 3, cy - 4, 6, 4), 0, GCornerNone);
  } else if (cat == CAT_AIRPORT) {
    graphics_fill_rect(ctx, GRect(cx - 1, cy - 7, 3, 14), 0, GCornerNone);
    graphics_fill_rect(ctx, GRect(cx - 7, cy - 2, 14, 3), 0, GCornerNone);
    graphics_fill_rect(ctx, GRect(cx - 4, cy + 4, 8, 2), 0, GCornerNone);
  } else {
    graphics_fill_circle(ctx, GPoint(cx, cy - 1), 4);
    graphics_fill_rect(ctx, GRect(cx - 1, cy + 2, 3, 4), 0, GCornerNone);
  }
  (void)selected;
}

static void draw_dest_layer(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);
  AppState *st = model_get();

  GFont f14 = fonts_get_system_font(FONT_KEY_GOTHIC_14);
  GFont f14b = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
  GFont f18b = fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD);

  int16_t hh = list_header_h(bounds);
  bool wide = (bounds.size.w >= 180);

  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  // Split Saved list (no section labels):
  // Row 0: "+ Save Current Location"
  // Rows 1..dest_count: saved destinations in added order (oldest..newest)
  // 5px gray divider (when both destinations and saved stops exist)
  // Bottom rows: saved stops ordered by proximity (farthest..nearest, so user lands on nearest)
  int16_t total_rows = saved_total_rows(st);
  bool has_div = saved_has_divider(st);
  int16_t view_h = bounds.size.h - hh;
  int16_t total_h = saved_content_height(st, bounds);
  int16_t base_y = (total_h < view_h) ? (hh + view_h - total_h) : hh;
  int16_t y = base_y - s_dest_scroll_y;

  for (int16_t i = 0; i < total_rows; i++) {
    int16_t item_idx = -1;
    SavedRowKind kind = saved_classify_row(i, st, &item_idx);
    int16_t rh = (kind == SAVED_ROW_STOP) ? nearby_row_h(bounds) : dest_row_h(bounds);

    if (y + rh > hh && y < bounds.size.h) {
      bool selected = (s_mode == MODE_DESTINATIONS && i == s_dest_idx);

      if (kind == SAVED_ROW_ACTION) {
        GColor bg = selected ? GColorDarkGreen : GColorLightGray;
        graphics_context_set_fill_color(ctx, bg);
        graphics_fill_rect(ctx, GRect(6, y + 4, bounds.size.w - 12, rh - 8), 4, GCornersAll);
        graphics_context_set_text_color(ctx, selected ? GColorWhite : GColorBlack);
        const char *lbl = s_save_toast ? "Saved Current Area!" : "+ Save Current Location";
        graphics_draw_text(ctx, lbl, f14b, GRect(10, y + (wide ? 11 : 6), bounds.size.w - 20, 20),
                           GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
      } else if (kind == SAVED_ROW_DEST) {
        const SavedDest *d = &st->dests[item_idx];
        bool draw_sep = !(has_div && i == (int16_t)st->dest_count);
        if (selected) {
          graphics_context_set_fill_color(ctx, GColorBlack);
          graphics_fill_rect(ctx, GRect(0, y, bounds.size.w, rh), 0, GCornerNone);
        } else if (draw_sep) {
          graphics_context_set_fill_color(ctx, GColorLightGray);
          graphics_fill_rect(ctx, GRect(0, y + rh - 1, bounds.size.w, 1), 0, GCornerNone);
        }

        int16_t icon_sz = wide ? 26 : 20;
        draw_dest_icon(ctx, d->category, GRect(7, y + (rh - icon_sz) / 2, icon_sz, icon_sz), selected);

        int16_t tx = 7 + icon_sz + 7;
        int16_t tw = bounds.size.w - tx - 24;
        graphics_context_set_text_color(ctx, selected ? GColorWhite : GColorBlack);
        graphics_draw_text(ctx, d->name, wide ? f18b : f14b,
                           GRect(tx, y + 2, tw, wide ? 21 : 16),
                           GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

        char dist_s[10];
        model_format_distance((uint32_t)d->dist_100m * 100U, dist_s, sizeof(dist_s));
        char sub[40];
        snprintf(sub, sizeof(sub), "%s · %s", dist_s, d->subtitle[0] ? d->subtitle : "Ireland");
        graphics_context_set_text_color(ctx, selected ? GColorMintGreen : GColorDarkGray);
        graphics_draw_text(ctx, sub, f14,
                           GRect(tx, y + (wide ? 23 : 16), tw + 12, 15),
                           GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

        if (selected) {
          graphics_context_set_text_color(ctx, GColorChromeYellow);
          graphics_draw_text(ctx, ">", f18b,
                             GRect(bounds.size.w - 20, y + (wide ? 8 : 4), 14, 24),
                             GTextOverflowModeFill, GTextAlignmentRight, NULL);
        }
      } else if (kind == SAVED_ROW_STOP && item_idx >= 0 && item_idx < (int16_t)st->saved_stop_count) {
        draw_stop_row(ctx, &st->saved_stops[item_idx], y, bounds.size.w, rh, wide, selected, true);
      }
    }
    y += rh;

    if (has_div && i == (int16_t)st->dest_count) {
      if (y + SAVED_DIVIDER_H > hh && y < bounds.size.h) {
        graphics_context_set_fill_color(ctx, GColorLightGray);
        graphics_fill_rect(ctx, GRect(0, y, bounds.size.w, SAVED_DIVIDER_H), 0, GCornerNone);
      }
      y += SAVED_DIVIDER_H;
    }
  }

  // Header bar
  graphics_context_set_fill_color(ctx, GColorCobaltBlue);
  graphics_fill_rect(ctx, GRect(0, 0, bounds.size.w, hh), 0, GCornerNone);
  graphics_context_set_text_color(ctx, GColorWhite);
  graphics_draw_text(ctx, "Saved", f14b, GRect(6, 2, bounds.size.w - 46, hh - 2),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

  char cnt_s[10];
  snprintf(cnt_s, sizeof(cnt_s), "%u", (unsigned)(st->saved_stop_count + st->dest_count));
  graphics_context_set_text_color(ctx, GColorChromeYellow);
  graphics_draw_text(ctx, cnt_s, f14b, GRect(bounds.size.w - 40, 2, 34, hh - 2),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentRight, NULL);
}

static void up_click_handler(ClickRecognizerRef recognizer, void *context) {
  AppState *st = model_get();
  if (s_mode == MODE_LANDING) {
    s_dest_idx = saved_total_rows(st) - 1;
    if (s_dest_idx < 0) s_dest_idx = 0;
    ensure_dest_visible();
    apply_mode(MODE_DESTINATIONS, true);
    if (st->saved_stop_count > 0) {
      comms_request_refresh_saved_stops();
    }
  } else if (s_mode == MODE_NEARBY_LIST) {
    if (s_nearby_idx > 0) {
      s_nearby_idx--;
      ensure_nearby_visible();
      map_layer_set_highlighted_nearby(s_map_layer, s_nearby_idx);
      layer_mark_dirty(s_nearby_layer);
    } else {
      apply_mode(MODE_LANDING, true);
    }
  } else if (s_mode == MODE_DESTINATIONS) {
    if (s_dest_idx > 0) {
      s_dest_idx--;
      ensure_dest_visible();
      sync_saved_selection_to_map();
      layer_mark_dirty(s_dest_layer);
    }
  } else if (s_mode == MODE_FULL_MAP) {
    map_layer_zoom_in(s_map_layer);
  }
}

static void down_click_handler(ClickRecognizerRef recognizer, void *context) {
  AppState *st = model_get();
  if (s_mode == MODE_LANDING) {
    if (st->nearby_count > 0) {
      s_nearby_idx = 0;
      s_nearby_scroll_y = 0;
      apply_mode(MODE_NEARBY_LIST, true);
    }
  } else if (s_mode == MODE_NEARBY_LIST) {
    if (s_nearby_idx + 1 < (int16_t)st->nearby_count) {
      s_nearby_idx++;
      ensure_nearby_visible();
      map_layer_set_highlighted_nearby(s_map_layer, s_nearby_idx);
      layer_mark_dirty(s_nearby_layer);
    }
  } else if (s_mode == MODE_DESTINATIONS) {
    int16_t max_row = saved_total_rows(st) - 1;
    if (s_dest_idx < max_row) {
      s_dest_idx++;
      ensure_dest_visible();
      sync_saved_selection_to_map();
      layer_mark_dirty(s_dest_layer);
    } else {
      apply_mode(MODE_LANDING, true);
    }
  } else if (s_mode == MODE_FULL_MAP) {
    map_layer_zoom_out(s_map_layer);
  }
}

static void select_click_handler(ClickRecognizerRef recognizer, void *context) {
  AppState *st = model_get();
  if (s_mode == MODE_LANDING) {
    apply_mode(MODE_FULL_MAP, true);
  } else if (s_mode == MODE_NEARBY_LIST) {
    if (s_nearby_idx >= 0 && s_nearby_idx < (int16_t)st->nearby_count) {
      const NearbyItem *it = &st->nearby[s_nearby_idx];
      comms_request_stop_detail(s_nearby_idx, it->stop_name, it->lat_e5, it->lon_e5);
      detail_window_push();
    }
  } else if (s_mode == MODE_DESTINATIONS) {
    int16_t item_idx = -1;
    SavedRowKind kind = saved_classify_row(s_dest_idx, st, &item_idx);
    if (kind == SAVED_ROW_STOP && item_idx >= 0 && item_idx < (int16_t)st->saved_stop_count) {
      const NearbyItem *ss = &st->saved_stops[item_idx];
      comms_request_stop_detail(-1, ss->stop_name, ss->lat_e5, ss->lon_e5);
      detail_window_push();
    } else if (kind == SAVED_ROW_DEST && item_idx >= 0) {
      comms_request_directions(item_idx, 0);
      directions_window_push(item_idx);
    } else {
      comms_request_save_dest(true, st->area_name, "Saved GPS Spot",
                              st->user_lat_e5, st->user_lon_e5);
      s_save_toast = true;
      vibes_short_pulse();
      if (s_toast_timer) app_timer_cancel(s_toast_timer);
      s_toast_timer = app_timer_register(2000, toast_timer_cb, NULL);
      layer_mark_dirty(s_dest_layer);
    }
  } else if (s_mode == MODE_FULL_MAP) {
    MapSelection sel = map_layer_get_selection(s_map_layer);
    if (sel.has_selection && !sel.is_vehicle && sel.index >= 0 &&
        sel.index < (int16_t)st->map_stop_count) {
      const MapStop *ms = &st->map_stops[sel.index];
      int32_t slat = st->stops_origin_lat_e5, slon = st->stops_origin_lon_e5;
      model_meters_to_latlon(ms->dx_m, ms->dy_m, st->stops_origin_lat_e5,
                             st->stops_origin_lon_e5, &slat, &slon);
      comms_request_stop_detail(-1, ms->name, slat, slon);
      detail_window_push();
    } else {
      map_layer_center_on_user(s_map_layer);
      comms_request_map_region(st->user_lat_e5, st->user_lon_e5,
                               map_layer_get_fetch_radius_m(s_map_layer));
    }
  }
}

static void select_long_handler(ClickRecognizerRef recognizer, void *context) {
  vibes_short_pulse();
  comms_request_init_sync();
  if (s_nearby_layer) layer_mark_dirty(s_nearby_layer);
}

static void back_click_handler(ClickRecognizerRef recognizer, void *context) {
  if (s_mode != MODE_LANDING) {
    apply_mode(MODE_LANDING, true);
  } else {
    window_stack_pop(true);
  }
}

static void click_config_provider(void *context) {
  window_single_repeating_click_subscribe(BUTTON_ID_UP, 120, up_click_handler);
  window_single_repeating_click_subscribe(BUTTON_ID_DOWN, 120, down_click_handler);
  window_single_click_subscribe(BUTTON_ID_SELECT, select_click_handler);
  window_long_click_subscribe(BUTTON_ID_SELECT, 650, select_long_handler, NULL);
  window_single_click_subscribe(BUTTON_ID_BACK, back_click_handler);
}

static void tick_handler(struct tm *tick_time, TimeUnits units_changed) {
  if (s_map_layer) layer_mark_dirty(s_map_layer);
}

static void window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  GRect b = layer_get_bounds(root);
  int16_t h_third = b.size.h / 3;
  int16_t h_two_thirds = b.size.h - h_third;

  s_map_layer = map_layer_create(GRect(0, 0, b.size.w, h_third));
  s_nearby_layer = layer_create(GRect(0, h_third, b.size.w, h_two_thirds));
  layer_set_update_proc(s_nearby_layer, draw_nearby_layer);

  s_dest_layer = layer_create(GRect(0, -h_two_thirds, b.size.w, h_two_thirds));
  layer_set_update_proc(s_dest_layer, draw_dest_layer);

  // Layer order: list layers under map layer so full-screen map seamlessly covers
  layer_add_child(root, s_nearby_layer);
  layer_add_child(root, s_dest_layer);
  layer_add_child(root, s_map_layer);

  apply_mode(MODE_LANDING, false);
  tick_timer_service_subscribe(MINUTE_UNIT, tick_handler);
}

static void window_appear(Window *window) {
  s_window_visible = true;
  update_touch_subscription();
  map_layer_set_active(s_map_layer, true);
  if (s_mode == MODE_FULL_MAP && !s_vehicle_timer) {
    s_vehicle_timer = app_timer_register(25000, vehicle_refresh_timer_cb, NULL);
  }
}

static void window_disappear(Window *window) {
  s_window_visible = false;
  update_touch_subscription();
  map_layer_set_active(s_map_layer, false);
  if (s_vehicle_timer) {
    app_timer_cancel(s_vehicle_timer);
    s_vehicle_timer = NULL;
  }
}

static void window_unload(Window *window) {
  s_window_visible = false;
  tick_timer_service_unsubscribe();
  animation_unschedule_all();
#ifdef PBL_TOUCH
  touch_service_unsubscribe();
  window_set_touch_bridge_disabled(window, false);
#endif
  if (s_toast_timer) {
    app_timer_cancel(s_toast_timer);
    s_toast_timer = NULL;
  }
  if (s_vehicle_timer) {
    app_timer_cancel(s_vehicle_timer);
    s_vehicle_timer = NULL;
  }
  if (s_pan_fetch_timer) {
    app_timer_cancel(s_pan_fetch_timer);
    s_pan_fetch_timer = NULL;
  }
  if (s_saved_map_timer) {
    app_timer_cancel(s_saved_map_timer);
    s_saved_map_timer = NULL;
  }
  map_layer_destroy(s_map_layer);
  s_map_layer = NULL;
  layer_destroy(s_nearby_layer);
  s_nearby_layer = NULL;
  layer_destroy(s_dest_layer);
  s_dest_layer = NULL;
}

void main_window_init(void) {
  s_window = window_create();
  window_set_click_config_provider(s_window, click_config_provider);
  window_set_window_handlers(s_window, (WindowHandlers) {
    .load = window_load,
    .appear = window_appear,
    .disappear = window_disappear,
    .unload = window_unload
  });
  window_stack_push(s_window, true);
}

void main_window_deinit(void) {
  if (s_window) {
    window_destroy(s_window);
    s_window = NULL;
  }
}

void main_window_on_data(uint32_t flags) {
  AppState *st = model_get();
  if ((flags & UPDATE_LOCATION) && s_map_layer) {
    bool keep_saved_stop_center =
        (s_mode == MODE_DESTINATIONS &&
         saved_classify_row(s_dest_idx, st, NULL) == SAVED_ROW_STOP);
    if (s_mode == MODE_LANDING || (s_mode == MODE_DESTINATIONS && !keep_saved_stop_center)) {
      map_layer_center_on_user(s_map_layer);
    }
    map_layer_refresh_hud(s_map_layer);
  }
  if ((flags & UPDATE_NEARBY) && s_nearby_layer) {
    if (s_nearby_idx >= (int16_t)st->nearby_count && st->nearby_count > 0) {
      s_nearby_idx = (int16_t)st->nearby_count - 1;
    }
    ensure_nearby_visible();
    layer_mark_dirty(s_nearby_layer);
    if (s_map_layer) {
      map_layer_refresh_hud(s_map_layer);
    }
  }
  if ((flags & (UPDATE_DESTINATIONS | UPDATE_SAVED_STOPS)) && s_dest_layer) {
    int16_t max_row = saved_total_rows(st) - 1;
    if (s_dest_idx > max_row) {
      s_dest_idx = max_row;
    }
    if (s_dest_idx < 0) s_dest_idx = 0;
    ensure_dest_visible();
    if (s_mode == MODE_DESTINATIONS) {
      sync_saved_selection_to_map();
    }
    layer_mark_dirty(s_dest_layer);
  }
  if ((flags & (UPDATE_MAP | UPDATE_STATUS)) && s_map_layer) {
    layer_mark_dirty(s_map_layer);
    if (s_nearby_layer) layer_mark_dirty(s_nearby_layer);
  }
}
