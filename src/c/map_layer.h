#pragma once

#include <pebble.h>
#include "model.h"

typedef enum {
  MAP_MODE_TOP_FOCUSED = 0,
  MAP_MODE_TOP_PASSIVE = 1,
  MAP_MODE_BOTTOM_PASSIVE = 2,
  MAP_MODE_FULL_EXPLORE = 3,
  MAP_MODE_FULL_ROUTE = 4
} MapLayerMode;

typedef struct {
  bool has_selection;
  bool is_vehicle;
  int16_t index; // index in map_stops or map_vehicles
} MapSelection;

typedef Layer MapLayer;

MapLayer *map_layer_create(GRect frame);
void map_layer_destroy(MapLayer *map_layer);

void map_layer_set_mode(MapLayer *map_layer, MapLayerMode mode);
MapLayerMode map_layer_get_mode(MapLayer *map_layer);

void map_layer_set_highlighted_nearby(MapLayer *map_layer, int16_t nearby_idx);
void map_layer_set_highlighted_dest(MapLayer *map_layer, int16_t dest_idx);
void map_layer_set_highlighted_saved_stop(MapLayer *map_layer, int16_t saved_stop_idx);

void map_layer_center_on_user(MapLayer *map_layer);
void map_layer_center_on_route(MapLayer *map_layer);
void map_layer_center_on_route_range(MapLayer *map_layer, uint8_t start_idx, uint8_t count,
                                     int32_t fallback_lat_e5, int32_t fallback_lon_e5,
                                     const char *focus_label);
void map_layer_get_center(MapLayer *map_layer, int32_t *out_lat_e5, int32_t *out_lon_e5);
uint16_t map_layer_get_fetch_radius_m(MapLayer *map_layer);
bool map_layer_needs_road_fetch(MapLayer *map_layer);

void map_layer_pan_by_pixels(MapLayer *map_layer, int16_t px_dx, int16_t px_dy);
bool map_layer_zoom_in(MapLayer *map_layer);
bool map_layer_zoom_out(MapLayer *map_layer);

bool map_layer_handle_tap(MapLayer *map_layer, int16_t x, int16_t y);
void map_layer_clear_selection(MapLayer *map_layer);
MapSelection map_layer_get_selection(MapLayer *map_layer);

void map_layer_refresh_hud(MapLayer *map_layer);
void map_layer_set_active(MapLayer *map_layer, bool active);

