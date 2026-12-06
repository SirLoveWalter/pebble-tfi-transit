#include <pebble.h>
#include "model.h"
#include "comms.h"
#include "main_window.h"
#include "detail_window.h"
#include "directions_window.h"

static void on_comms_update(uint32_t flags) {
  main_window_on_data(flags);
  detail_window_on_data(flags);
  directions_window_on_data(flags);
}

static void init(void) {
  model_init();
  comms_init();
  comms_set_update_callback(on_comms_update);
  main_window_init();
}

static void deinit(void) {
  main_window_deinit();
  comms_deinit();
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}
