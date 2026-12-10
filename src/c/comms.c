#include "comms.h"
#include <string.h>
#include <stdio.h>

#define OUTBOX_QUEUE_SIZE 6

typedef struct {
  uint8_t cmd;
  int16_t index;
  int16_t meta_a;
  int16_t meta_b;
  int32_t lat_e5;
  int32_t lon_e5;
  uint16_t radius_m;
  char title[32];
  char subtitle[32];
  uint8_t retries;
} OutboxMsg;

static CommsUpdateCallback s_update_cb = NULL;
static OutboxMsg s_queue[OUTBOX_QUEUE_SIZE];
static uint8_t s_q_head = 0;
static uint8_t s_q_tail = 0;
static uint8_t s_q_count = 0;
static bool s_outbox_busy = false;
static AppTimer *s_retry_timer = NULL;

static int16_t read_i16(const uint8_t *p) {
  return (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void safe_copy_str(char *dst, size_t dst_sz, const char *src) {
  if (!dst || dst_sz == 0) return;
  if (!src) {
    dst[0] = '\0';
    return;
  }
  strncpy(dst, src, dst_sz - 1);
  dst[dst_sz - 1] = '\0';
}

static void safe_copy_bytes(char *dst, size_t dst_sz, const uint8_t *src, size_t len) {
  if (!dst || dst_sz == 0) return;
  size_t n = (len < dst_sz - 1) ? len : (dst_sz - 1);
  if (n > 0) memcpy(dst, src, n);
  dst[n] = '\0';
}

static int32_t get_int(DictionaryIterator *iter, uint32_t key, int32_t def) {
  Tuple *t = dict_find(iter, key);
  if (!t) return def;
  if (t->type == TUPLE_INT) {
    if (t->length == 4) return t->value->int32;
    if (t->length == 2) return t->value->int16;
    if (t->length == 1) return t->value->int8;
  } else if (t->type == TUPLE_UINT) {
    if (t->length == 4) return (int32_t)t->value->uint32;
    if (t->length == 2) return (int32_t)t->value->uint16;
    if (t->length == 1) return (int32_t)t->value->uint8;
  }
  return def;
}

static const char *get_str(DictionaryIterator *iter, uint32_t key) {
  Tuple *t = dict_find(iter, key);
  if (!t || t->type != TUPLE_CSTRING) return NULL;
  return t->value->cstring;
}

static void notify_ui(uint32_t flags) {
  if (s_update_cb && flags != UPDATE_NONE) {
    s_update_cb(flags);
  }
}

static void dispatch_next(void);

static void retry_timer_cb(void *ctx) {
  s_retry_timer = NULL;
  dispatch_next();
}

static void dispatch_next(void) {
  if (s_outbox_busy || s_q_count == 0) return;

  OutboxMsg *msg = &s_queue[s_q_head];
  DictionaryIterator *out = NULL;
  AppMessageResult res = app_message_outbox_begin(&out);
  if (res != APP_MSG_OK || !out) {
    if (!s_retry_timer) {
      s_retry_timer = app_timer_register(150, retry_timer_cb, NULL);
    }
    return;
  }

  dict_write_int32(out, MESSAGE_KEY_Cmd, msg->cmd);
  if (msg->index != 0 || msg->cmd == CMD_GET_STOP_DETAIL ||
      msg->cmd == CMD_GET_DIRECTIONS || msg->cmd == CMD_SAVE_DESTINATION) {
    dict_write_int32(out, MESSAGE_KEY_Index, msg->index);
  }
  if (msg->meta_a != 0 || msg->cmd == CMD_GET_DIRECTIONS || msg->cmd == CMD_SAVE_STOP) {
    dict_write_int32(out, MESSAGE_KEY_MetaA, msg->meta_a);
  }
  if (msg->meta_b != 0 || msg->cmd == CMD_SAVE_STOP) {
    dict_write_int32(out, MESSAGE_KEY_MetaB, msg->meta_b);
  }
  if (msg->lat_e5 != 0 || msg->lon_e5 != 0) {
    dict_write_int32(out, MESSAGE_KEY_LatE5, msg->lat_e5);
    dict_write_int32(out, MESSAGE_KEY_LonE5, msg->lon_e5);
  }
  if (msg->radius_m != 0) {
    dict_write_int32(out, MESSAGE_KEY_RadiusM, msg->radius_m);
  }
  if (msg->title[0] != '\0') {
    dict_write_cstring(out, MESSAGE_KEY_Title, msg->title);
  }
  if (msg->subtitle[0] != '\0') {
    dict_write_cstring(out, MESSAGE_KEY_Subtitle, msg->subtitle);
  }
  dict_write_end(out);

  s_outbox_busy = true;
  res = app_message_outbox_send();
  if (res != APP_MSG_OK) {
    s_outbox_busy = false;
    if (!s_retry_timer) {
      s_retry_timer = app_timer_register(200, retry_timer_cb, NULL);
    }
  }
}

static void enqueue_msg(const OutboxMsg *msg) {
  // Replace duplicate pending command of same type (except save) to prevent stale backlog
  if (msg->cmd == CMD_FETCH_MAP_REGION || msg->cmd == CMD_REFRESH_VEHICLES ||
      msg->cmd == CMD_INIT_SYNC || msg->cmd == CMD_REFRESH_SAVED_STOPS) {
    for (uint8_t i = 0; i < s_q_count; i++) {
      uint8_t pos = (uint8_t)((s_q_head + i) % OUTBOX_QUEUE_SIZE);
      // Skip slot 0 if currently in flight
      if (i == 0 && s_outbox_busy) continue;
      if (s_queue[pos].cmd == msg->cmd) {
        s_queue[pos] = *msg;
        return;
      }
    }
  }

  if (s_q_count >= OUTBOX_QUEUE_SIZE) {
    // Drop oldest non-inflight entry if full
    return;
  }
  s_queue[s_q_tail] = *msg;
  s_q_tail = (uint8_t)((s_q_tail + 1) % OUTBOX_QUEUE_SIZE);
  s_q_count++;
  dispatch_next();
}

static void outbox_sent_cb(DictionaryIterator *iter, void *context) {
  s_outbox_busy = false;
  if (s_q_count > 0) {
    s_q_head = (uint8_t)((s_q_head + 1) % OUTBOX_QUEUE_SIZE);
    s_q_count--;
  }
  dispatch_next();
}

static void outbox_failed_cb(DictionaryIterator *iter, AppMessageResult reason, void *context) {
  s_outbox_busy = false;
  if (s_q_count > 0) {
    if (s_queue[s_q_head].retries < 1) {
      s_queue[s_q_head].retries++;
      if (!s_retry_timer) {
        s_retry_timer = app_timer_register(350, retry_timer_cb, NULL);
      }
      return;
    }
    s_q_head = (uint8_t)((s_q_head + 1) % OUTBOX_QUEUE_SIZE);
    s_q_count--;
  }
  dispatch_next();
}

static void handle_map_stops_blob(DictionaryIterator *iter, AppState *st) {
  Tuple *blob = dict_find(iter, MESSAGE_KEY_Blob);
  if (!blob || blob->length < 1) return;
  int32_t seq = get_int(iter, MESSAGE_KEY_Seq, 0);
  int32_t orig_lat = get_int(iter, MESSAGE_KEY_LatE5, st->stops_origin_lat_e5);
  int32_t orig_lon = get_int(iter, MESSAGE_KEY_LonE5, st->stops_origin_lon_e5);

  if (seq == 0) {
    st->map_stop_count = 0;
    st->stops_origin_lat_e5 = orig_lat;
    st->stops_origin_lon_e5 = orig_lon;
    st->map_origin_lat_e5 = orig_lat;
    st->map_origin_lon_e5 = orig_lon;
  }

  const uint8_t *p = blob->value->data;
  size_t len = blob->length;
  uint8_t count = p[0];
  size_t off = 1;

  for (uint8_t i = 0; i < count && st->map_stop_count < MAX_MAP_STOPS; i++) {
    if (off + 8 > len) break;
    MapStop *ms = &st->map_stops[st->map_stop_count];
    ms->dx_m = read_i16(p + off);
    ms->dy_m = read_i16(p + off + 2);
    ms->mode = p[off + 4];
    ms->eta_min = p[off + 5];
    ms->nearby_idx = (int8_t)p[off + 6];
    uint8_t nlen = p[off + 7];
    off += 8;
    if (off + nlen > len) break;
    safe_copy_bytes(ms->name, sizeof(ms->name), p + off, nlen);
    off += nlen;
    st->map_stop_count++;
  }
}

static void handle_vehicles_blob(DictionaryIterator *iter, AppState *st) {
  Tuple *blob = dict_find(iter, MESSAGE_KEY_Blob);
  if (!blob || blob->length < 1) return;
  int32_t seq = get_int(iter, MESSAGE_KEY_Seq, 0);
  int32_t orig_lat = get_int(iter, MESSAGE_KEY_LatE5, st->veh_origin_lat_e5);
  int32_t orig_lon = get_int(iter, MESSAGE_KEY_LonE5, st->veh_origin_lon_e5);

  if (seq == 0) {
    st->map_vehicle_count = 0;
    st->veh_origin_lat_e5 = orig_lat;
    st->veh_origin_lon_e5 = orig_lon;
  }

  const uint8_t *p = blob->value->data;
  size_t len = blob->length;
  uint8_t count = p[0];
  size_t off = 1;

  for (uint8_t i = 0; i < count && st->map_vehicle_count < MAX_MAP_VEHICLES; i++) {
    if (off + 9 > len) break;
    MapVehicle *mv = &st->map_vehicles[st->map_vehicle_count];
    mv->dx_m = read_i16(p + off);
    mv->dy_m = read_i16(p + off + 2);
    mv->mode = p[off + 4];
    mv->heading_deg2 = p[off + 5];
    mv->delay_min = (int8_t)p[off + 6];
    mv->is_live = (p[off + 7] & 1) != 0;
    uint8_t rlen = p[off + 8];
    off += 9;
    if (off + rlen + 1 > len) break;
    safe_copy_bytes(mv->route, sizeof(mv->route), p + off, rlen);
    off += rlen;
    uint8_t dlen = p[off++];
    if (off + dlen > len) break;
    safe_copy_bytes(mv->dest, sizeof(mv->dest), p + off, dlen);
    off += dlen;
    st->map_vehicle_count++;
  }
}

static void handle_roads_blob(DictionaryIterator *iter, AppState *st) {
  Tuple *blob = dict_find(iter, MESSAGE_KEY_Blob);
  if (!blob || blob->length < 1) return;
  int32_t seq = get_int(iter, MESSAGE_KEY_Seq, 0);
  int32_t orig_lat = get_int(iter, MESSAGE_KEY_LatE5, st->roads_origin_lat_e5);
  int32_t orig_lon = get_int(iter, MESSAGE_KEY_LonE5, st->roads_origin_lon_e5);

  if (seq == 0) {
    st->road_poly_count = 0;
    st->road_vert_count = 0;
    st->roads_origin_lat_e5 = orig_lat;
    st->roads_origin_lon_e5 = orig_lon;
    st->roads_radius_m = (uint16_t)get_int(iter, MESSAGE_KEY_RadiusM, 710);
    st->map_origin_lat_e5 = orig_lat;
    st->map_origin_lon_e5 = orig_lon;
  } else if (orig_lat != st->roads_origin_lat_e5 || orig_lon != st->roads_origin_lon_e5) {
    return;
  }

  const uint8_t *p = blob->value->data;
  size_t len = blob->length;
  uint8_t poly_count = p[0];
  size_t off = 1;

  for (uint8_t i = 0; i < poly_count && st->road_poly_count < MAX_ROAD_POLYS; i++) {
    if (off + 2 > len) break;
    uint8_t kind = p[off];
    uint8_t pt_count = p[off + 1];
    off += 2;
    size_t bytes_needed = (size_t)pt_count * 4;
    if (off + bytes_needed > len) break;
    if (st->road_vert_count + pt_count > MAX_ROAD_VERTS) {
      // Skip oversized poly if vertex pool exhausted, still advance offset cleanly
      off += bytes_needed;
      continue;
    }
    RoadPoly *rp = &st->road_polys[st->road_poly_count];
    rp->kind = kind;
    rp->start_vert = st->road_vert_count;
    rp->count = pt_count;
    for (uint8_t j = 0; j < pt_count; j++) {
      RoadVertex *v = &st->road_verts[st->road_vert_count++];
      v->dx_m = read_i16(p + off);
      v->dy_m = read_i16(p + off + 2);
      off += 4;
    }
    st->road_poly_count++;
  }
}

static void handle_route_poly_blob(DictionaryIterator *iter, AppState *st) {
  Tuple *blob = dict_find(iter, MESSAGE_KEY_Blob);
  if (!blob || blob->length < 1) return;
  int32_t seq = get_int(iter, MESSAGE_KEY_Seq, 0);
  int32_t orig_lat = get_int(iter, MESSAGE_KEY_LatE5, st->directions.poly_origin_lat_e5);
  int32_t orig_lon = get_int(iter, MESSAGE_KEY_LonE5, st->directions.poly_origin_lon_e5);

  if (seq == 0) {
    st->directions.poly_count = 0;
    st->directions.poly_origin_lat_e5 = orig_lat;
    st->directions.poly_origin_lon_e5 = orig_lon;
  }

  const uint8_t *p = blob->value->data;
  size_t len = blob->length;
  uint8_t pt_count = p[0];
  size_t off = 1;

  for (uint8_t i = 0; i < pt_count && st->directions.poly_count < MAX_ROUTE_PTS; i++) {
    if (off + 4 > len) break;
    RoadVertex *v = &st->directions.poly_pts[st->directions.poly_count++];
    v->dx_m = read_i16(p + off);
    v->dy_m = read_i16(p + off + 2);
    off += 4;
  }
}

static void parse_stop_item(DictionaryIterator *iter, NearbyItem *it, const AppState *st) {
  memset(it, 0, sizeof(*it));
  safe_copy_str(it->stop_name, sizeof(it->stop_name), get_str(iter, MESSAGE_KEY_Title));
  safe_copy_str(it->headsign, sizeof(it->headsign), get_str(iter, MESSAGE_KEY_Subtitle));
  safe_copy_str(it->route, sizeof(it->route), get_str(iter, MESSAGE_KEY_Badge));

  // Extra encoded as "HH:MM|stopCode"
  const char *extra = get_str(iter, MESSAGE_KEY_Extra);
  if (extra) {
    const char *sep = strchr(extra, '|');
    if (sep) {
      size_t c_len = (size_t)(sep - extra);
      safe_copy_bytes(it->eta_clock, sizeof(it->eta_clock), (const uint8_t *)extra, c_len);
      safe_copy_str(it->stop_code, sizeof(it->stop_code), sep + 1);
    } else {
      safe_copy_str(it->eta_clock, sizeof(it->eta_clock), extra);
    }
  }

  int32_t dist_raw = get_int(iter, MESSAGE_KEY_RadiusM, 0);
  it->distance_m = (dist_raw > 0) ? (uint32_t)dist_raw : 0U;
  it->eta_mins = (int16_t)get_int(iter, MESSAGE_KEY_MetaA, ETA_UNKNOWN);
  int32_t packed_meta = get_int(iter, MESSAGE_KEY_MetaB, 0);
  // MetaB packs: mode (bits 0..3), is_live (bit 4), cancelled (bit 5)
  it->mode = (uint8_t)(packed_meta & 0x0F);
  it->is_live = ((packed_meta >> 4) & 1) != 0;
  it->cancelled = ((packed_meta >> 5) & 1) != 0;
  it->delay_min = (int8_t)get_int(iter, MESSAGE_KEY_MetaC, 0);
  it->lat_e5 = get_int(iter, MESSAGE_KEY_LatE5, st->user_lat_e5);
  it->lon_e5 = get_int(iter, MESSAGE_KEY_LonE5, st->user_lon_e5);
}

static void inbox_received_cb(DictionaryIterator *iter, void *context) {
  AppState *st = model_get();
  st->js_ready = true;
  int32_t cmd = get_int(iter, MESSAGE_KEY_Cmd, 0);
  uint32_t flags = UPDATE_NONE;

  switch (cmd) {
    case RESP_LOCATION: {
      st->user_lat_e5 = get_int(iter, MESSAGE_KEY_LatE5, st->user_lat_e5);
      st->user_lon_e5 = get_int(iter, MESSAGE_KEY_LonE5, st->user_lon_e5);
      st->gps_live = get_int(iter, MESSAGE_KEY_MetaA, 0) != 0;
      st->has_location = true;
      safe_copy_str(st->area_name, sizeof(st->area_name), get_str(iter, MESSAGE_KEY_Title));
      if (st->area_name[0] == '\0') {
        snprintf(st->area_name, sizeof(st->area_name), "Ireland");
      }
      flags |= UPDATE_LOCATION | UPDATE_MAP;
      break;
    }

    case RESP_NEARBY_BEGIN: {
      st->nearby_count = 0;
      int32_t total = get_int(iter, MESSAGE_KEY_Total, 0);
      st->nearby_loading = (total > 0);
      if (total == 0) {
        safe_copy_str(st->status_msg, sizeof(st->status_msg), "No stops found nearby");
      }
      flags |= UPDATE_NEARBY;
      break;
    }

    case RESP_NEARBY_ITEM: {
      int32_t idx = get_int(iter, MESSAGE_KEY_Index, -1);
      int32_t total = get_int(iter, MESSAGE_KEY_Total, 0);
      if (idx >= 0 && idx < MAX_NEARBY) {
        parse_stop_item(iter, &st->nearby[idx], st);
        if ((uint8_t)(idx + 1) > st->nearby_count) {
          st->nearby_count = (uint8_t)(idx + 1);
        }
        if (total > 0 && st->nearby_count >= (uint8_t)total) {
          st->nearby_loading = false;
        }
        flags |= UPDATE_NEARBY;
      }
      break;
    }

    case RESP_SAVED_STOP_BEGIN: {
      int32_t total = get_int(iter, MESSAGE_KEY_Total, 0);
      if (total <= 0) {
        st->saved_stop_count = 0;
        model_save_saved_stops();
        flags |= UPDATE_SAVED_STOPS;
      } else if (total < (int32_t)st->saved_stop_count) {
        st->saved_stop_count = (uint8_t)total;
        flags |= UPDATE_SAVED_STOPS;
      }
      break;
    }

    case RESP_SAVED_STOP_ITEM: {
      int32_t idx = get_int(iter, MESSAGE_KEY_Index, -1);
      int32_t total = get_int(iter, MESSAGE_KEY_Total, 0);
      if (idx >= 0 && idx < MAX_SAVED_STOPS) {
        parse_stop_item(iter, &st->saved_stops[idx], st);
        if ((uint8_t)(idx + 1) > st->saved_stop_count) {
          st->saved_stop_count = (uint8_t)(idx + 1);
        }
        if (total > 0 && (idx + 1) >= total) {
          st->saved_stop_count = (uint8_t)(total < MAX_SAVED_STOPS ? total : MAX_SAVED_STOPS);
          model_save_saved_stops();
        }
        flags |= UPDATE_SAVED_STOPS;
      }
      break;
    }

    case RESP_DEST_BEGIN: {
      st->dest_count = 0;
      int32_t total = get_int(iter, MESSAGE_KEY_Total, 0);
      if (total == 0) {
        model_save_destinations();
      }
      flags |= UPDATE_DESTINATIONS;
      break;
    }

    case RESP_DEST_ITEM: {
      int32_t idx = get_int(iter, MESSAGE_KEY_Index, -1);
      int32_t total = get_int(iter, MESSAGE_KEY_Total, 0);
      if (idx >= 0 && idx < MAX_DESTINATIONS) {
        SavedDest *d = &st->dests[idx];
        memset(d, 0, sizeof(*d));
        safe_copy_str(d->name, sizeof(d->name), get_str(iter, MESSAGE_KEY_Title));
        safe_copy_str(d->subtitle, sizeof(d->subtitle), get_str(iter, MESSAGE_KEY_Subtitle));
        d->category = (uint8_t)get_int(iter, MESSAGE_KEY_MetaA, CAT_PIN);
        d->dist_100m = (uint16_t)get_int(iter, MESSAGE_KEY_RadiusM, 0);
        d->lat_e5 = get_int(iter, MESSAGE_KEY_LatE5, st->user_lat_e5);
        d->lon_e5 = get_int(iter, MESSAGE_KEY_LonE5, st->user_lon_e5);
        if ((uint8_t)(idx + 1) > st->dest_count) {
          st->dest_count = (uint8_t)(idx + 1);
        }
        if (total > 0 && st->dest_count >= (uint8_t)total) {
          model_save_destinations();
        }
        flags |= UPDATE_DESTINATIONS;
      }
      break;
    }

    case RESP_MAP_STOPS_BLOB:
      handle_map_stops_blob(iter, st);
      flags |= UPDATE_MAP;
      break;

    case RESP_VEHICLES_BLOB:
      handle_vehicles_blob(iter, st);
      flags |= UPDATE_MAP;
      break;

    case RESP_ROADS_BLOB:
      handle_roads_blob(iter, st);
      flags |= UPDATE_MAP;
      break;

    case RESP_DETAIL_HEADER: {
      st->detail.loading = false;
      st->detail.count = 0;
      safe_copy_str(st->detail.stop_name, sizeof(st->detail.stop_name),
                    get_str(iter, MESSAGE_KEY_Title));
      safe_copy_str(st->detail.subtitle, sizeof(st->detail.subtitle),
                    get_str(iter, MESSAGE_KEY_Subtitle));
      st->detail.mode = (uint8_t)get_int(iter, MESSAGE_KEY_MetaA, MODE_BUS);
      st->detail.walk_min = (uint16_t)get_int(iter, MESSAGE_KEY_MetaB, st->detail.walk_min);
      st->detail.is_saved = (get_int(iter, MESSAGE_KEY_MetaC, 0) != 0);
      st->detail.expected_count = (uint8_t)get_int(iter, MESSAGE_KEY_Total, 0);
      st->detail.lat_e5 = get_int(iter, MESSAGE_KEY_LatE5, st->user_lat_e5);
      st->detail.lon_e5 = get_int(iter, MESSAGE_KEY_LonE5, st->user_lon_e5);
      flags |= UPDATE_DETAIL;
      break;
    }

    case RESP_DETAIL_ITEM: {
      int32_t idx = get_int(iter, MESSAGE_KEY_Index, -1);
      if (idx >= 0 && idx < MAX_DETAIL_ITEMS) {
        StopDetailItem *it = &st->detail.items[idx];
        memset(it, 0, sizeof(*it));
        safe_copy_str(it->route, sizeof(it->route), get_str(iter, MESSAGE_KEY_Badge));
        safe_copy_str(it->headsign, sizeof(it->headsign), get_str(iter, MESSAGE_KEY_Title));
        safe_copy_str(it->origin, sizeof(it->origin), get_str(iter, MESSAGE_KEY_Subtitle));
        safe_copy_str(it->clock_str, sizeof(it->clock_str), get_str(iter, MESSAGE_KEY_Extra));
        it->eta_mins = (int16_t)get_int(iter, MESSAGE_KEY_MetaA, ETA_UNKNOWN);
        int32_t packed_meta = get_int(iter, MESSAGE_KEY_MetaB, 0);
        it->mode = (uint8_t)(packed_meta & 0x0F);
        it->is_live = ((packed_meta >> 4) & 1) != 0;
        it->cancelled = ((packed_meta >> 5) & 1) != 0;
        it->delay_min = (int8_t)get_int(iter, MESSAGE_KEY_MetaC, 0);
        if ((uint8_t)(idx + 1) > st->detail.count) {
          st->detail.count = (uint8_t)(idx + 1);
        }
        st->detail.loading = false;
        flags |= UPDATE_DETAIL;
      }
      break;
    }

    case RESP_DIR_HEADER: {
      st->directions.loading = false;
      st->directions.leg_count = 0;
      st->directions.depart_time[0] = '\0';
      st->directions.arrive_time[0] = '\0';
      safe_copy_str(st->directions.dest_name, sizeof(st->directions.dest_name),
                    get_str(iter, MESSAGE_KEY_Title));
      safe_copy_str(st->directions.time_range, sizeof(st->directions.time_range),
                    get_str(iter, MESSAGE_KEY_Subtitle));
      const char *extra = get_str(iter, MESSAGE_KEY_Extra);
      if (extra) {
        const char *sep = strchr(extra, '|');
        if (sep) {
          size_t dlen = (size_t)(sep - extra);
          safe_copy_bytes(st->directions.depart_time, sizeof(st->directions.depart_time),
                          (const uint8_t *)extra, dlen);
          safe_copy_str(st->directions.arrive_time, sizeof(st->directions.arrive_time), sep + 1);
        } else {
          safe_copy_str(st->directions.depart_time, sizeof(st->directions.depart_time), extra);
        }
      }
      if (!st->directions.depart_time[0] || !st->directions.arrive_time[0]) {
        const char *dash = strstr(st->directions.time_range, " - ");
        if (dash) {
          if (!st->directions.depart_time[0]) {
            safe_copy_bytes(st->directions.depart_time, sizeof(st->directions.depart_time),
                            (const uint8_t *)st->directions.time_range,
                            (size_t)(dash - st->directions.time_range));
          }
          if (!st->directions.arrive_time[0]) {
            safe_copy_str(st->directions.arrive_time, sizeof(st->directions.arrive_time), dash + 3);
          }
        }
      }
      st->directions.total_min = (uint16_t)get_int(iter, MESSAGE_KEY_RadiusM, 0);
      st->directions.itin_idx = (uint8_t)get_int(iter, MESSAGE_KEY_Index, 0);
      st->directions.itin_total = (uint8_t)get_int(iter, MESSAGE_KEY_Total, 1);
      st->directions.transfers = (uint8_t)get_int(iter, MESSAGE_KEY_MetaA, 0);
      st->directions.is_live = get_int(iter, MESSAGE_KEY_MetaB, 0) != 0;
      flags |= UPDATE_DIRECTIONS;
      break;
    }

    case RESP_DIR_LEG: {
      int32_t idx = get_int(iter, MESSAGE_KEY_Index, -1);
      if (idx >= 0 && idx < MAX_DIR_LEGS) {
        DirLeg *leg = &st->directions.legs[idx];
        memset(leg, 0, sizeof(*leg));
        safe_copy_str(leg->badge, sizeof(leg->badge), get_str(iter, MESSAGE_KEY_Badge));
        safe_copy_str(leg->title, sizeof(leg->title), get_str(iter, MESSAGE_KEY_Title));
        safe_copy_str(leg->subtitle, sizeof(leg->subtitle), get_str(iter, MESSAGE_KEY_Subtitle));
        safe_copy_str(leg->stop_name, sizeof(leg->stop_name), get_str(iter, MESSAGE_KEY_Extra));
        leg->stop_lat_e5 = get_int(iter, MESSAGE_KEY_LatE5, 0);
        leg->stop_lon_e5 = get_int(iter, MESSAGE_KEY_LonE5, 0);
        leg->duration_min = (uint16_t)get_int(iter, MESSAGE_KEY_MetaA, 0);
        leg->distance_m = (uint16_t)get_int(iter, MESSAGE_KEY_RadiusM, 0);
        int32_t packed_meta = get_int(iter, MESSAGE_KEY_MetaB, 0);
        leg->mode = (uint8_t)(packed_meta & 0x0F);
        leg->is_live = ((packed_meta >> 4) & 1) != 0;
        int32_t packed_poly = get_int(iter, MESSAGE_KEY_MetaC, 0);
        leg->poly_start = (uint8_t)(packed_poly & 0xFF);
        leg->poly_count = (uint8_t)((packed_poly >> 8) & 0xFF);
        if ((uint8_t)(idx + 1) > st->directions.leg_count) {
          st->directions.leg_count = (uint8_t)(idx + 1);
        }
        st->directions.loading = false;
        flags |= UPDATE_DIRECTIONS;
      }
      break;
    }

    case RESP_ROUTE_POLY:
      handle_route_poly_blob(iter, st);
      flags |= UPDATE_DIRECTIONS | UPDATE_MAP;
      break;

    case RESP_STATUS: {
      safe_copy_str(st->status_msg, sizeof(st->status_msg), get_str(iter, MESSAGE_KEY_Title));
      int32_t code = get_int(iter, MESSAGE_KEY_Status, 0);
      if (code != 0) {
        st->nearby_loading = false;
        st->detail.loading = false;
        st->directions.loading = false;
        flags |= UPDATE_NEARBY | UPDATE_DETAIL | UPDATE_DIRECTIONS;
      }
      flags |= UPDATE_STATUS;
      break;
    }

    default:
      break;
  }

  notify_ui(flags);
}

static void inbox_dropped_cb(AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "Inbox dropped: %d", (int)reason);
}

void comms_init(void) {
  app_message_register_inbox_received(inbox_received_cb);
  app_message_register_inbox_dropped(inbox_dropped_cb);
  app_message_register_outbox_sent(outbox_sent_cb);
  app_message_register_outbox_failed(outbox_failed_cb);

#ifdef PBL_PLATFORM_EMERY
  app_message_open(2048, 512);
#else
  app_message_open(1536, 256);
#endif
}

void comms_deinit(void) {
  if (s_retry_timer) {
    app_timer_cancel(s_retry_timer);
    s_retry_timer = NULL;
  }
  s_update_cb = NULL;
  app_message_deregister_callbacks();
}

void comms_set_update_callback(CommsUpdateCallback cb) {
  s_update_cb = cb;
}

void comms_request_init_sync(uint16_t map_radius_m) {
  AppState *st = model_get();
  st->nearby_loading = true;
  OutboxMsg msg = {0};
  msg.cmd = CMD_INIT_SYNC;
  msg.radius_m = map_radius_m;
  enqueue_msg(&msg);
}

void comms_request_map_region(int32_t lat_e5, int32_t lon_e5, uint16_t radius_m) {
  OutboxMsg msg = {0};
  msg.cmd = CMD_FETCH_MAP_REGION;
  msg.lat_e5 = lat_e5;
  msg.lon_e5 = lon_e5;
  msg.radius_m = radius_m;
  enqueue_msg(&msg);
}

void comms_request_refresh_vehicles(int32_t lat_e5, int32_t lon_e5, uint16_t radius_m) {
  OutboxMsg msg = {0};
  msg.cmd = CMD_REFRESH_VEHICLES;
  msg.lat_e5 = lat_e5;
  msg.lon_e5 = lon_e5;
  msg.radius_m = radius_m;
  enqueue_msg(&msg);
}

static uint16_t isqrt32_c(uint32_t n) {
  uint32_t x = n;
  uint32_t y = (x + 1) >> 1;
  while (y < x) {
    x = y;
    y = (x + n / x) >> 1;
  }
  return (uint16_t)x;
}

void comms_request_stop_detail(int16_t nearby_idx, const char *stop_name,
                               int32_t lat_e5, int32_t lon_e5) {
  AppState *st = model_get();
  st->detail.loading = true;
  st->detail.count = 0;
  st->detail.expected_count = 0;
  st->detail.nearby_idx = nearby_idx;
  safe_copy_str(st->detail.stop_name, sizeof(st->detail.stop_name), stop_name ? stop_name : "Stop");
  st->detail.lat_e5 = lat_e5;
  st->detail.lon_e5 = lon_e5;
  st->detail.is_saved = model_is_stop_saved(stop_name, lat_e5, lon_e5);

  int16_t dx_m = 0, dy_m = 0;
  model_latlon_to_meters(lat_e5, lon_e5, st->user_lat_e5, st->user_lon_e5, &dx_m, &dy_m);
  uint16_t dist_m = isqrt32_c((uint32_t)((int32_t)dx_m * dx_m + (int32_t)dy_m * dy_m));
  uint16_t walk_m = (uint16_t)((dist_m + 39) / 78);
  st->detail.walk_min = (walk_m < 1) ? 1 : walk_m;

  OutboxMsg msg = {0};
  msg.cmd = CMD_GET_STOP_DETAIL;
  msg.index = nearby_idx;
  msg.lat_e5 = lat_e5;
  msg.lon_e5 = lon_e5;
  safe_copy_str(msg.title, sizeof(msg.title), stop_name ? stop_name : "");
  enqueue_msg(&msg);
}

void comms_request_directions(int16_t dest_idx, int16_t itin_idx) {
  AppState *st = model_get();
  st->directions.loading = true;
  st->directions.leg_count = 0;
  st->directions.poly_count = 0;
  if (dest_idx >= 0 && dest_idx < st->dest_count) {
    safe_copy_str(st->directions.dest_name, sizeof(st->directions.dest_name),
                  st->dests[dest_idx].name);
  }

  OutboxMsg msg = {0};
  msg.cmd = CMD_GET_DIRECTIONS;
  msg.index = dest_idx;
  msg.meta_a = itin_idx;
  if (dest_idx >= 0 && dest_idx < st->dest_count) {
    msg.lat_e5 = st->dests[dest_idx].lat_e5;
    msg.lon_e5 = st->dests[dest_idx].lon_e5;
    safe_copy_str(msg.title, sizeof(msg.title), st->dests[dest_idx].name);
  }
  enqueue_msg(&msg);
}

void comms_request_save_dest(bool is_current_loc, const char *name,
                             const char *subtitle, int32_t lat_e5, int32_t lon_e5) {
  OutboxMsg msg = {0};
  msg.cmd = CMD_SAVE_DESTINATION;
  msg.index = is_current_loc ? 1 : 0;
  msg.lat_e5 = lat_e5;
  msg.lon_e5 = lon_e5;
  safe_copy_str(msg.title, sizeof(msg.title), name ? name : "");
  safe_copy_str(msg.subtitle, sizeof(msg.subtitle), subtitle ? subtitle : "");
  enqueue_msg(&msg);
}

void comms_request_save_stop(bool save, const char *stop_name, uint8_t mode,
                             int32_t lat_e5, int32_t lon_e5) {
  OutboxMsg msg = {0};
  msg.cmd = CMD_SAVE_STOP;
  msg.meta_a = save ? 1 : 0;
  msg.meta_b = (int16_t)mode;
  msg.lat_e5 = lat_e5;
  msg.lon_e5 = lon_e5;
  safe_copy_str(msg.title, sizeof(msg.title), stop_name ? stop_name : "");
  enqueue_msg(&msg);
}

void comms_request_refresh_saved_stops(void) {
  OutboxMsg msg = {0};
  msg.cmd = CMD_REFRESH_SAVED_STOPS;
  enqueue_msg(&msg);
}
