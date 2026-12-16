// Build with -Ihardware/tests/mock. This uses the production firmware loop with no USB device.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#define main firmware_main
#include "../rp2040/main.c"
#undef main

static bool ready[] = {true, true}, accept[] = {true, true};
static unsigned sent[2];
static uint8_t held_button, held_key;
static int distance;

static bool tud_hid_n_ready(uint8_t instance) {
  assert(instance < 2);
  return ready[instance];
}
static bool tud_hid_n_mouse_report(uint8_t instance, uint8_t id, uint8_t mask,
                                   int8_t x, int8_t y, int8_t wheel, int8_t pan) {
  assert(!instance && !id && !y && !wheel && !pan);
  if (!accept[instance]) return false;
  ++sent[instance];
  held_button = mask;
  distance += x;
  return true;
}
static bool tud_hid_n_keyboard_report(uint8_t instance, uint8_t id, uint8_t mods,
                                      const uint8_t usages[6]) {
  assert(instance == 1 && !id && !mods);
  if (!accept[instance]) return false;
  ++sent[instance];
  held_key = usages[0];
  return true;
}

static void feed(const uint8_t *packet, unsigned n) {
  for (unsigned i=0; i<n; ++i) receive_byte(packet[i]);
}

int main(void) {
  const uint8_t click[] = {0xa5,1,4,3,0,0,1,1^4^3^1};
  const uint8_t press[] = {0xa5,2,7,0,26,0,0,0,0,0,0x2 ^ 7 ^ 26};
  const uint8_t stop[] = {0xa5,3,0,3};
  feed(click, sizeof(click));
  feed(press, sizeof(press));
  poll_input();
  assert(held_button == 1 && held_key == 26 && distance == 3);
  uint8_t report[8];
  assert(tud_hid_get_report_cb(0,0,HID_REPORT_TYPE_INPUT,report,8)==5);
  assert(report[0] == 1 && !report[1]);
  assert(tud_hid_get_report_cb(1,0,HID_REPORT_TYPE_INPUT,report,8)==8);
  assert(report[2] == 26);

  // The endpoint may be busy or reject a transfer even after reporting ready.
  ready[0] = false;
  accept[1] = false;
  clock_ms = 250;
  poll_input();
  assert(!active && held_button && held_key);
  clock_ms = 260;
  ready[0] = true;
  poll_input();
  assert(!held_button && held_key);
  accept[1] = true;
  poll_input();
  poll_input();
  assert(!held_key && sent[0] == 2 && sent[1] == 2 && distance == 3);

  // Flush pending input on explicit release and retry it ahead of new presses.
  ready[0] = false;
  feed(click, sizeof(click));
  feed(stop, sizeof(stop));
  poll_input();
  feed(click, sizeof(click));
  ready[0] = true;
  poll_input();
  assert(!held_button && distance == 3);
  poll_input();
  assert(held_button == 1 && distance == 6);

  // Corrupt input cannot prolong a session.
  uint8_t bad[] = {0xa5,2,7,0,26,0,0,0,0,0,0};
  clock_ms = 500;
  feed(bad, sizeof(bad));
  poll_input();
  clock_ms = 510;
  poll_input();
  assert(!held_button && !held_key && !active);

  feed(press, sizeof(press));
  poll_input();
  assert(held_key);
  tud_suspend_cb(false);
  poll_input();
  assert(!held_key && !active);
  feed(press, sizeof(press));
  poll_input();
  assert(held_key);
  tud_cdc_line_state_cb(0, false, false);
  poll_input();
  assert(!held_key && !active);
  tud_hid_report_failed_cb(1, HID_REPORT_TYPE_INPUT, NULL, 0);
  poll_input();
  assert(!held_key);
  return 0;
}
