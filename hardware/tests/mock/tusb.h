#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef enum { HID_REPORT_TYPE_INPUT = 1, HID_REPORT_TYPE_OUTPUT } hid_report_type_t;
static void tusb_init(void) {}
static void tud_task(void) {}
static uint32_t tud_cdc_available(void) { return 0; }
static int32_t tud_cdc_read_char(void) { return -1; }
static void tud_cdc_read_flush(void) {}
static bool tud_hid_n_ready(uint8_t instance);
static bool tud_hid_n_mouse_report(uint8_t instance, uint8_t id, uint8_t buttons,
                                  int8_t x, int8_t y, int8_t wheel, int8_t pan);
static bool tud_hid_n_keyboard_report(uint8_t instance, uint8_t id, uint8_t modifier,
                                     const uint8_t keys[6]);
