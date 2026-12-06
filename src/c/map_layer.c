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

#define MAX_ZOOM_EXPLORE 3
#define MAX_ZOOM_ROUTE   4

typedef struct {
  MapLayerMode mode;
  int32_t center_lat_e5;
  int32_t center_lon_e5;
  bool initialized_center;
  uint8_t zoom_idx;
  int16_t highlighted_nearby_idx;
  int16_t highlighted_dest_idx;
  MapSelection selection;
} MapLayerData;

static MapLayerData *get_data(MapLayer *layer) {
  return (MapLayerData *)layer_get_data(layer);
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

static void draw_roads_and_water(GContext *ctx, const AppState *st, GRect bounds,
                                 int16_t cam_dx_m, int16_t cam_dy_m, uint16_t scale_x16) {
  int16_t hw = bounds.size.w / 2;
  int16_t hh = bounds.size.h / 2;

  // Draw order: water -> minor roads -> major roads -> rail/tram
  static const uint8_t passes[] = {ROAD_WATER, ROAD_MINOR, ROAD_MAJOR, ROAD_RAIL, ROAD_TRAM};
  for (size_t pass = 0; pass < sizeof(passes); pass++) {
    uint8_t target_kind = passes[pass];
    GColor color = GColorLightGray;
    uint8_t width = 1;
    if (target_kind == ROAD_WATER) {
      color = GColorPictonBlue;
      width = 4;
    } else if (target_kind == ROAD_MINOR) {
      color = GColorLightGray;
      width = 1;
    } else if (target_kind == ROAD_MAJOR) {
      color = GColorDarkGray;
      width = 2;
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
        if (point_in_rect(prev, bounds, 40) || point_in_rect(cur, bounds, 40)) {
          graphics_draw_line(ctx, prev, cur);
        }
        prev = cur;
      }
    }
  }
}

static void draw_route_overlay(GContext *ctx, const AppState *st, GRect bounds,
                               int16_t cam_dx_m, int16_t cam_dy_m, uint16_t scale_x16) {
  if (st->directions.poly_count < 2) return;
  int16_t hw = bounds.size.w / 2;
  int16_t hh = bounds.size.h / 2;

  int16_t orig_dx = 0, orig_dy = 0;
  model_latlon_to_meters(st->directions.poly_origin_lat_e5, st->directions.poly_origin_lon_e5,
                         st->map_origin_lat_e5, st->map_origin_lon_e5, &orig_dx, &orig_dy);

  // Dark casing pass
  graphics_context_set_stroke_color(ctx, GColorBlack);
  graphics_context_set_stroke_width(ctx, 5);
  GPoint prev = project_point(st->directions.poly_pts[0].dx_m + orig_dx,
                              st->directions.poly_pts[0].dy_m + orig_dy,
                              cam_dx_m, cam_dy_m, scale_x16, hw, hh);
  for (uint8_t i = 1; i < st->directions.poly_count; i++) {
    GPoint cur = project_point(st->directions.poly_pts[i].dx_m + orig_dx,
                               st->directions.poly_pts[i].dy_m + orig_dy,
                               cam_dx_m, cam_dy_m, scale_x16, hw, hh);
    graphics_draw_line(ctx, prev, cur);
    prev = cur;
  }

  // Bright orange core pass
  graphics_context_set_stroke_color(ctx, GColorOrange);
  graphics_context_set_stroke_width(ctx, 3);
  prev = project_point(st->directions.poly_pts[0].dx_m + orig_dx,
                       st->directions.poly_pts[0].dy_m + orig_dy,
                       cam_dx_m, cam_dy_m, scale_x16, hw, hh);
  for (uint8_t i = 1; i < st->directions.poly_count; i++) {
    GPoint cur = project_point(st->directions.poly_pts[i].dx_m + orig_dx,
                               st->directions.poly_pts[i].dy_m + orig_dy,
                               cam_dx_m, cam_dy_m, scale_x16, hw, hh);
    graphics_draw_line(ctx, prev, cur);
    prev = cur;
  }

  // Destination end pin
  GPoint end_pt = prev;
  graphics_context_set_fill_color(ctx, GColorRed);
  graphics_fill_circle(ctx, end_pt, 6);
  graphics_context_set_stroke_color(ctx, GColorBlack);
  graphics_context_set_stroke_width(ctx, 1);
  graphics_draw_circle(ctx, end_pt, 6);
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_circle(ctx, end_pt, 2);
}

static void draw_stops(GContext *ctx, const AppState *st, const MapLayerData *data, GRect bounds,
                       int16_t cam_dx_m, int16_t cam_dy_m, uint16_t scale_x16) {
  int16_t hw = bounds.size.w / 2;
  int16_t hh = bounds.size.h / 2;
  bool compact = (data->mode != MAP_MODE_FULL_EXPLORE && data->mode != MAP_MODE_FULL_ROUTE);
  int16_t r_bus = compact ? 3 : 5;

  for (uint8_t i = 0; i < st->map_stop_count; i++) {
    const MapStop *ms = &st->map_stops[i];
    GPoint pt = project_point(ms->dx_m, ms->dy_m, cam_dx_m, cam_dy_m, scale_x16, hw, hh);
    if (!point_in_rect(pt, bounds, 12)) continue;

    bool is_highlighted = (data->mode == MAP_MODE_TOP_PASSIVE &&
                           data->highlighted_nearby_idx >= 0 &&
                           ms->nearby_idx == data->highlighted_nearby_idx) ||
                          (data->selection.has_selection && !data->selection.is_vehicle &&
                           data->selection.index == (int16_t)i);

    if (is_highlighted) {
      graphics_context_set_fill_color(ctx, GColorChromeYellow);
      graphics_fill_circle(ctx, pt, r_bus + 5);
      graphics_context_set_stroke_color(ctx, GColorOrange);
      graphics_context_set_stroke_width(ctx, 2);
      graphics_draw_circle(ctx, pt, r_bus + 5);
    }

    GColor fill = model_mode_color(ms->mode);
    if (ms->mode == MODE_RAIL) {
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
}

static void draw_vehicles(GContext *ctx, const AppState *st, const MapLayerData *data, GRect bounds,
                          int16_t cam_dx_m, int16_t cam_dy_m, uint16_t scale_x16) {
  int16_t hw = bounds.size.w / 2;
  int16_t hh = bounds.size.h / 2;
  bool full_mode = (data->mode == MAP_MODE_FULL_EXPLORE || data->mode == MAP_MODE_FULL_ROUTE);
  GFont label_font = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);

  // Track placed label rects to avoid messy overlapping text on Pebble screen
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

    // Heading tick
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

    // Draw crisp route tag in full screen mode if room & not colliding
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

static void draw_user_beacon(GContext *ctx, const AppState *st, GRect bounds,
                             int16_t cam_dx_m, int16_t cam_dy_m, uint16_t scale_x16) {
  int16_t udx = 0, udy = 0;
  model_latlon_to_meters(st->user_lat_e5, st->user_lon_e5,
                         st->map_origin_lat_e5, st->map_origin_lon_e5, &udx, &udy);
  GPoint upt = project_point(udx, udy, cam_dx_m, cam_dy_m, scale_x16,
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

  if (data->mode == MAP_MODE_TOP_FOCUSED || data->mode == MAP_MODE_TOP_PASSIVE) {
    // Top-left time pill
    draw_pill(ctx, GRect(4, 3, 40, 16), GColorBlack, GColorBlack, clock_buf, GColorWhite, f14b);

    // Top-right action hint pill
    char rbuf[26];
    if (data->mode == MAP_MODE_TOP_FOCUSED) {
      if (st->map_vehicle_count > 0) {
        snprintf(rbuf, sizeof(rbuf), "%u LIVE", (unsigned)st->map_vehicle_count);
      } else {
        snprintf(rbuf, sizeof(rbuf), "MAP [>]");
      }
      draw_pill(ctx, GRect(bounds.size.w - 58, 3, 54, 16),
                GColorJaegerGreen, GColorDarkGreen, rbuf, GColorWhite, f14b);
    } else {
      snprintf(rbuf, sizeof(rbuf), "%s", st->area_name);
      draw_pill(ctx, GRect(bounds.size.w - 64, 3, 60, 16),
                GColorDarkGray, GColorBlack, rbuf, GColorWhite, f14);
    }

    // Bottom divider bar separating top 1/3 map from bottom 2/3 list
    GColor bar_col = (data->mode == MAP_MODE_TOP_FOCUSED) ? GColorJaegerGreen : GColorDarkGray;
    graphics_context_set_fill_color(ctx, bar_col);
    graphics_fill_rect(ctx, GRect(0, bounds.size.h - 3, bounds.size.w, 3), 0, GCornerNone);
  } else if (data->mode == MAP_MODE_BOTTOM_PASSIVE) {
    // Top divider bar separating destinations list from bottom 1/3 map
    graphics_context_set_fill_color(ctx, GColorCobaltBlue);
    graphics_fill_rect(ctx, GRect(0, 0, bounds.size.w, 3), 0, GCornerNone);

    char lbuf[40];
    if (data->highlighted_dest_idx >= 0 && data->highlighted_dest_idx < st->dest_count) {
      const SavedDest *d = &st->dests[data->highlighted_dest_idx];
      char dist_str[10];
      model_format_distance(d->dist_100m * 100, dist_str, sizeof(dist_str));
      snprintf(lbuf, sizeof(lbuf), "%s · %s", st->area_name, dist_str);
    } else {
      snprintf(lbuf, sizeof(lbuf), "%s", st->area_name);
    }
    draw_pill(ctx, GRect(4, bounds.size.h - 20, bounds.size.w - 8, 16),
              GColorBlack, GColorCobaltBlue, lbuf, GColorWhite, f14);
  } else {
    // MAP_MODE_FULL_EXPLORE or MAP_MODE_FULL_ROUTE
    // Top Pebble status bar (20px)
    graphics_context_set_fill_color(ctx, GColorBlack);
    graphics_fill_rect(ctx, GRect(0, 0, bounds.size.w, 20), 0, GCornerNone);

    graphics_context_set_text_color(ctx, GColorWhite);
    graphics_draw_text(ctx, clock_buf, f14b, GRect(5, 0, 42, 18),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);

    char mid[26];
    if (data->mode == MAP_MODE_FULL_ROUTE) {
      snprintf(mid, sizeof(mid), "ROUTE · %um", (unsigned)st->directions.total_min);
    } else {
      uint8_t buses = 0, rails = 0;
      for (uint8_t i = 0; i < st->map_vehicle_count; i++) {
        if (st->map_vehicles[i].mode == MODE_RAIL) rails++;
        else buses++;
      }
      if (buses + rails > 0) {
        snprintf(mid, sizeof(mid), "%u BUS · %u RAIL", (unsigned)buses, (unsigned)rails);
      } else {
        snprintf(mid, sizeof(mid), "%s", st->area_name);
      }
    }
    graphics_context_set_text_color(ctx, GColorMintGreen);
    graphics_draw_text(ctx, mid, f14b, GRect(46, 0, bounds.size.w - 94, 18),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);

    // Zoom scale pill right
    const char *zlabel = k_zoom_labels[data->zoom_idx];
    graphics_context_set_text_color(ctx, GColorChromeYellow);
    graphics_draw_text(ctx, zlabel, f14b, GRect(bounds.size.w - 46, 0, 42, 18),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentRight, NULL);

    // Subtle right-edge button affordance micro-pills (UP=+, SEL=center/info, DOWN=-)
    int16_t rx = bounds.size.w - 17;
    draw_pill(ctx, GRect(rx, 30, 15, 16), GColorBlack, GColorDarkGray, "+", GColorWhite, f14b);
    const char *sel_sym = (data->selection.has_selection && !data->selection.is_vehicle) ? "i" : "o";
    GColor sel_col = (data->selection.has_selection && !data->selection.is_vehicle)
                         ? GColorJaegerGreen
                         : GColorCobaltBlue;
    draw_pill(ctx, GRect(rx, bounds.size.h / 2 - 8, 15, 16),
              sel_col, GColorBlack, sel_sym, GColorWhite, f14b);
    draw_pill(ctx, GRect(rx, bounds.size.h - 62, 15, 16),
              GColorBlack, GColorDarkGray, "-", GColorWhite, f14b);

    // Scale bar bottom-left (above callout area)
    int16_t bar_y = data->selection.has_selection ? (bounds.size.h - 46) : (bounds.size.h - 26);
    int16_t bar_px = (int16_t)((k_zoom_bar_meters[data->zoom_idx] * 16) /
                               k_zoom_m_per_px_x16[data->zoom_idx]);
    if (bar_px > 60) bar_px = 60;
    if (bar_px < 16) bar_px = 16;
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
      GColor accent = GColorJaegerGreen;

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
      const char *hint = "Drag to pan · Tap pin";
#ifdef PBL_TOUCH
      if (!touch_service_is_enabled()) {
        hint = "Touch off · SEL center";
      }
#endif
      if (data->mode == MAP_MODE_FULL_ROUTE) {
        hint = st->directions.dest_name;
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

  int16_t cam_dx_m = 0, cam_dy_m = 0;
  model_latlon_to_meters(data->center_lat_e5, data->center_lon_e5,
                         st->map_origin_lat_e5, st->map_origin_lon_e5,
                         &cam_dx_m, &cam_dy_m);
  uint16_t scale_x16 = k_zoom_m_per_px_x16[data->zoom_idx];

  // Crisp Pebble reflective white paper background
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  // Subtle cartographic dot grid (every 40px)
  graphics_context_set_fill_color(ctx, GColorLightGray);
  for (int16_t gx = 20; gx < bounds.size.w; gx += 40) {
    for (int16_t gy = 20; gy < bounds.size.h; gy += 40) {
      graphics_fill_rect(ctx, GRect(gx, gy, 1, 1), 0, GCornerNone);
    }
  }

  draw_roads_and_water(ctx, st, bounds, cam_dx_m, cam_dy_m, scale_x16);

  if (data->mode == MAP_MODE_FULL_ROUTE) {
    draw_route_overlay(ctx, st, bounds, cam_dx_m, cam_dy_m, scale_x16);
  }

  draw_stops(ctx, st, data, bounds, cam_dx_m, cam_dy_m, scale_x16);
  draw_vehicles(ctx, st, data, bounds, cam_dx_m, cam_dy_m, scale_x16);
  draw_user_beacon(ctx, st, bounds, cam_dx_m, cam_dy_m, scale_x16);
  draw_hud(ctx, st, data, bounds);
}

MapLayer *map_layer_create(GRect frame) {
  Layer *layer = layer_create_with_data(frame, sizeof(MapLayerData));
  MapLayerData *data = (MapLayerData *)layer_get_data(layer);
  memset(data, 0, sizeof(MapLayerData));
  data->mode = MAP_MODE_TOP_FOCUSED;
  data->zoom_idx = 1; // 3.25 m/px
  data->highlighted_nearby_idx = -1;
  data->highlighted_dest_idx = -1;
  layer_set_update_proc(layer, map_layer_update_proc);
  return layer;
}

void map_layer_destroy(MapLayer *map_layer) {
  if (map_layer) {
    layer_destroy(map_layer);
  }
}

void map_layer_set_mode(MapLayer *map_layer, MapLayerMode mode) {
  MapLayerData *data = get_data(map_layer);
  data->mode = mode;
  if (mode != MAP_MODE_FULL_EXPLORE && mode != MAP_MODE_FULL_ROUTE) {
    data->selection.has_selection = false;
  }
  layer_mark_dirty(map_layer);
}

MapLayerMode map_layer_get_mode(MapLayer *map_layer) {
  return get_data(map_layer)->mode;
}

void map_layer_set_highlighted_nearby(MapLayer *map_layer, int16_t nearby_idx) {
  MapLayerData *data = get_data(map_layer);
  data->highlighted_nearby_idx = nearby_idx;
  // Center compact map smoothly toward selected stop if in range
  AppState *st = model_get();
  if (nearby_idx >= 0 && nearby_idx < st->nearby_count) {
    data->center_lat_e5 = st->nearby[nearby_idx].lat_e5;
    data->center_lon_e5 = st->nearby[nearby_idx].lon_e5;
    data->initialized_center = true;
  }
  layer_mark_dirty(map_layer);
}

void map_layer_set_highlighted_dest(MapLayer *map_layer, int16_t dest_idx) {
  get_data(map_layer)->highlighted_dest_idx = dest_idx;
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
  layer_mark_dirty(map_layer);
}

void map_layer_center_on_route(MapLayer *map_layer) {
  MapLayerData *data = get_data(map_layer);
  AppState *st = model_get();
  if (st->directions.poly_count == 0) {
    map_layer_center_on_user(map_layer);
    return;
  }
  int16_t min_x = 32000, max_x = -32000, min_y = 32000, max_y = -32000;
  for (uint8_t i = 0; i < st->directions.poly_count; i++) {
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
  int32_t span = (span_x > span_y) ? span_x : span_y;
  GRect b = layer_get_bounds(map_layer);
  int32_t target_px = (b.size.w > 40) ? (b.size.w - 36) : 160;
  data->zoom_idx = MAX_ZOOM_ROUTE;
  for (uint8_t z = 0; z <= MAX_ZOOM_ROUTE; z++) {
    int32_t cap_m = (target_px * (int32_t)k_zoom_m_per_px_x16[z]) / 16;
    if (cap_m >= span) {
      data->zoom_idx = z;
      break;
    }
  }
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
  // Half-diagonal in meters + padding, clamped 650..4000m
  uint32_t r = ((uint32_t)k_zoom_m_per_px_x16[data->zoom_idx] * 160) / 16;
  if (r < 650) r = 650;
  if (r > 4000) r = 4000;
  return (uint16_t)r;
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

  int16_t cam_dx_m = 0, cam_dy_m = 0;
  model_latlon_to_meters(data->center_lat_e5, data->center_lon_e5,
                         st->map_origin_lat_e5, st->map_origin_lon_e5,
                         &cam_dx_m, &cam_dy_m);
  uint16_t scale_x16 = k_zoom_m_per_px_x16[data->zoom_idx];

  int32_t best_dist2 = 24 * 24;
  bool found = false;
  bool best_is_veh = false;
  int16_t best_idx = -1;

  // Prefer vehicles slightly if right on top of a stop, else closest pin within 24px
  for (uint8_t i = 0; i < st->map_vehicle_count; i++) {
    GPoint pt = project_point(st->map_vehicles[i].dx_m, st->map_vehicles[i].dy_m,
                              cam_dx_m, cam_dy_m, scale_x16, hw, hh);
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
                              cam_dx_m, cam_dy_m, scale_x16, hw, hh);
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
  layer_mark_dirty(map_layer);
  return found;
}

void map_layer_clear_selection(MapLayer *map_layer) {
  get_data(map_layer)->selection.has_selection = false;
  layer_mark_dirty(map_layer);
}

MapSelection map_layer_get_selection(MapLayer *map_layer) {
  return get_data(map_layer)->selection;
}
