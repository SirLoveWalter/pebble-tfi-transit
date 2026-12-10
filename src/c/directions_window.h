#pragma once

#include <pebble.h>

void directions_window_push(int16_t dest_idx);
void directions_window_on_data(uint32_t flags);
void directions_window_on_tick(void);
bool directions_window_refresh_if_top(void);
