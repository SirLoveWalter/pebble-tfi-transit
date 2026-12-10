#include <pebble.h>
#include "model.h"
#include "comms.h"
#include "main_window.h"
#include "detail_window.h"
#include "directions_window.h"

#define SHAKE_MIN_INTERVAL_MS 180
#define SHAKE_MAX_WINDOW_MS   2000
#define SHAKE_COOLDOWN_MS     1800

static int64_t s_last_tap_ms = 0;
static int64_t s_shake_cooldown_until = 0;

static int64_t now_ms(void) {
  time_t s = 0;
  uint16_t ms = 0;
  time_ms(&s, &ms);
  return (int64_t)s * 1000 + ms;
}

static void on_accel_tap(AccelAxisType axis, int32_t direction) {
  int64_t now = now_ms();
  if (now < s_shake_cooldown_until) return;

  if (s_last_tap_ms > 0) {
    int64_t dt = now - s_last_tap_ms;
    if (dt < SHAKE_MIN_INTERVAL_MS) {
      return;
    }
    if (dt <= SHAKE_MAX_WINDOW_MS) {
      s_last_tap_ms = 0;
      s_shake_cooldown_until = now + SHAKE_COOLDOWN_MS;
      APP_LOG(APP_LOG_LEVEL_INFO, "Double-shake refresh triggered");
      if (!detail_window_refresh_if_top() && !directions_window_refresh_if_top()) {
        main_window_refresh();
      }
      return;
    }
  }
  s_last_tap_ms = now;
}

static void on_minute_tick(struct tm *tick_time, TimeUnits units_changed) {
  main_window_on_tick();
  directions_window_on_tick();
}

static void on_comms_update(uint32_t flags) {
  main_window_on_data(flags);
  detail_window_on_data(flags);
  directions_window_on_data(flags);
}

static void init(void) {
  model_init();
  comms_init();
  comms_set_update_callback(on_comms_update);
  tick_timer_service_subscribe(MINUTE_UNIT, on_minute_tick);
  accel_tap_service_subscribe(on_accel_tap);
  main_window_init();
}

static void deinit(void) {
  accel_tap_service_unsubscribe();
  tick_timer_service_unsubscribe();
  main_window_deinit();
  comms_deinit();
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}
