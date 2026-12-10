#include "map_layer.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

// Fixed-point meters-per-pixel * 16
static const uint16_t k_zoom_m_per_px_x16[] = {
  32,   // Z0: 2.0 m/px (Street)
  52,   // Z1: 3.25 m/px (Neighbourhood - default)
  112,  // Z2: 7.0 m/px (District)
  256,  // Z3: 16.0 m/px (City)
  640   // Z4: 40.0 m/px (Metro / Route)
};
static const char *k_zoom_labels[] = {
  "100m", "200m", "500m", "1km", "2km"
};
static const uint16_t k_zoom_bar_meters[] = {
  100, 200, 500, 1000, 2000
};
static const uint16_t k_zoom_fetch_radius_m[] = {
  750, 900, 1400, 2600, 3600
};

#define MAX_ZOOM_EXPLORE 3
#define MAX_ZOOM_ROUTE   4
#define MARQUEE_STEP_MS  140
#define MARQUEE_PAUSE_TICKS 10

typedef struct {
  MapLayerMode mode;
  int32_t center_lat_e5;
  int32_t center_lon_e5;
  bool initialized_center;
  uint8_t zoom_idx;
  int16_t highlighted_nearby_idx;
  int16_t highlighted_dest_idx;
  int16_t highlighted_saved_stop_idx;
  MapSelection selection;

  // Floating city/distance pill & horizontal marquee scroll state
  Layer *badge_text_layer;
  AppTimer *marquee_timer;
  char badge_text[32];
  GColor badge_fill;
  GColor badge_border;
  GColor badge_fg;
  GRect badge_pill_rect;
  int16_t badge_text_w;
  int16_t badge_inner_w;
  int16_t marquee_px;
  int16_t marquee_max_px;
  int8_t marquee_dir;
  uint8_t marquee_pause;
  bool is_active;

  // Optional focused route leg range (0/0 = show full route)
  uint8_t route_focus_start;
  uint8_t route_focus_count;
  char route_focus_label[32];
} MapLayerData;

static MapLayerData *get_data(MapLayer *layer) {
  return (MapLayerData *)layer_get_data(layer);
}

static uint16_t isqrt32(uint32_t n) {
  uint32_t x = n;
  uint32_t y = (x + 1) >> 1;
  while (y < x) {
    x = y;
    y = (x + n / x) >> 1;
  }
  return (uint16_t)x;
}

static void marquee_timer_cb(void *ctx) {
  MapLayer *map_layer = (MapLayer *)ctx;
  MapLayerData *data = get_data(map_layer);
  data->marquee_timer = NULL;

  if (!data->is_active || data->marquee_max_px <= 0) {
    return;
  }

  if (data->marquee_pause > 0) {
    data->marquee_pause--;
  } else {
    data->marquee_px += data->marquee_dir;
    if (data->marquee_px >= data->marquee_max_px) {
      data->marquee_px = data->marquee_max_px;
      data->marquee_dir = -1;
      data->marquee_pause = MARQUEE_PAUSE_TICKS;
    } else if (data->marquee_px <= 0) {
      data->marquee_px = 0;
      data->marquee_dir = 1;
      data->marquee_pause = MARQUEE_PAUSE_TICKS;
    }
    if (data->badge_text_layer) {
      layer_mark_dirty(data->badge_text_layer);
    }
  }

  data->marquee_timer = app_timer_register(MARQUEE_STEP_MS, marquee_timer_cb, map_layer);
}

static void sync_marquee_timer(MapLayer *map_layer) {
  MapLayerData *data = get_data(map_layer);
  if (data->marquee_timer) {
    app_timer_cancel(data->marquee_timer);
    data->marquee_timer = NULL;
  }
  if (data->is_active && data->marquee_max_px > 0) {
    data->marquee_timer = app_timer_register(MARQUEE_STEP_MS, marquee_timer_cb, map_layer);
  }
}

static void update_badge_layout(MapLayer *map_layer) {
  MapLayerData *data = get_data(map_layer);
  AppState *st = model_get();
  GRect bounds = layer_get_bounds(map_layer);
  GFont f14b = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);

  char new_text[32];
  GColor fill = GColorDarkGreen;
  GColor border = GColorBlack;
  GColor fg = GColorWhite;

  if (data->mode == MAP_MODE_TOP_PASSIVE &&
      data->highlighted_nearby_idx >= 0 &&
      data->highlighted_nearby_idx < (int16_t)st->nearby_count) {
    model_format_distance(st->nearby[data->highlighted_nearby_idx].distance_m,
                          new_text, sizeof(new_text));
    fill = GColorBlack;
    border = GColorOrange;
    fg = GColorChromeYellow;
  } else if (data->mode == MAP_MODE_BOTTOM_PASSIVE &&
             data->highlighted_saved_stop_idx >= 0 &&
             data->highlighted_saved_stop_idx < (int16_t)st->saved_stop_count) {
    model_format_distance(st->saved_stops[data->highlighted_saved_stop_idx].distance_m,
                          new_text, sizeof(new_text));
    fill = GColorBlack;
    border = GColorOrange;
    fg = GColorChromeYellow;
  } else if (data->mode == MAP_MODE_FULL_EXPLORE &&
             data->selection.has_selection &&
             !data->selection.is_vehicle &&
             data->selection.index >= 0 &&
             data->selection.index < (int16_t)st->map_stop_count) {
    const MapStop *ms = &st->map_stops[data->selection.index];
    int16_t udx = 0, udy = 0;
    model_latlon_to_meters(st->user_lat_e5, st->user_lon_e5,
                           st->stops_origin_lat_e5, st->stops_origin_lon_e5,
                           &udx, &udy);
    int32_t ddx = (int32_t)ms->dx_m - (int32_t)udx;
    int32_t ddy = (int32_t)ms->dy_m - (int32_t)udy;
    uint16_t dist_m = isqrt32((uint32_t)(ddx * ddx + ddy * ddy));
    model_format_distance(dist_m, new_text, sizeof(new_text));
    fill = GColorBlack;
    border = GColorOrange;
    fg = GColorChromeYellow;
  } else {
    snprintf(new_text, sizeof(new_text), "%s",
             st->area_name[0] ? st->area_name : "Ireland");
  }

  bool text_changed = (strcmp(data->badge_text, new_text) != 0);
  if (text_changed) {
    snprintf(data->badge_text, sizeof(data->badge_text), "%s", new_text);
  }
  data->badge_fill = fill;
  data->badge_border = border;
  data->badge_fg = fg;

  GSize full_sz = graphics_text_layout_get_content_size(
      data->badge_text, f14b, GRect(0, 0, 400, 20),
      GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft);
  int16_t text_w = full_sz.w;
  if (text_w < 12) text_w = 12;

  size_t len = strlen(data->badge_text);
  int16_t max_inner_w = (bounds.size.w >= 180) ? 70 : 58;
  int16_t inner_w = text_w + 2;
  if (len > 10) {
    char cap_buf[11];
    memcpy(cap_buf, data->badge_text, 10);
    cap_buf[10] = '\0';
    GSize cap_sz = graphics_text_layout_get_content_size(
        cap_buf, f14b, GRect(0, 0, 400, 20),
        GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft);
    if (cap_sz.w < inner_w) {
      inner_w = cap_sz.w;
    }
  }
  if (inner_w > max_inner_w) inner_w = max_inner_w;

  int16_t pill_w = inner_w + 8;
  if (pill_w < 42) pill_w = 42;
  if (pill_w > max_inner_w + 8) pill_w = max_inner_w + 8;
  inner_w = pill_w - 8;

  int16_t pill_y = (data->mode == MAP_MODE_BOTTOM_PASSIVE) ? (bounds.size.h - 19) : 3;
  if (pill_y < 3) pill_y = 3;

  data->badge_pill_rect = GRect(bounds.size.w - pill_w - 4, pill_y, pill_w, 16);
  data->badge_text_w = text_w;
  data->badge_inner_w = inner_w;

  if (len > 10 || text_w > inner_w) {
    int16_t max_scroll = (text_w - inner_w) + 2;
    data->marquee_max_px = (max_scroll > 0) ? max_scroll : 0;
  } else {
    data->marquee_max_px = 0;
  }

  if (text_changed || data->marquee_max_px == 0) {
    data->marquee_px = 0;
    data->marquee_dir = 1;
    data->marquee_pause = MARQUEE_PAUSE_TICKS;
  } else if (data->marquee_px > data->marquee_max_px) {
    data->marquee_px = data->marquee_max_px;
  }

  if (data->badge_text_layer) {
    layer_set_frame(data->badge_text_layer,
                    GRect(data->badge_pill_rect.origin.x + 4,
                          data->badge_pill_rect.origin.y,
                          data->badge_inner_w, 16));
    layer_mark_dirty(data->badge_text_layer);
  }
  sync_marquee_timer(map_layer);
}

static void badge_text_update_proc(Layer *layer, GContext *ctx) {
  MapLayerData **data_ptr = (MapLayerData **)layer_get_data(layer);
  MapLayerData *data = data_ptr ? *data_ptr : NULL;
  if (!data || !data->badge_text[0]) return;

  GFont f14b = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
  graphics_context_set_text_color(ctx, data->badge_fg);

  if (data->marquee_max_px > 0) {
    GRect trect = GRect(-data->marquee_px, -2, data->badge_text_w + 10, 18);
    graphics_draw_text(ctx, data->badge_text, f14b, trect,
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
  } else {
    GRect trect = GRect(0, -2, data->badge_inner_w, 18);
    graphics_draw_text(ctx, data->badge_text, f14b, trect,
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
  }
}

static GPoint project_point(int16_t dx_m, int16_t dy_m,
                            int16_t cam_dx_m, int16_t cam_dy_m,
                            uint16_t m_per_px_x16, int16_t half_w, int16_t half_h) {
  int32_t rel_x = (int32_t)dx_m - (int32_t)cam_dx_m;
  int32_t rel_y = (int32_t)dy_m - (int32_t)cam_dy_m;
  int32_t px = (int32_t)half_w + (rel_x * 16) / (int32_t)m_per_px_x16;
  int32_t py = (int32_t)half_h - (rel_y * 16) / (int32_t)m_per_px_x16;
  if (px < -2000) px = -2000;
  if (px > 2000) px = 2000;
  if (py < -2000) py = -2000;
  if (py > 2000) py = 2000;
  return GPoint((int16_t)px, (int16_t)py);
}

static bool point_in_rect(GPoint p, GRect r, int16_t pad) {
  return p.x >= (r.origin.x - pad) && p.x <= (r.origin.x + r.size.w + pad) &&
         p.y >= (r.origin.y - pad) && p.y <= (r.origin.y + r.size.h + pad);
}

static void draw_pill(GContext *ctx, GRect rect, GColor fill, GColor border,
                      const char *text, GColor text_color, GFont font) {
  graphics_context_set_fill_color(ctx, fill);
  graphics_fill_rect(ctx, rect, 3, GCornersAll);
  if (!gcolor_equal(border, fill)) {
    graphics_context_set_stroke_color(ctx, border);
    graphics_context_set_stroke_width(ctx, 1);
    graphics_draw_round_rect(ctx, rect, 3);
  }
  if (text && text[0]) {
    graphics_context_set_text_color(ctx, text_color);
    GRect text_rect = GRect(rect.origin.x + 2, rect.origin.y - 2, rect.size.w - 4, rect.size.h + 2);
    graphics_draw_text(ctx, text, font, text_rect, GTextOverflowModeTrailingEllipsis,
                       GTextAlignmentCenter, NULL);
  }
}

static void draw_roads_and_water(GContext *ctx, const AppState *st, const MapLayerData *data, GRect bounds,
                                 int16_t cam_dx_m, int16_t cam_dy_m, uint16_t scale_x16) {
  int16_t hw = bounds.size.w / 2;
  int16_t hh = bounds.size.h / 2;
  bool full_mode = (data->mode == MAP_MODE_FULL_EXPLORE || data->mode == MAP_MODE_FULL_ROUTE);

  // Pass 0: filled areas (parks first, then rivers/lakes/harbors) via stack GPath
  static const uint8_t area_passes[] = {ROAD_PARK, ROAD_WATER_AREA};
  for (size_t pass = 0; pass < sizeof(area_passes); pass++) {
    uint8_t target_kind = area_passes[pass];
    GColor fill_col = (target_kind == ROAD_PARK) ? GColorMintGreen : GColorPictonBlue;
    graphics_context_set_fill_color(ctx, fill_col);

    for (uint8_t i = 0; i < st->road_poly_count; i++) {
      const RoadPoly *rp = &st->road_polys[i];
      if (rp->kind != target_kind || rp->count < 3 || rp->count > 48) continue;
      if (rp->start_vert + rp->count > st->road_vert_count) continue;

      GPoint pts[48];
      int16_t minx = 32000, maxx = -32000, miny = 32000, maxy = -32000;
      for (uint8_t j = 0; j < rp->count; j++) {
        const RoadVertex *v = &st->road_verts[rp->start_vert + j];
        GPoint pt = project_point(v->dx_m, v->dy_m, cam_dx_m, cam_dy_m, scale_x16, hw, hh);
        pts[j] = pt;
        if (pt.x < minx) minx = pt.x;
        if (pt.x > maxx) maxx = pt.x;
        if (pt.y < miny) miny = pt.y;
        if (pt.y > maxy) maxy = pt.y;
      }
      if (maxx < -10 || minx > bounds.size.w + 10 || maxy < -10 || miny > bounds.size.h + 10) {
        continue;
      }
      GPath path = {
        .num_points = rp->count,
        .points = pts,
        .rotation = 0,
        .offset = GPointZero
      };
      gpath_draw_filled(ctx, &path);
    }
  }

  // Pass 1: stroke geometry ordered bottom to top (waterways, paths, minor/major roads, rail, tram)
  static const uint8_t passes[] = {ROAD_WATER, ROAD_PATH, ROAD_MINOR, ROAD_MAJOR, ROAD_RAIL, ROAD_TRAM};
  for (size_t pass = 0; pass < sizeof(passes); pass++) {
    uint8_t target_kind = passes[pass];
    GColor color = GColorLightGray;
    uint8_t width = 1;
    if (target_kind == ROAD_WATER) {
      color = GColorPictonBlue;
      width = 3;
    } else if (target_kind == ROAD_PATH) {
      color = GColorLightGray;
      width = 1;
    } else if (target_kind == ROAD_MINOR) {
      color = GColorDarkGray;
      width = 1;
    } else if (target_kind == ROAD_MAJOR) {
      color = GColorDarkGray;
      width = (data->zoom_idx == 0 && full_mode) ? 3 : 2;
    } else if (target_kind == ROAD_RAIL) {
      color = GColorCobaltBlue;
      width = 2;
    } else if (target_kind == ROAD_TRAM) {
      color = GColorPurple;
      width = 2;
    }

    graphics_context_set_stroke_color(ctx, color);
    graphics_context_set_stroke_width(ctx, width);

    for (uint8_t i = 0; i < st->road_poly_count; i++) {
      const RoadPoly *rp = &st->road_polys[i];
      if (rp->kind != target_kind || rp->count < 2) continue;
      if (rp->start_vert + rp->count > st->road_vert_count) continue;

      GPoint prev = project_point(st->road_verts[rp->start_vert].dx_m,
                                  st->road_verts[rp->start_vert].dy_m,
                                  cam_dx_m, cam_dy_m, scale_x16, hw, hh);
      for (uint8_t j = 1; j < rp->count; j++) {
        const RoadVertex *v = &st->road_verts[rp->start_vert + j];
        GPoint cur = project_point(v->dx_m, v->dy_m, cam_dx_m, cam_dy_m, scale_x16, hw, hh);
        int16_t sx0 = (prev.x < cur.x) ? prev.x : cur.x;
        int16_t sx1 = (prev.x > cur.x) ? prev.x : cur.x;
        int16_t sy0 = (prev.y < cur.y) ? prev.y : cur.y;
        int16_t sy1 = (prev.y > cur.y) ? prev.y : cur.y;
        if (sx1 >= -8 && sx0 <= bounds.size.w + 8 && sy1 >= -8 && sy0 <= bounds.size.h + 8) {
          graphics_draw_line(ctx, prev, cur);
        }
        prev = cur;
      }
    }
  }
}

static void draw_route_overlay(GContext *ctx, const AppState *st, const MapLayerData *data, GRect bounds,
                               uint16_t scale_x16) {
  if (st->directions.poly_count < 2) return;
  int16_t hw = bounds.size.w / 2;
  int16_t hh = bounds.size.h / 2;

  int16_t cam_dx_m = 0, cam_dy_m = 0;
  model_latlon_to_meters(data->center_lat_e5, data->center_lon_e5,
                         st->directions.poly_origin_lat_e5, st->directions.poly_origin_lon_e5,
                         &cam_dx_m, &cam_dy_m);

  bool has_focus = (data->route_focus_count >= 2 &&
                    (uint16_t)data->route_focus_start + data->route_focus_count <= st->directions.poly_count);

  if (!has_focus) {
    graphics_context_set_stroke_color(ctx, GColorBlack);
    graphics_context_set_stroke_width(ctx, 5);
    GPoint prev = project_point(st->directions.poly_pts[0].dx_m,
                                st->directions.poly_pts[0].dy_m,
                                cam_dx_m, cam_dy_m, scale_x16, hw, hh);
    for (uint8_t i = 1; i < st->directions.poly_count; i++) {
      GPoint cur = project_point(st->directions.poly_pts[i].dx_m,
                                 st->directions.poly_pts[i].dy_m,
                                 cam_dx_m, cam_dy_m, scale_x16, hw, hh);
      graphics_draw_line(ctx, prev, cur);
      prev = cur;
    }

    graphics_context_set_stroke_color(ctx, GColorOrange);
    graphics_context_set_stroke_width(ctx, 3);
    prev = project_point(st->directions.poly_pts[0].dx_m,
                         st->directions.poly_pts[0].dy_m,
                         cam_dx_m, cam_dy_m, scale_x16, hw, hh);
    for (uint8_t i = 1; i < st->directions.poly_count; i++) {
      GPoint cur = project_point(st->directions.poly_pts[i].dx_m,
                                 st->directions.poly_pts[i].dy_m,
                                 cam_dx_m, cam_dy_m, scale_x16, hw, hh);
      graphics_draw_line(ctx, prev, cur);
      prev = cur;
    }

    GPoint end_pt = prev;
    graphics_context_set_fill_color(ctx, GColorRed);
    graphics_fill_circle(ctx, end_pt, 6);
    graphics_context_set_stroke_color(ctx, GColorBlack);
    graphics_context_set_stroke_width(ctx, 1);
    graphics_draw_circle(ctx, end_pt, 6);
    graphics_context_set_fill_color(ctx, GColorWhite);
    graphics_fill_circle(ctx, end_pt, 2);
    return;
  }

  // Subtle context pass for full route when focused on a walking leg
  graphics_context_set_stroke_color(ctx, GColorDarkGray);
  graphics_context_set_stroke_width(ctx, 3);
  GPoint prev = project_point(st->directions.poly_pts[0].dx_m,
                              st->directions.poly_pts[0].dy_m,
                              cam_dx_m, cam_dy_m, scale_x16, hw, hh);
  for (uint8_t i = 1; i < st->directions.poly_count; i++) {
    GPoint cur = project_point(st->directions.poly_pts[i].dx_m,
                               st->directions.poly_pts[i].dy_m,
                               cam_dx_m, cam_dy_m, scale_x16, hw, hh);
    graphics_draw_line(ctx, prev, cur);
    prev = cur;
  }

  graphics_context_set_stroke_color(ctx, GColorOrange);
  graphics_context_set_stroke_width(ctx, 1);
  prev = project_point(st->directions.poly_pts[0].dx_m,
                       st->directions.poly_pts[0].dy_m,
                       cam_dx_m, cam_dy_m, scale_x16, hw, hh);
  for (uint8_t i = 1; i < st->directions.poly_count; i++) {
    GPoint cur = project_point(st->directions.poly_pts[i].dx_m,
                               st->directions.poly_pts[i].dy_m,
                               cam_dx_m, cam_dy_m, scale_x16, hw, hh);
    graphics_draw_line(ctx, prev, cur);
    prev = cur;
  }

  // Bold highlighted pass for focused leg
  uint8_t s0 = data->route_focus_start;
  uint8_t s_end = (uint8_t)(s0 + data->route_focus_count);
  GPoint focus_start_pt = project_point(st->directions.poly_pts[s0].dx_m,
                                        st->directions.poly_pts[s0].dy_m,
                                        cam_dx_m, cam_dy_m, scale_x16, hw, hh);

  graphics_context_set_stroke_color(ctx, GColorBlack);
  graphics_context_set_stroke_width(ctx, 5);
  prev = focus_start_pt;
  for (uint8_t i = s0 + 1; i < s_end; i++) {
    GPoint cur = project_point(st->directions.poly_pts[i].dx_m,
                               st->directions.poly_pts[i].dy_m,
                               cam_dx_m, cam_dy_m, scale_x16, hw, hh);
    graphics_draw_line(ctx, prev, cur);
    prev = cur;
  }

  graphics_context_set_stroke_color(ctx, GColorOrange);
  graphics_context_set_stroke_width(ctx, 3);
  prev = focus_start_pt;
  for (uint8_t i = s0 + 1; i < s_end; i++) {
    GPoint cur = project_point(st->directions.poly_pts[i].dx_m,
                               st->directions.poly_pts[i].dy_m,
                               cam_dx_m, cam_dy_m, scale_x16, hw, hh);
    graphics_draw_line(ctx, prev, cur);
    prev = cur;
  }
  GPoint focus_end_pt = prev;

  // Start marker (green circle) and end marker (red circle)
  graphics_context_set_fill_color(ctx, GColorDarkGreen);
  graphics_fill_circle(ctx, focus_start_pt, 5);
  graphics_context_set_stroke_color(ctx, GColorBlack);
  graphics_context_set_stroke_width(ctx, 1);
  graphics_draw_circle(ctx, focus_start_pt, 5);
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_circle(ctx, focus_start_pt, 2);

  graphics_context_set_fill_color(ctx, GColorRed);
  graphics_fill_circle(ctx, focus_end_pt, 6);
  graphics_context_set_stroke_color(ctx, GColorBlack);
  graphics_context_set_stroke_width(ctx, 1);
  graphics_draw_circle(ctx, focus_end_pt, 6);
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_circle(ctx, focus_end_pt, 2);
}

static void draw_stop_marker(GContext *ctx, GPoint pt, uint8_t mode, bool compact, bool is_highlighted) {
  int16_t r_bus = compact ? 3 : 5;
  if (is_highlighted) {
    graphics_context_set_fill_color(ctx, GColorChromeYellow);
    graphics_fill_circle(ctx, pt, r_bus + 5);
    graphics_context_set_stroke_color(ctx, GColorOrange);
    graphics_context_set_stroke_width(ctx, 2);
    graphics_draw_circle(ctx, pt, r_bus + 5);
  }

  GColor fill = model_mode_color(mode);
  if (mode == MODE_RAIL) {
    int16_t sz = compact ? 6 : 8;
    GRect sq = GRect(pt.x - sz / 2, pt.y - sz / 2, sz, sz);
    graphics_context_set_fill_color(ctx, fill);
    graphics_fill_rect(ctx, sq, 1, GCornersAll);
    graphics_context_set_stroke_color(ctx, GColorBlack);
    graphics_context_set_stroke_width(ctx, 1);
    graphics_draw_rect(ctx, sq);
    graphics_context_set_fill_color(ctx, GColorWhite);
    graphics_fill_circle(ctx, pt, 1);
  } else {
    graphics_context_set_fill_color(ctx, fill);
    graphics_fill_circle(ctx, pt, r_bus);
    graphics_context_set_stroke_color(ctx, GColorBlack);
    graphics_context_set_stroke_width(ctx, 1);
    graphics_draw_circle(ctx, pt, r_bus);
    graphics_context_set_fill_color(ctx, GColorWhite);
    graphics_fill_circle(ctx, pt, 1);
  }
}

static void draw_stops(GContext *ctx, const AppState *st, const MapLayerData *data, GRect bounds,
                       int16_t cam_dx_m, int16_t cam_dy_m, uint16_t scale_x16) {
  int16_t hw = bounds.size.w / 2;
  int16_t hh = bounds.size.h / 2;
  bool compact = (data->mode != MAP_MODE_FULL_EXPLORE && data->mode != MAP_MODE_FULL_ROUTE);

  for (uint8_t i = 0; i < st->map_stop_count; i++) {
    const MapStop *ms = &st->map_stops[i];
    GPoint pt = project_point(ms->dx_m, ms->dy_m, cam_dx_m, cam_dy_m, scale_x16, hw, hh);
    if (!point_in_rect(pt, bounds, 12)) continue;

    bool is_highlighted = (data->selection.has_selection && !data->selection.is_vehicle &&
                           data->selection.index == (int16_t)i);
    draw_stop_marker(ctx, pt, ms->mode, compact, is_highlighted);
  }

  // Draw highlighted nearby or saved stop on top directly from coordinates
  if (data->mode == MAP_MODE_TOP_PASSIVE &&
      data->highlighted_nearby_idx >= 0 &&
      data->highlighted_nearby_idx < (int16_t)st->nearby_count) {
    const NearbyItem *it = &st->nearby[data->highlighted_nearby_idx];
    int16_t dx_m = 0, dy_m = 0;
    model_latlon_to_meters(it->lat_e5, it->lon_e5,
                           data->center_lat_e5, data->center_lon_e5, &dx_m, &dy_m);
    GPoint pt = project_point(dx_m, dy_m, 0, 0, scale_x16, hw, hh);
    if (point_in_rect(pt, bounds, 12)) {
      draw_stop_marker(ctx, pt, it->mode, compact, true);
    }
  } else if (data->mode == MAP_MODE_BOTTOM_PASSIVE &&
             data->highlighted_saved_stop_idx >= 0 &&
             data->highlighted_saved_stop_idx < (int16_t)st->saved_stop_count) {
    const NearbyItem *ss = &st->saved_stops[data->highlighted_saved_stop_idx];
    int16_t dx_m = 0, dy_m = 0;
    model_latlon_to_meters(ss->lat_e5, ss->lon_e5,
                           data->center_lat_e5, data->center_lon_e5, &dx_m, &dy_m);
    GPoint pt = project_point(dx_m, dy_m, 0, 0, scale_x16, hw, hh);
    if (point_in_rect(pt, bounds, 12)) {
      draw_stop_marker(ctx, pt, ss->mode, compact, true);
    }
  }
}

static void draw_vehicles(GContext *ctx, const AppState *st, const MapLayerData *data, GRect bounds,
                          int16_t cam_dx_m, int16_t cam_dy_m, uint16_t scale_x16) {
  int16_t hw = bounds.size.w / 2;
  int16_t hh = bounds.size.h / 2;
  bool full_mode = (data->mode == MAP_MODE_FULL_EXPLORE || data->mode == MAP_MODE_FULL_ROUTE);
  GFont label_font = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);

  GRect placed_labels[10];
  uint8_t placed_count = 0;

  for (uint8_t i = 0; i < st->map_vehicle_count; i++) {
    const MapVehicle *mv = &st->map_vehicles[i];
    GPoint pt = project_point(mv->dx_m, mv->dy_m, cam_dx_m, cam_dy_m, scale_x16, hw, hh);
    if (!point_in_rect(pt, bounds, 12)) continue;

    bool selected = (data->selection.has_selection && data->selection.is_vehicle &&
                     data->selection.index == (int16_t)i);

    GColor fill = (mv->mode == MODE_RAIL) ? GColorVividCerulean : GColorChromeYellow;
    if (selected) {
      graphics_context_set_fill_color(ctx, GColorOrange);
      graphics_fill_circle(ctx, pt, 8);
    }

    int32_t angle = ((int32_t)mv->heading_deg2 * 2 * TRIG_MAX_ANGLE) / 360;
    int16_t hx = (int16_t)((sin_lookup(angle) * 8) / TRIG_MAX_RATIO);
    int16_t hy = (int16_t)(-(cos_lookup(angle) * 8) / TRIG_MAX_RATIO);
    graphics_context_set_stroke_color(ctx, GColorBlack);
    graphics_context_set_stroke_width(ctx, 2);
    graphics_draw_line(ctx, pt, GPoint(pt.x + hx, pt.y + hy));

    int16_t vr = full_mode ? 5 : 4;
    graphics_context_set_fill_color(ctx, fill);
    graphics_fill_circle(ctx, pt, vr);
    graphics_context_set_stroke_color(ctx, GColorBlack);
    graphics_context_set_stroke_width(ctx, 1);
    graphics_draw_circle(ctx, pt, vr);

    if (full_mode && data->zoom_idx <= 2 && mv->route[0] != '\0' &&
        pt.y > 24 && pt.y < (bounds.size.h - 44) && placed_count < 10) {
      int16_t rw = (int16_t)(strlen(mv->route) * 7 + 6);
      if (rw < 18) rw = 18;
      if (rw > 40) rw = 40;
      GRect lrect = GRect(pt.x + 6, pt.y - 8, rw, 14);
      if (lrect.origin.x + lrect.size.w > bounds.size.w - 22) {
        lrect.origin.x = pt.x - rw - 6;
      }
      if (lrect.origin.x < 2) {
        lrect.origin.x = 2;
      }
      if (lrect.origin.x + lrect.size.w > bounds.size.w - 20) {
        lrect.origin.x = bounds.size.w - 20 - lrect.size.w;
      }
      bool collides = false;
      for (uint8_t p = 0; p < placed_count; p++) {
        GRect a = lrect;
        GRect b = placed_labels[p];
        if (a.origin.x < b.origin.x + b.size.w + 2 &&
            a.origin.x + a.size.w + 2 > b.origin.x &&
            a.origin.y < b.origin.y + b.size.h + 2 &&
            a.origin.y + a.size.h + 2 > b.origin.y) {
          collides = true;
          break;
        }
      }
      if (!collides || selected) {
        placed_labels[placed_count++] = lrect;
        draw_pill(ctx, lrect, selected ? GColorOrange : fill, GColorBlack,
                  mv->route, GColorBlack, label_font);
      }
    }
  }
}

static void draw_user_beacon(GContext *ctx, const AppState *st, const MapLayerData *data, GRect bounds,
                             uint16_t scale_x16) {
  int16_t udx = 0, udy = 0;
  model_latlon_to_meters(st->user_lat_e5, st->user_lon_e5,
                         data->center_lat_e5, data->center_lon_e5, &udx, &udy);
  GPoint upt = project_point(udx, udy, 0, 0, scale_x16,
                             bounds.size.w / 2, bounds.size.h / 2);
  if (!point_in_rect(upt, bounds, 12)) return;

  graphics_context_set_fill_color(ctx, GColorCeleste);
  graphics_fill_circle(ctx, upt, 8);
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_circle(ctx, upt, 5);
  graphics_context_set_fill_color(ctx, GColorCobaltBlue);
  graphics_fill_circle(ctx, upt, 3);
}

static void draw_hud(GContext *ctx, const AppState *st, const MapLayerData *data, GRect bounds) {
  GFont f14b = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
  GFont f14 = fonts_get_system_font(FONT_KEY_GOTHIC_14);

  time_t now = time(NULL);
  struct tm *lt = localtime(&now);
  char clock_buf[8];
  if (lt) {
    strftime(clock_buf, sizeof(clock_buf), clock_is_24h_style() ? "%H:%M" : "%I:%M", lt);
  } else {
    snprintf(clock_buf, sizeof(clock_buf), "--:--");
  }

  // Unified floating Clock pill (top-left, or bottom-left when map sits at bottom 1/3)
  int16_t hud_y = (data->mode == MAP_MODE_BOTTOM_PASSIVE) ? (bounds.size.h - 19) : 3;
  if (hud_y < 3) hud_y = 3;
  draw_pill(ctx, GRect(4, hud_y, 40, 16), GColorBlack, GColorBlack,
            clock_buf, GColorWhite, f14b);

  // Unified right-hand floating pill background (text rendered by clipped child badge_text_layer)
  draw_pill(ctx, data->badge_pill_rect, data->badge_fill, data->badge_border,
            NULL, data->badge_fg, f14b);

  if (data->mode == MAP_MODE_TOP_FOCUSED) {
    static const int16_t cut[5] = {5, 2, 1, 1, 1};
    graphics_context_set_fill_color(ctx, GColorWhite);
    for (int16_t k = 0; k < 5; k++) {
      int16_t yy = bounds.size.h - 1 - k;
      graphics_fill_rect(ctx, GRect(0, yy, cut[k], 1), 0, GCornerNone);
      graphics_fill_rect(ctx, GRect(bounds.size.w - cut[k], yy, cut[k], 1), 0, GCornerNone);
    }
    graphics_context_set_stroke_color(ctx, GColorDarkGreen);
    graphics_context_set_stroke_width(ctx, 1);
    graphics_draw_round_rect(ctx, GRect(0, -6, bounds.size.w, bounds.size.h + 6), 5);
    graphics_draw_round_rect(ctx, GRect(1, -6, bounds.size.w - 2, bounds.size.h + 5), 5);
    graphics_draw_round_rect(ctx, GRect(1, -6, bounds.size.w - 2, bounds.size.h + 5), 4);
    graphics_draw_round_rect(ctx, GRect(2, -6, bounds.size.w - 4, bounds.size.h + 4), 4);
    graphics_draw_round_rect(ctx, GRect(2, -6, bounds.size.w - 4, bounds.size.h + 4), 3);
  } else if (data->mode == MAP_MODE_TOP_PASSIVE) {
    graphics_context_set_fill_color(ctx, GColorDarkGray);
    graphics_fill_rect(ctx, GRect(0, bounds.size.h - 2, bounds.size.w, 2), 0, GCornerNone);
  } else if (data->mode == MAP_MODE_BOTTOM_PASSIVE) {
    graphics_context_set_fill_color(ctx, GColorCobaltBlue);
    graphics_fill_rect(ctx, GRect(0, 0, bounds.size.w, 3), 0, GCornerNone);
  } else {
    // MAP_MODE_FULL_EXPLORE or MAP_MODE_FULL_ROUTE
    // Right-edge button affordance micro-pills (UP=+, SEL=center/info, DOWN=-)
    int16_t rx = bounds.size.w - 17;
    draw_pill(ctx, GRect(rx, 26, 15, 16), GColorBlack, GColorDarkGray, "+", GColorWhite, f14b);
    const char *sel_sym = (data->selection.has_selection && !data->selection.is_vehicle) ? "i" : "o";
    GColor sel_col = (data->selection.has_selection && !data->selection.is_vehicle)
                         ? GColorDarkGreen
                         : GColorCobaltBlue;
    draw_pill(ctx, GRect(rx, bounds.size.h / 2 - 8, 15, 16),
              sel_col, GColorBlack, sel_sym, GColorWhite, f14b);
    draw_pill(ctx, GRect(rx, bounds.size.h - 62, 15, 16),
              GColorBlack, GColorDarkGray, "-", GColorWhite, f14b);

    // Scale bar bottom-left (above callout area) with scale text right above it
    int16_t bar_y = data->selection.has_selection ? (bounds.size.h - 46) : (bounds.size.h - 26);
    int16_t bar_px = (int16_t)((k_zoom_bar_meters[data->zoom_idx] * 16) /
                               k_zoom_m_per_px_x16[data->zoom_idx]);
    if (bar_px > 60) bar_px = 60;
    if (bar_px < 16) bar_px = 16;
    const char *zlabel = k_zoom_labels[data->zoom_idx];
    graphics_context_set_text_color(ctx, GColorBlack);
    graphics_draw_text(ctx, zlabel, f14b, GRect(6, bar_y - 16, 44, 14),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
    graphics_context_set_stroke_color(ctx, GColorBlack);
    graphics_context_set_stroke_width(ctx, 2);
    graphics_draw_line(ctx, GPoint(6, bar_y), GPoint(6 + bar_px, bar_y));
    graphics_draw_line(ctx, GPoint(6, bar_y - 3), GPoint(6, bar_y + 1));
    graphics_draw_line(ctx, GPoint(6 + bar_px, bar_y - 3), GPoint(6 + bar_px, bar_y + 1));

    // Bottom callout or pan hint
    if (data->selection.has_selection) {
      GRect card = GRect(4, bounds.size.h - 40, bounds.size.w - 8, 36);
      graphics_context_set_fill_color(ctx, GColorBlack);
      graphics_fill_rect(ctx, card, 4, GCornersAll);

      char line1[32] = "";
      char line2[32] = "";
      GColor accent = GColorDarkGreen;

      if (data->selection.is_vehicle && data->selection.index < st->map_vehicle_count) {
        const MapVehicle *mv = &st->map_vehicles[data->selection.index];
        accent = (mv->mode == MODE_RAIL) ? GColorVividCerulean : GColorChromeYellow;
        snprintf(line1, sizeof(line1), "%s -> %s",
                 mv->route[0] ? mv->route : model_mode_short(mv->mode),
                 mv->dest[0] ? mv->dest : "In service");
        if (mv->delay_min > 0) {
          snprintf(line2, sizeof(line2), "LIVE · +%d min delay", (int)mv->delay_min);
        } else if (mv->delay_min < 0) {
          snprintf(line2, sizeof(line2), "LIVE · %d min early", (int)(-mv->delay_min));
        } else {
          snprintf(line2, sizeof(line2), "LIVE · On schedule");
        }
      } else if (!data->selection.is_vehicle && data->selection.index < st->map_stop_count) {
        const MapStop *ms = &st->map_stops[data->selection.index];
        accent = model_mode_color(ms->mode);
        snprintf(line1, sizeof(line1), "%s", ms->name);
        if (ms->eta_min == 0) {
          snprintf(line2, sizeof(line2), "Next DUE · Press SEL for ETAs");
        } else if (ms->eta_min < 255) {
          snprintf(line2, sizeof(line2), "Next %um · Press SEL for ETAs", (unsigned)ms->eta_min);
        } else {
          snprintf(line2, sizeof(line2), "Press SEL for full timetable");
        }
      }

      graphics_context_set_fill_color(ctx, accent);
      graphics_fill_rect(ctx, GRect(card.origin.x, card.origin.y, 4, card.size.h), 0, GCornerNone);
      graphics_context_set_text_color(ctx, GColorWhite);
      graphics_draw_text(ctx, line1, f14b, GRect(card.origin.x + 8, card.origin.y + 1, card.size.w - 12, 16),
                         GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
      graphics_context_set_text_color(ctx, GColorMintGreen);
      graphics_draw_text(ctx, line2, f14, GRect(card.origin.x + 8, card.origin.y + 17, card.size.w - 12, 16),
                         GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
    } else {
      char hint[38];
      if (data->mode == MAP_MODE_FULL_ROUTE) {
        if (data->route_focus_label[0]) {
          snprintf(hint, sizeof(hint), "%s", data->route_focus_label);
        } else {
          snprintf(hint, sizeof(hint), "%s · %um",
                   st->directions.dest_name[0] ? st->directions.dest_name : "Route",
                   (unsigned)st->directions.total_min);
        }
      } else {
        snprintf(hint, sizeof(hint), "Drag to pan · Tap pin");
#ifdef PBL_TOUCH
        if (!touch_service_is_enabled()) {
          snprintf(hint, sizeof(hint), "Touch off · SEL center");
        }
#endif
      }
      draw_pill(ctx, GRect(4, bounds.size.h - 20, bounds.size.w - 26, 16),
                GColorBlack, GColorDarkGray, hint, GColorWhite, f14);
    }
  }
}

static void map_layer_update_proc(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);
  if (bounds.size.w <= 0 || bounds.size.h <= 0) return;

  MapLayerData *data = get_data(layer);
  AppState *st = model_get();
  if (!data->initialized_center) {
    data->center_lat_e5 = st->user_lat_e5;
    data->center_lon_e5 = st->user_lon_e5;
    data->initialized_center = true;
  }

  int16_t roads_cam_dx = 0, roads_cam_dy = 0;
  int16_t stops_cam_dx = 0, stops_cam_dy = 0;
  int16_t veh_cam_dx = 0, veh_cam_dy = 0;
  model_latlon_to_meters(data->center_lat_e5, data->center_lon_e5,
                         st->roads_origin_lat_e5, st->roads_origin_lon_e5,
                         &roads_cam_dx, &roads_cam_dy);
  model_latlon_to_meters(data->center_lat_e5, data->center_lon_e5,
                         st->stops_origin_lat_e5, st->stops_origin_lon_e5,
                         &stops_cam_dx, &stops_cam_dy);
  model_latlon_to_meters(data->center_lat_e5, data->center_lon_e5,
                         st->veh_origin_lat_e5, st->veh_origin_lon_e5,
                         &veh_cam_dx, &veh_cam_dy);
  uint16_t scale_x16 = k_zoom_m_per_px_x16[data->zoom_idx];

  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  graphics_context_set_fill_color(ctx, GColorLightGray);
  for (int16_t gx = 20; gx < bounds.size.w; gx += 40) {
    for (int16_t gy = 20; gy < bounds.size.h; gy += 40) {
      graphics_fill_rect(ctx, GRect(gx, gy, 1, 1), 0, GCornerNone);
    }
  }

  draw_roads_and_water(ctx, st, data, bounds, roads_cam_dx, roads_cam_dy, scale_x16);

  if (data->mode == MAP_MODE_FULL_ROUTE) {
    draw_route_overlay(ctx, st, data, bounds, scale_x16);
  }

  draw_stops(ctx, st, data, bounds, stops_cam_dx, stops_cam_dy, scale_x16);
  draw_vehicles(ctx, st, data, bounds, veh_cam_dx, veh_cam_dy, scale_x16);
  draw_user_beacon(ctx, st, data, bounds, scale_x16);
  draw_hud(ctx, st, data, bounds);
}

MapLayer *map_layer_create(GRect frame) {
  Layer *layer = layer_create_with_data(frame, sizeof(MapLayerData));
  MapLayerData *data = (MapLayerData *)layer_get_data(layer);
  memset(data, 0, sizeof(MapLayerData));
  data->mode = MAP_MODE_TOP_FOCUSED;
  data->zoom_idx = 1;
  data->highlighted_nearby_idx = -1;
  data->highlighted_dest_idx = -1;
  data->highlighted_saved_stop_idx = -1;
  data->is_active = true;
  data->marquee_dir = 1;
  layer_set_update_proc(layer, map_layer_update_proc);

  data->badge_text_layer = layer_create_with_data(GRect(0, 3, 40, 16), sizeof(MapLayerData *));
  MapLayerData **ptr = (MapLayerData **)layer_get_data(data->badge_text_layer);
  *ptr = data;
  layer_set_clips(data->badge_text_layer, true);
  layer_set_update_proc(data->badge_text_layer, badge_text_update_proc);
  layer_add_child(layer, data->badge_text_layer);

  update_badge_layout(layer);
  return layer;
}

void map_layer_destroy(MapLayer *map_layer) {
  if (!map_layer) return;
  MapLayerData *data = get_data(map_layer);
  if (data->marquee_timer) {
    app_timer_cancel(data->marquee_timer);
    data->marquee_timer = NULL;
  }
  if (data->badge_text_layer) {
    layer_destroy(data->badge_text_layer);
    data->badge_text_layer = NULL;
  }
  layer_destroy(map_layer);
}

void map_layer_set_mode(MapLayer *map_layer, MapLayerMode mode) {
  MapLayerData *data = get_data(map_layer);
  data->mode = mode;
  if (mode != MAP_MODE_FULL_EXPLORE && mode != MAP_MODE_FULL_ROUTE) {
    data->selection.has_selection = false;
    data->zoom_idx = 1;
  }
  update_badge_layout(map_layer);
  layer_mark_dirty(map_layer);
}

MapLayerMode map_layer_get_mode(MapLayer *map_layer) {
  return get_data(map_layer)->mode;
}

void map_layer_set_highlighted_nearby(MapLayer *map_layer, int16_t nearby_idx) {
  MapLayerData *data = get_data(map_layer);
  data->highlighted_nearby_idx = nearby_idx;
  AppState *st = model_get();
  if (nearby_idx >= 0 && nearby_idx < st->nearby_count) {
    data->center_lat_e5 = st->nearby[nearby_idx].lat_e5;
    data->center_lon_e5 = st->nearby[nearby_idx].lon_e5;
    data->initialized_center = true;
  }
  update_badge_layout(map_layer);
  layer_mark_dirty(map_layer);
}

void map_layer_set_highlighted_dest(MapLayer *map_layer, int16_t dest_idx) {
  get_data(map_layer)->highlighted_dest_idx = dest_idx;
  update_badge_layout(map_layer);
  layer_mark_dirty(map_layer);
}

void map_layer_set_highlighted_saved_stop(MapLayer *map_layer, int16_t saved_stop_idx) {
  MapLayerData *data = get_data(map_layer);
  data->highlighted_saved_stop_idx = saved_stop_idx;
  AppState *st = model_get();
  if (saved_stop_idx >= 0 && saved_stop_idx < (int16_t)st->saved_stop_count) {
    data->center_lat_e5 = st->saved_stops[saved_stop_idx].lat_e5;
    data->center_lon_e5 = st->saved_stops[saved_stop_idx].lon_e5;
    data->initialized_center = true;
  }
  update_badge_layout(map_layer);
  layer_mark_dirty(map_layer);
}

void map_layer_center_on_user(MapLayer *map_layer) {
  MapLayerData *data = get_data(map_layer);
  AppState *st = model_get();
  data->center_lat_e5 = st->user_lat_e5;
  data->center_lon_e5 = st->user_lon_e5;
  data->initialized_center = true;
  data->selection.has_selection = false;
  if (data->zoom_idx > MAX_ZOOM_EXPLORE) {
    data->zoom_idx = 1;
  }
  update_badge_layout(map_layer);
  layer_mark_dirty(map_layer);
}

static void frame_poly_bbox(MapLayer *map_layer, uint8_t start_idx, uint8_t count) {
  MapLayerData *data = get_data(map_layer);
  AppState *st = model_get();
  int16_t min_x = 32000, max_x = -32000, min_y = 32000, max_y = -32000;
  uint16_t end_idx = (uint16_t)start_idx + (uint16_t)count;
  if (end_idx > st->directions.poly_count) end_idx = st->directions.poly_count;

  for (uint16_t i = start_idx; i < end_idx; i++) {
    int16_t x = st->directions.poly_pts[i].dx_m;
    int16_t y = st->directions.poly_pts[i].dy_m;
    if (x < min_x) min_x = x;
    if (x > max_x) max_x = x;
    if (y < min_y) min_y = y;
    if (y > max_y) max_y = y;
  }
  int16_t mid_x = (int16_t)(((int32_t)min_x + (int32_t)max_x) / 2);
  int16_t mid_y = (int16_t)(((int32_t)min_y + (int32_t)max_y) / 2);
  model_meters_to_latlon(mid_x, mid_y,
                         st->directions.poly_origin_lat_e5, st->directions.poly_origin_lon_e5,
                         &data->center_lat_e5, &data->center_lon_e5);
  data->initialized_center = true;

  int32_t span_x = (int32_t)max_x - (int32_t)min_x;
  int32_t span_y = (int32_t)max_y - (int32_t)min_y;
  GRect b = layer_get_bounds(map_layer);
  int32_t target_w = (b.size.w > 44) ? (b.size.w - 44) : 110;
  int32_t target_h = (b.size.h > 72) ? (b.size.h - 72) : 100;
  data->zoom_idx = MAX_ZOOM_ROUTE;
  for (uint8_t z = 0; z <= MAX_ZOOM_ROUTE; z++) {
    int32_t cap_w = (target_w * (int32_t)k_zoom_m_per_px_x16[z]) / 16;
    int32_t cap_h = (target_h * (int32_t)k_zoom_m_per_px_x16[z]) / 16;
    if (cap_w >= span_x && cap_h >= span_y) {
      data->zoom_idx = z;
      break;
    }
  }
}

void map_layer_center_on_route(MapLayer *map_layer) {
  MapLayerData *data = get_data(map_layer);
  AppState *st = model_get();
  data->route_focus_start = 0;
  data->route_focus_count = 0;
  data->route_focus_label[0] = '\0';
  if (st->directions.poly_count == 0) {
    map_layer_center_on_user(map_layer);
    return;
  }
  frame_poly_bbox(map_layer, 0, st->directions.poly_count);
  update_badge_layout(map_layer);
  layer_mark_dirty(map_layer);
}

void map_layer_center_on_route_range(MapLayer *map_layer, uint8_t start_idx, uint8_t count,
                                     int32_t fallback_lat_e5, int32_t fallback_lon_e5,
                                     const char *focus_label) {
  MapLayerData *data = get_data(map_layer);
  AppState *st = model_get();
  data->route_focus_start = start_idx;
  data->route_focus_count = count;
  if (focus_label && focus_label[0]) {
    strncpy(data->route_focus_label, focus_label, sizeof(data->route_focus_label) - 1);
    data->route_focus_label[sizeof(data->route_focus_label) - 1] = '\0';
  } else {
    data->route_focus_label[0] = '\0';
  }

  if (st->directions.poly_count >= 2 && count >= 2 &&
      (uint16_t)start_idx + (uint16_t)count <= st->directions.poly_count) {
    frame_poly_bbox(map_layer, start_idx, count);
  } else if (fallback_lat_e5 != 0 || fallback_lon_e5 != 0) {
    data->center_lat_e5 = fallback_lat_e5;
    data->center_lon_e5 = fallback_lon_e5;
    data->initialized_center = true;
    data->zoom_idx = 0;
  } else {
    map_layer_center_on_route(map_layer);
    return;
  }
  update_badge_layout(map_layer);
  layer_mark_dirty(map_layer);
}

void map_layer_get_center(MapLayer *map_layer, int32_t *out_lat_e5, int32_t *out_lon_e5) {
  MapLayerData *data = get_data(map_layer);
  if (!data->initialized_center) {
    AppState *st = model_get();
    *out_lat_e5 = st->user_lat_e5;
    *out_lon_e5 = st->user_lon_e5;
    return;
  }
  *out_lat_e5 = data->center_lat_e5;
  *out_lon_e5 = data->center_lon_e5;
}

uint16_t map_layer_get_fetch_radius_m(MapLayer *map_layer) {
  MapLayerData *data = get_data(map_layer);
  uint8_t idx = data->zoom_idx;
  uint8_t max_idx = (uint8_t)(ARRAY_LENGTH(k_zoom_fetch_radius_m) - 1);
  if (idx > max_idx) idx = max_idx;
  return k_zoom_fetch_radius_m[idx];
}

bool map_layer_needs_road_fetch(MapLayer *map_layer) {
  if (!map_layer) return false;
  AppState *st = model_get();
  if (!st->has_location) return false;
  if (st->road_poly_count == 0 || st->roads_radius_m == 0) return true;

  MapLayerData *data = get_data(map_layer);
  int32_t clat = data->initialized_center ? data->center_lat_e5 : st->user_lat_e5;
  int32_t clon = data->initialized_center ? data->center_lon_e5 : st->user_lon_e5;

  int16_t dx = 0, dy = 0;
  model_latlon_to_meters(clat, clon, st->roads_origin_lat_e5, st->roads_origin_lon_e5, &dx, &dy);

  uint16_t req_r = map_layer_get_fetch_radius_m(map_layer);
  int32_t loaded_m = (int32_t)st->roads_radius_m;

  int req_tier = (req_r <= 1050) ? 0 : ((req_r <= 1850) ? 1 : 2);
  int cur_tier = (loaded_m <= 1050) ? 0 : ((loaded_m <= 1850) ? 1 : 2);
  if (req_tier != cur_tier) return true;

  if (abs(dx) > (loaded_m / 2) || abs(dy) > (loaded_m / 2)) return true;

  if (data->zoom_idx <= 3) {
    GRect bounds = layer_get_bounds(map_layer);
    int32_t scale = (int32_t)k_zoom_m_per_px_x16[data->zoom_idx];
    int32_t half_w_m = ((int32_t)(bounds.size.w / 2) * scale) / 16;
    int32_t half_h_m = ((int32_t)(bounds.size.h / 2) * scale) / 16;
    int32_t safe_m = (loaded_m * 92) / 100;
    if ((int32_t)abs(dx) + half_w_m > safe_m || (int32_t)abs(dy) + half_h_m > safe_m) {
      return true;
    }
  }
  return false;
}

void map_layer_pan_by_pixels(MapLayer *map_layer, int16_t px_dx, int16_t px_dy) {
  MapLayerData *data = get_data(map_layer);
  AppState *st = model_get();
  if (!data->initialized_center) {
    data->center_lat_e5 = st->user_lat_e5;
    data->center_lon_e5 = st->user_lon_e5;
    data->initialized_center = true;
  }
  int32_t scale = (int32_t)k_zoom_m_per_px_x16[data->zoom_idx];
  int16_t dmx = (int16_t)((-(int32_t)px_dx * scale) / 16);
  int16_t dmy = (int16_t)(((int32_t)px_dy * scale) / 16);
  model_meters_to_latlon(dmx, dmy, data->center_lat_e5, data->center_lon_e5,
                         &data->center_lat_e5, &data->center_lon_e5);
  layer_mark_dirty(map_layer);
}

bool map_layer_zoom_in(MapLayer *map_layer) {
  MapLayerData *data = get_data(map_layer);
  if (data->zoom_idx == 0) return false;
  data->zoom_idx--;
  layer_mark_dirty(map_layer);
  return true;
}

bool map_layer_zoom_out(MapLayer *map_layer) {
  MapLayerData *data = get_data(map_layer);
  uint8_t max_z = (data->mode == MAP_MODE_FULL_ROUTE) ? MAX_ZOOM_ROUTE : MAX_ZOOM_EXPLORE;
  if (data->zoom_idx >= max_z) return false;
  data->zoom_idx++;
  layer_mark_dirty(map_layer);
  return true;
}

bool map_layer_handle_tap(MapLayer *map_layer, int16_t x, int16_t y) {
  MapLayerData *data = get_data(map_layer);
  AppState *st = model_get();
  GRect bounds = layer_get_bounds(map_layer);
  int16_t hw = bounds.size.w / 2;
  int16_t hh = bounds.size.h / 2;

  int16_t veh_cam_dx = 0, veh_cam_dy = 0;
  int16_t stops_cam_dx = 0, stops_cam_dy = 0;
  model_latlon_to_meters(data->center_lat_e5, data->center_lon_e5,
                         st->veh_origin_lat_e5, st->veh_origin_lon_e5,
                         &veh_cam_dx, &veh_cam_dy);
  model_latlon_to_meters(data->center_lat_e5, data->center_lon_e5,
                         st->stops_origin_lat_e5, st->stops_origin_lon_e5,
                         &stops_cam_dx, &stops_cam_dy);
  uint16_t scale_x16 = k_zoom_m_per_px_x16[data->zoom_idx];

  int32_t best_dist2 = 24 * 24;
  bool found = false;
  bool best_is_veh = false;
  int16_t best_idx = -1;

  for (uint8_t i = 0; i < st->map_vehicle_count; i++) {
    GPoint pt = project_point(st->map_vehicles[i].dx_m, st->map_vehicles[i].dy_m,
                              veh_cam_dx, veh_cam_dy, scale_x16, hw, hh);
    int32_t dx = (int32_t)pt.x - x;
    int32_t dy = (int32_t)pt.y - y;
    int32_t d2 = dx * dx + dy * dy;
    if (d2 <= best_dist2) {
      best_dist2 = d2;
      found = true;
      best_is_veh = true;
      best_idx = (int16_t)i;
    }
  }

  for (uint8_t i = 0; i < st->map_stop_count; i++) {
    GPoint pt = project_point(st->map_stops[i].dx_m, st->map_stops[i].dy_m,
                              stops_cam_dx, stops_cam_dy, scale_x16, hw, hh);
    int32_t dx = (int32_t)pt.x - x;
    int32_t dy = (int32_t)pt.y - y;
    int32_t d2 = dx * dx + dy * dy;
    if (d2 < best_dist2) {
      best_dist2 = d2;
      found = true;
      best_is_veh = false;
      best_idx = (int16_t)i;
    }
  }

  if (found) {
    data->selection.has_selection = true;
    data->selection.is_vehicle = best_is_veh;
    data->selection.index = best_idx;
  } else {
    data->selection.has_selection = false;
  }
  update_badge_layout(map_layer);
  layer_mark_dirty(map_layer);
  return found;
}

void map_layer_clear_selection(MapLayer *map_layer) {
  get_data(map_layer)->selection.has_selection = false;
  update_badge_layout(map_layer);
  layer_mark_dirty(map_layer);
}

MapSelection map_layer_get_selection(MapLayer *map_layer) {
  return get_data(map_layer)->selection;
}

void map_layer_refresh_hud(MapLayer *map_layer) {
  if (!map_layer) return;
  update_badge_layout(map_layer);
  layer_mark_dirty(map_layer);
}

void map_layer_set_active(MapLayer *map_layer, bool active) {
  if (!map_layer) return;
  get_data(map_layer)->is_active = active;
  sync_marquee_timer(map_layer);
}
