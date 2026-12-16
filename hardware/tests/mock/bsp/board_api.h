#pragma once
#include <stdint.h>
static void board_init(void) {}
static uint32_t clock_ms;
static uint32_t board_millis(void) { return clock_ms; }
