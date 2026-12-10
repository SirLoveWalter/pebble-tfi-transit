#pragma once

#include <pebble.h>

void detail_window_push(void);
void detail_window_on_data(uint32_t flags);
bool detail_window_refresh_if_top(void);
