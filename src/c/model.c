#include "model.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>

#define PERSIST_KEY_DEST_COUNT 100
#define PERSIST_KEY_DEST_BASE  110
#define PERSIST_KEY_STOP_COUNT 130
#define PERSIST_KEY_STOP_BASE  140

static AppState s_state;

static void seed_default_destinations(void) {
  s_state.dest_count = 4;

  snprintf(s_state.dests[0].name, sizeof(s_state.dests[0].name), "Heuston Station");
  snprintf(s_state.dests[0].subtitle, sizeof(s_state.dests[0].subtitle), "Dublin · Rail & Luas");
  s_state.dests[0].category = CAT_RAIL;
  s_state.dests[0].dist_100m = 23;
  s_state.dests[0].lat_e5 = 5334640;
  s_state.dests[0].lon_e5 = -629250;

  snprintf(s_state.dests[1].name, sizeof(s_state.dests[1].name), "Dublin Airport");
  snprintf(s_state.dests[1].subtitle, sizeof(s_state.dests[1].subtitle), "T1/T2 · Coach & Bus");
  s_state.dests[1].category = CAT_AIRPORT;
  s_state.dests[1].dist_100m = 95;
  s_state.dests[1].lat_e5 = 5342640;
  s_state.dests[1].lon_e5 = -624990;

  snprintf(s_state.dests[2].name, sizeof(s_state.dests[2].name), "Connolly Station");
  snprintf(s_state.dests[2].subtitle, sizeof(s_state.dests[2].subtitle), "Dublin · DART & Rail");
  s_state.dests[2].category = CAT_RAIL;
  s_state.dests[2].dist_100m = 8;
  s_state.dests[2].lat_e5 = 5335130;
  s_state.dests[2].lon_e5 = -624960;

  snprintf(s_state.dests[3].name, sizeof(s_state.dests[3].name), "Trinity College");
  snprintf(s_state.dests[3].subtitle, sizeof(s_state.dests[3].subtitle), "College Green · Dublin 2");
  s_state.dests[3].category = CAT_UNI;
  s_state.dests[3].dist_100m = 6;
  s_state.dests[3].lat_e5 = 5334430;
  s_state.dests[3].lon_e5 = -625910;
}

void model_save_destinations(void) {
  persist_write_int(PERSIST_KEY_DEST_COUNT, (int32_t)s_state.dest_count);
  for (uint8_t i = 0; i < s_state.dest_count && i < MAX_DESTINATIONS; i++) {
    persist_write_data(PERSIST_KEY_DEST_BASE + i, &s_state.dests[i], sizeof(SavedDest));
  }
}

void model_load_destinations(void) {
  if (!persist_exists(PERSIST_KEY_DEST_COUNT)) {
    seed_default_destinations();
    return;
  }
  int32_t cnt = persist_read_int(PERSIST_KEY_DEST_COUNT);
  if (cnt <= 0 || cnt > MAX_DESTINATIONS) {
    seed_default_destinations();
    return;
  }
  uint8_t loaded = 0;
  for (int32_t i = 0; i < cnt; i++) {
    if (persist_exists(PERSIST_KEY_DEST_BASE + i) &&
        persist_get_size(PERSIST_KEY_DEST_BASE + i) == sizeof(SavedDest)) {
      if (persist_read_data(PERSIST_KEY_DEST_BASE + i, &s_state.dests[loaded], sizeof(SavedDest)) ==
          sizeof(SavedDest)) {
        loaded++;
      }
    }
  }
  if (loaded == 0) {
    seed_default_destinations();
  } else {
    s_state.dest_count = loaded;
  }
}

void model_save_saved_stops(void) {
  persist_write_int(PERSIST_KEY_STOP_COUNT, (int32_t)s_state.saved_stop_count);
  for (uint8_t i = 0; i < s_state.saved_stop_count && i < MAX_SAVED_STOPS; i++) {
    persist_write_data(PERSIST_KEY_STOP_BASE + i, &s_state.saved_stops[i], sizeof(NearbyItem));
  }
}

void model_load_saved_stops(void) {
  if (!persist_exists(PERSIST_KEY_STOP_COUNT)) {
    s_state.saved_stop_count = 0;
    return;
  }
  int32_t cnt = persist_read_int(PERSIST_KEY_STOP_COUNT);
  if (cnt <= 0 || cnt > MAX_SAVED_STOPS) {
    s_state.saved_stop_count = 0;
    return;
  }
  uint8_t loaded = 0;
  for (int32_t i = 0; i < cnt; i++) {
    if (persist_exists(PERSIST_KEY_STOP_BASE + i) &&
        persist_get_size(PERSIST_KEY_STOP_BASE + i) == sizeof(NearbyItem)) {
      if (persist_read_data(PERSIST_KEY_STOP_BASE + i, &s_state.saved_stops[loaded], sizeof(NearbyItem)) ==
          sizeof(NearbyItem)) {
        // Clear volatile ETA fields until refreshed from phone
        s_state.saved_stops[loaded].eta_mins = ETA_UNKNOWN;
        s_state.saved_stops[loaded].delay_min = 0;
        s_state.saved_stops[loaded].is_live = false;
        s_state.saved_stops[loaded].cancelled = false;
        s_state.saved_stops[loaded].eta_clock[0] = '\0';
        loaded++;
      }
    }
  }
  s_state.saved_stop_count = loaded;
}

static bool str_eq_ci_prefix(const char *a, const char *b) {
  if (!a || !b || !a[0] || !b[0]) return false;
  size_t i = 0;
  while (a[i] && b[i]) {
    if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) {
      return false;
    }
    i++;
  }
  return true;
}

bool model_is_stop_saved(const char *stop_name, int32_t lat_e5, int32_t lon_e5) {
  for (uint8_t i = 0; i < s_state.saved_stop_count; i++) {
    const NearbyItem *ss = &s_state.saved_stops[i];
    int16_t dx = 0, dy = 0;
    model_latlon_to_meters(lat_e5, lon_e5, ss->lat_e5, ss->lon_e5, &dx, &dy);
    if (abs(dx) <= 15 && abs(dy) <= 15) return true;
    if (abs(dx) <= 45 && abs(dy) <= 45 && str_eq_ci_prefix(stop_name, ss->stop_name)) {
      return true;
    }
  }
  return false;
}

void model_init(void) {
  memset(&s_state, 0, sizeof(s_state));
  // Default Ireland center (O'Connell St, Dublin) until live GPS/config arrives
  s_state.user_lat_e5 = 5334980;
  s_state.user_lon_e5 = -626030;
  s_state.map_origin_lat_e5 = 5334980;
  s_state.map_origin_lon_e5 = -626030;
  s_state.stops_origin_lat_e5 = 5334980;
  s_state.stops_origin_lon_e5 = -626030;
  s_state.veh_origin_lat_e5 = 5334980;
  s_state.veh_origin_lon_e5 = -626030;
  s_state.roads_origin_lat_e5 = 5334980;
  s_state.roads_origin_lon_e5 = -626030;
  snprintf(s_state.area_name, sizeof(s_state.area_name), "Dublin");
  s_state.nearby_loading = true;
  snprintf(s_state.status_msg, sizeof(s_state.status_msg), "Connecting to TFI...");
  model_load_destinations();
  model_load_saved_stops();
}

AppState *model_get(void) {
  return &s_state;
}

void model_latlon_to_meters(int32_t lat_e5, int32_t lon_e5,
                            int32_t orig_lat_e5, int32_t orig_lon_e5,
                            int16_t *out_dx, int16_t *out_dy) {
  int32_t dlat = lat_e5 - orig_lat_e5;
  int32_t dlon = lon_e5 - orig_lon_e5;
  // Across Ireland (51.4N - 55.4N), 1e-5 deg lat = 1.112m, 1e-5 deg lon * cos(53.3) = 0.665m
  int32_t dx = (dlon * 665) / 1000;
  int32_t dy = (dlat * 1112) / 1000;
  if (dx > 32000) dx = 32000;
  if (dx < -32000) dx = -32000;
  if (dy > 32000) dy = 32000;
  if (dy < -32000) dy = -32000;
  *out_dx = (int16_t)dx;
  *out_dy = (int16_t)dy;
}

void model_meters_to_latlon(int16_t dx_m, int16_t dy_m,
                            int32_t orig_lat_e5, int32_t orig_lon_e5,
                            int32_t *out_lat_e5, int32_t *out_lon_e5) {
  int32_t dlat = ((int32_t)dy_m * 1000) / 1112;
  int32_t dlon = ((int32_t)dx_m * 1000) / 665;
  *out_lat_e5 = orig_lat_e5 + dlat;
  *out_lon_e5 = orig_lon_e5 + dlon;
}

GColor model_mode_color(uint8_t mode) {
  switch (mode) {
    case MODE_BUS:
      return GColorDarkGreen;
    case MODE_RAIL:
      return GColorCobaltBlue;
    case MODE_TRAM:
      return GColorPurple;
    case MODE_COACH:
      return GColorOrange;
    case MODE_WALK:
    default:
      return GColorDarkGray;
  }
}

const char *model_mode_short(uint8_t mode) {
  switch (mode) {
    case MODE_BUS:
      return "BUS";
    case MODE_RAIL:
      return "RAIL";
    case MODE_TRAM:
      return "LUAS";
    case MODE_COACH:
      return "COACH";
    case MODE_WALK:
    default:
      return "WALK";
  }
}

void model_format_distance(uint32_t meters, char *buf, size_t len) {
  if (meters < 1000) {
    snprintf(buf, len, "%um", (unsigned)meters);
  } else if (meters < 100000) {
    unsigned km = (unsigned)(meters / 1000);
    unsigned tenth = (unsigned)((meters % 1000) / 100);
    snprintf(buf, len, "%u.%ukm", km, tenth);
  } else {
    unsigned km = (unsigned)((meters + 500) / 1000);
    snprintf(buf, len, "%ukm", km);
  }
}

void model_format_eta(int16_t mins, bool cancelled, char *buf, size_t len) {
  if (cancelled) {
    snprintf(buf, len, "CANC");
  } else if (mins <= ETA_UNKNOWN) {
    snprintf(buf, len, "--");
  } else if (mins < 0) {
    snprintf(buf, len, "%dm ago", (int)(-mins));
  } else if (mins == 0) {
    snprintf(buf, len, "DUE");
  } else if (mins < 60) {
    snprintf(buf, len, "%dm", (int)mins);
  } else {
    snprintf(buf, len, "%dh%02d", (int)(mins / 60), (int)(mins % 60));
  }
}
