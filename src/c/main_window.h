#pragma once

#include <pebble.h>

void main_window_init(void);
void main_window_deinit(void);
void main_window_on_data(uint32_t flags);
void main_window_on_tick(void);
void main_window_refresh(void);
