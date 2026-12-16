#include "bsp/board_api.h"
#include "tusb.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// The descriptors use one top-level collection per interface, with no report IDs.
enum { MOUSE = 0, KEYBOARD = 1, NO_ID = 0, QUEUE_SIZE = 32, TIMEOUT_MS = 250 };

typedef struct {
  uint8_t frames[QUEUE_SIZE][7];
  unsigned head, count;
  bool release;
} report_queue_t;

static report_queue_t mouse, keyboard;
static uint8_t buttons, modifier, keys[6];
static uint8_t buf[12];
static unsigned pos, expected;
static uint32_t last_ms;
static bool active;

static void release_all(void) {
  // Discard stale input immediately. Retry each neutral report independently
  // until its endpoint accepts it, even after the session is inactive.
  active = false;
  pos = expected = 0;
  buttons = modifier = 0;
  memset(keys, 0, sizeof(keys));
  mouse.head = mouse.count = keyboard.head = keyboard.count = 0;
  mouse.release = keyboard.release = true;
}

static void enqueue(report_queue_t *queue, const uint8_t *data, size_t length) {
  if (queue->count == QUEUE_SIZE) {
    // Drop a stalled backlog rather than playing delayed inputs after recovery.
    release_all();
    return;
  }
  memcpy(queue->frames[(queue->head + queue->count) % QUEUE_SIZE], data, length);
  ++queue->count;
}

static void flush_report(report_queue_t *queue, uint8_t instance) {
  if ((!queue->count && !queue->release) || !tud_hid_n_ready(instance)) return;
  static const uint8_t neutral[7] = {0};
  const uint8_t *data = queue->release ? neutral : queue->frames[queue->head];
  if (instance == MOUSE) {
    if (!tud_hid_n_mouse_report(MOUSE, NO_ID, data[3], (int8_t)data[0],
                                 (int8_t)data[1], (int8_t)data[2], 0)) return;
    buttons = data[3];
  } else {
    if (!tud_hid_n_keyboard_report(KEYBOARD, NO_ID, data[0], data+1)) return;
    modifier = data[0];
    memcpy(keys, data+1, sizeof(keys));
  }
  if (queue->release) {
    queue->release = false;
  } else {
    queue->head = (queue->head + 1) % QUEUE_SIZE;
    --queue->count;
  }
}

// CDC frame: 0xA5, type, len, payload, XOR(type,len,payload).
static void receive_byte(uint8_t byte) {
  if (!pos && byte != 0xA5) return;
  buf[pos++] = byte;
  if (pos == 3) {
    if ((buf[1] == 1 && buf[2] == 4) || (buf[1] == 2 && buf[2] == 7) ||
        (buf[1] == 3 && buf[2] == 0)) {
      expected = 4 + buf[2];
    } else {
      pos = expected = 0;
    }
  }
  if (!pos || pos != expected) return;
  uint8_t checksum = 0;
  for (unsigned i=1; i<expected; ++i) checksum ^= buf[i];
  pos = expected = 0;
  if (checksum || (buf[1] == 1 && buf[6] > 31)) return;
  if (buf[1] == 3) {
    release_all();
    return;
  }
  last_ms = board_millis();
  active = true;
  enqueue(buf[1] == 1 ? &mouse : &keyboard, buf+3, buf[2]);
}

static void poll_input(void) {
  if (active && (uint32_t)(board_millis() - last_ms) >= TIMEOUT_MS) release_all();
  // Bound each pass so a stream of bad frames cannot starve the watchdog.
  for (unsigned i=0; i<64 && tud_cdc_available(); ++i) {
    int32_t byte = tud_cdc_read_char();
    if (byte < 0) break;
    receive_byte((uint8_t)byte);
  }
  flush_report(&mouse, MOUSE);
  flush_report(&keyboard, KEYBOARD);
}

void tud_umount_cb(void) { release_all(); }
void tud_suspend_cb(bool remote_wakeup_en) { (void)remote_wakeup_en; release_all(); }
void tud_cdc_line_state_cb(uint8_t instance, bool dtr, bool rts) {
  (void)rts;
  if (instance == 0 && !dtr) {
    tud_cdc_read_flush();
    release_all();
  }
}

void tud_hid_report_failed_cb(uint8_t instance, hid_report_type_t type,
                              const uint8_t *report, uint16_t transferred) {
  (void)instance;
  (void)report;
  (void)transferred;
  if (type == HID_REPORT_TYPE_INPUT) release_all();
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t type,
                               uint8_t *out, uint16_t capacity) {
  if (report_id != NO_ID || type != HID_REPORT_TYPE_INPUT || instance > KEYBOARD) return 0;
  // Relative movement is sent only once, never repeated by a control request.
  uint8_t data[8] = {0};
  uint16_t length = instance == MOUSE ? 5 : 8;
  data[0] = instance == MOUSE ? buttons : modifier;
  if (instance == KEYBOARD) memcpy(data+2, keys, sizeof(keys));
  if (length > capacity) length = capacity;
  memcpy(out, data, length);
  return length;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t type,
                           const uint8_t *data, uint16_t size) {
  // There are no keyboard status LEDs on this board.
  (void)instance;
  (void)report_id;
  (void)type;
  (void)data;
  (void)size;
}

int main(void) {
  board_init();
  tusb_init();
  while (true) {
    tud_task();
    poll_input();
  }
}
