#pragma once

#include <pebble.h>

#define MAX_NEARBY       12
#define MAX_DESTINATIONS 8
#define MAX_SAVED_STOPS  8
#define MAX_MAP_STOPS    40
#define MAX_MAP_VEHICLES 28
#define MAX_ROAD_POLYS   160
#define MAX_ROAD_VERTS   960
#define MAX_DETAIL_ITEMS 24
#define MAX_DIR_LEGS     8
#define MAX_ROUTE_PTS    80
#define ETA_UNKNOWN      (-999)

typedef enum {
  MODE_BUS = 0,
  MODE_RAIL = 1,
  MODE_TRAM = 2,
  MODE_COACH = 3,
  MODE_WALK = 4
} TransitMode;

typedef enum {
  CAT_PIN = 0,
  CAT_HOME = 1,
  CAT_WORK = 2,
  CAT_AIRPORT = 3,
  CAT_RAIL = 4,
  CAT_UNI = 5
} DestCategory;

typedef enum {
  ROAD_MAJOR = 1,
  ROAD_MINOR = 2,
  ROAD_WATER = 3,
  ROAD_RAIL = 4,
  ROAD_TRAM = 5,
  ROAD_WATER_AREA = 6,
  ROAD_PARK = 7,
  ROAD_PATH = 8
} RoadKind;

typedef enum {
  CMD_INIT_SYNC = 1,
  CMD_FETCH_MAP_REGION = 2,
  CMD_GET_STOP_DETAIL = 3,
  CMD_GET_DIRECTIONS = 4,
  CMD_SAVE_DESTINATION = 5,
  CMD_REFRESH_VEHICLES = 6,
  CMD_SAVE_STOP = 7,
  CMD_REFRESH_SAVED_STOPS = 8,

  RESP_LOCATION = 10,
  RESP_NEARBY_BEGIN = 11,
  RESP_NEARBY_ITEM = 12,
  RESP_DEST_BEGIN = 13,
  RESP_DEST_ITEM = 14,
  RESP_MAP_STOPS_BLOB = 15,
  RESP_VEHICLES_BLOB = 16,
  RESP_ROADS_BLOB = 17,
  RESP_DETAIL_HEADER = 18,
  RESP_DETAIL_ITEM = 19,
  RESP_DIR_HEADER = 20,
  RESP_DIR_LEG = 21,
  RESP_ROUTE_POLY = 22,
  RESP_STATUS = 23,
  RESP_SAVED_STOP_BEGIN = 24,
  RESP_SAVED_STOP_ITEM = 25
} AppCmd;

typedef struct {
  char stop_name[30];
  char headsign[28];
  char route[10];
  char eta_clock[8];
  char stop_code[10];
  uint32_t distance_m;
  int16_t eta_mins;
  int8_t delay_min;
  uint8_t mode;
  bool is_live;
  bool cancelled;
  int32_t lat_e5;
  int32_t lon_e5;
} NearbyItem;

typedef struct {
  char name[26];
  char subtitle[28];
  uint8_t category;
  uint16_t dist_100m;
  int32_t lat_e5;
  int32_t lon_e5;
} SavedDest;

typedef struct {
  int16_t dx_m;
  int16_t dy_m;
  uint8_t mode;
  uint8_t eta_min;      // 255 = no upcoming ETA
  int8_t nearby_idx;    // -1 if not in nearby list
  char name[20];
} MapStop;

typedef struct {
  int16_t dx_m;
  int16_t dy_m;
  uint8_t mode;
  uint8_t heading_deg2; // heading / 2 (0..179)
  int8_t delay_min;
  bool is_live;
  char route[8];
  char dest[16];
} MapVehicle;

typedef struct {
  int16_t dx_m;
  int16_t dy_m;
} RoadVertex;

typedef struct {
  uint8_t kind;
  uint8_t count;
  uint16_t start_vert;
} RoadPoly;

typedef struct {
  char route[10];
  char headsign[28];
  char clock_str[8];
  char origin[26];
  int16_t eta_mins;
  int8_t delay_min;
  uint8_t mode;
  bool is_live;
  bool cancelled;
} StopDetailItem;

typedef struct {
  bool loading;
  bool is_saved;
  char stop_name[32];
  char subtitle[32];
  uint8_t mode;
  int32_t lat_e5;
  int32_t lon_e5;
  int16_t nearby_idx;
  uint16_t walk_min;
  uint8_t expected_count;
  uint8_t count;
  StopDetailItem items[MAX_DETAIL_ITEMS];
} StopDetail;

typedef struct {
  char badge[10];
  char title[32];
  char subtitle[28];
  char stop_name[28];
  int32_t stop_lat_e5;
  int32_t stop_lon_e5;
  uint8_t poly_start;
  uint8_t poly_count;
  uint16_t duration_min;
  uint16_t distance_m;
  uint8_t mode;
  bool is_live;
} DirLeg;

typedef struct {
  bool loading;
  char dest_name[28];
  char time_range[20];
  char depart_time[8];
  char arrive_time[8];
  uint16_t total_min;
  uint8_t itin_idx;
  uint8_t itin_total;
  uint8_t transfers;
  bool is_live;
  uint8_t leg_count;
  DirLeg legs[MAX_DIR_LEGS];
  int32_t poly_origin_lat_e5;
  int32_t poly_origin_lon_e5;
  uint8_t poly_count;
  RoadVertex poly_pts[MAX_ROUTE_PTS];
} DirectionsData;

typedef struct {
  // User / anchor location
  int32_t user_lat_e5;
  int32_t user_lon_e5;
  char area_name[32];
  bool gps_live;
  bool has_location;

  // Map data origins (per-primitive to avoid origin skew during async pan fetches)
  int32_t map_origin_lat_e5;
  int32_t map_origin_lon_e5;
  int32_t stops_origin_lat_e5;
  int32_t stops_origin_lon_e5;
  int32_t veh_origin_lat_e5;
  int32_t veh_origin_lon_e5;
  int32_t roads_origin_lat_e5;
  int32_t roads_origin_lon_e5;
  uint16_t roads_radius_m;

  // Nearby stops list (ordered by proximity)
  uint8_t nearby_count;
  bool nearby_loading;
  NearbyItem nearby[MAX_NEARBY];

  // Saved destinations (stored newest-first; index dest_count-1 = oldest)
  uint8_t dest_count;
  SavedDest dests[MAX_DESTINATIONS];

  // Saved stops (ordered by proximity ascending: index 0 = nearest)
  uint8_t saved_stop_count;
  NearbyItem saved_stops[MAX_SAVED_STOPS];

  // Live map primitives
  uint8_t map_stop_count;
  MapStop map_stops[MAX_MAP_STOPS];

  uint8_t map_vehicle_count;
  MapVehicle map_vehicles[MAX_MAP_VEHICLES];

  uint8_t road_poly_count;
  uint16_t road_vert_count;
  RoadPoly road_polys[MAX_ROAD_POLYS];
  RoadVertex road_verts[MAX_ROAD_VERTS];

  // Sub-screens
  StopDetail detail;
  DirectionsData directions;

  // Connection & status banners
  bool js_ready;
  bool sync_in_progress;
  char status_msg[36];
} AppState;

void model_init(void);
AppState *model_get(void);
void model_save_destinations(void);
void model_load_destinations(void);
void model_save_saved_stops(void);
void model_load_saved_stops(void);
bool model_is_stop_saved(const char *stop_name, int32_t lat_e5, int32_t lon_e5);

void model_latlon_to_meters(int32_t lat_e5, int32_t lon_e5,
                            int32_t orig_lat_e5, int32_t orig_lon_e5,
                            int16_t *out_dx, int16_t *out_dy);
void model_meters_to_latlon(int16_t dx_m, int16_t dy_m,
                            int32_t orig_lat_e5, int32_t orig_lon_e5,
                            int32_t *out_lat_e5, int32_t *out_lon_e5);

GColor model_mode_color(uint8_t mode);
const char *model_mode_short(uint8_t mode);
void model_format_distance(uint32_t meters, char *buf, size_t len);
void model_format_eta(int16_t mins, bool cancelled, char *buf, size_t len);
