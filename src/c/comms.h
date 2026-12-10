#pragma once

#include <pebble.h>
#include "model.h"

typedef enum {
  UPDATE_NONE = 0,
  UPDATE_LOCATION = 1 << 0,
  UPDATE_NEARBY = 1 << 1,
  UPDATE_DESTINATIONS = 1 << 2,
  UPDATE_MAP = 1 << 3,
  UPDATE_DETAIL = 1 << 4,
  UPDATE_DIRECTIONS = 1 << 5,
  UPDATE_STATUS = 1 << 6,
  UPDATE_SAVED_STOPS = 1 << 7
} CommsUpdateFlags;

typedef void (*CommsUpdateCallback)(uint32_t flags);

void comms_init(void);
void comms_deinit(void);
void comms_set_update_callback(CommsUpdateCallback cb);

void comms_request_init_sync(uint16_t map_radius_m);
void comms_request_map_region(int32_t lat_e5, int32_t lon_e5, uint16_t radius_m);
void comms_request_refresh_vehicles(int32_t lat_e5, int32_t lon_e5, uint16_t radius_m);
void comms_request_stop_detail(int16_t nearby_idx, const char *stop_name,
                               int32_t lat_e5, int32_t lon_e5);
void comms_request_directions(int16_t dest_idx, int16_t itin_idx);
void comms_request_save_dest(bool is_current_loc, const char *name,
                             const char *subtitle, int32_t lat_e5, int32_t lon_e5);
void comms_request_save_stop(bool save, const char *stop_name, uint8_t mode,
                             int32_t lat_e5, int32_t lon_e5);
void comms_request_refresh_saved_stops(void);
