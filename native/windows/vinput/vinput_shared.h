/* Screeen Virtual Input – what the driver and the app agree on: the control interface, its requests, the HID
 * report descriptors and the reports' bytes.
 *
 * Plain C, no Windows types: the kernel driver, the app and the portable tests include the same file.
 *
 * The devices are clearly virtual and clearly ours: they appear in Device Manager under "Screeen Virtual Input",
 * with vendor and product id 0 (no real manufacturer's ids are borrowed). Nothing is hidden or made to look like
 * the computer's own keyboard, mouse or controller.
 *
 * Slots (each one a virtual HID device of its own, plugged in only while a remote controller uses it):
 *   0: keyboard (N-key rollover: a bit for every usage 0x00…0xE7) and mouse (5 buttons, 16-bit relative X/Y,
 *      wheel, horizontal wheel) – one device, two top-level collections, report ids 1 and 2
 *   1…4: a game controller each (12 buttons, a hat for the d-pad, 16-bit sticks, 8-bit triggers), report id 3
 */
#ifndef SCREEEN_VINPUT_SHARED_H
#define SCREEEN_VINPUT_SHARED_H

#define SCREEEN_VINPUT_VERSION 1u

#if defined(_MSC_VER) && !defined(__cplusplus)
#define SCREEEN_VINPUT_INLINE static __inline
#else
#define SCREEEN_VINPUT_INLINE static inline
#endif

/* {3b571098-2b63-4352-8485-a1cb3c64c7cc}: the control interface the app opens */
#define SCREEEN_VINPUT_INTERFACE_GUID_INIT \
  { 0x3b571098, 0x2b63, 0x4352, { 0x84, 0x85, 0xa1, 0xcb, 0x3c, 0x64, 0xc7, 0xcc } }

/* CTL_CODE(0x8353, function, METHOD_BUFFERED (0), access): written out so the portable build needs no winioctl.h */
#define SCREEEN_VINPUT_CTL(fn, access) ((0x8353u << 16) | ((unsigned)(access) << 14) | ((unsigned)(fn) << 2) | 0u)
/* in: one byte, the slot. Plugs that slot's device in (nothing if it already is). */
#define IOCTL_SCREEEN_VINPUT_PLUG SCREEEN_VINPUT_CTL(0x801, 2 /* FILE_WRITE_ACCESS */)
/* in: one byte, the slot. Its device gets neutral reports, then is unplugged. */
#define IOCTL_SCREEEN_VINPUT_UNPLUG SCREEEN_VINPUT_CTL(0x802, 2)
/* in: the slot (one byte), then one report, its report id first. */
#define IOCTL_SCREEEN_VINPUT_REPORT SCREEEN_VINPUT_CTL(0x803, 2)
/* out: struct screeen_vinput_info */
#define IOCTL_SCREEEN_VINPUT_INFO SCREEEN_VINPUT_CTL(0x804, 1 /* FILE_READ_ACCESS */)

#define SCREEEN_VINPUT_SLOTS 5
#define SCREEEN_VINPUT_SLOT_KBM 0
#define SCREEEN_VINPUT_SLOT_PAD0 1

/* how each of its HID devices identifies itself: no real manufacturer's ids are borrowed */
#define SCREEEN_VINPUT_VENDOR_ID 0
#define SCREEEN_VINPUT_PRODUCT_ID 0
#define SCREEEN_VINPUT_DEVICE_VERSION 1

struct screeen_vinput_info {
  unsigned int version;    /* SCREEEN_VINPUT_VERSION */
  unsigned int plugged;    /* bit n: slot n's device is plugged in */
  unsigned int keyboard;   /* 1: this handle may use slot 0 (opened by an administrator or the system) */
};

#define SCREEEN_VINPUT_ID_KEYBOARD 1
#define SCREEEN_VINPUT_ID_MOUSE 2
#define SCREEEN_VINPUT_ID_PAD 3

/* the reports' lengths, the report id included */
#define SCREEEN_VINPUT_KEYBOARD_LEN 30 /* id, 29 bytes: usages 0x00…0xE7, a bit each (usage u: byte 1 + u/8, bit u%8) */
#define SCREEEN_VINPUT_MOUSE_LEN 8     /* id, buttons (bits 0…4), x i16 le, y i16 le, wheel i8, horizontal wheel i8 */
#define SCREEEN_VINPUT_PAD_LEN 13      /* id, hat (low 4 bits: 0…7 clockwise from up, 15 none), buttons 12 bits le,
                                          x y rx ry i16 le (down positive, as HID has it), lt u8, rt u8 */
#define SCREEEN_VINPUT_MAX_REPORT 30
#define SCREEEN_VINPUT_KEYBOARD_USAGES 0xE8

/* keyboard + mouse: two application collections */
static const unsigned char screeen_vinput_kbm_descriptor[] = {
  0x05, 0x01,       /* Usage Page (Generic Desktop) */
  0x09, 0x06,       /* Usage (Keyboard) */
  0xA1, 0x01,       /* Collection (Application) */
  0x85, 0x01,       /*   Report ID (1) */
  0x05, 0x07,       /*   Usage Page (Keyboard/Keypad) */
  0x19, 0x00,       /*   Usage Minimum (0) */
  0x29, 0xE7,       /*   Usage Maximum (0xE7: Right GUI) */
  0x15, 0x00,       /*   Logical Minimum (0) */
  0x25, 0x01,       /*   Logical Maximum (1) */
  0x75, 0x01,       /*   Report Size (1) */
  0x96, 0xE8, 0x00, /*   Report Count (232) */
  0x81, 0x02,       /*   Input (Data, Variable, Absolute) */
  0xC0,             /* End Collection */

  0x05, 0x01,       /* Usage Page (Generic Desktop) */
  0x09, 0x02,       /* Usage (Mouse) */
  0xA1, 0x01,       /* Collection (Application) */
  0x85, 0x02,       /*   Report ID (2) */
  0x09, 0x01,       /*   Usage (Pointer) */
  0xA1, 0x00,       /*   Collection (Physical) */
  0x05, 0x09,       /*     Usage Page (Button) */
  0x19, 0x01,       /*     Usage Minimum (1) */
  0x29, 0x05,       /*     Usage Maximum (5) */
  0x15, 0x00,       /*     Logical Minimum (0) */
  0x25, 0x01,       /*     Logical Maximum (1) */
  0x75, 0x01,       /*     Report Size (1) */
  0x95, 0x05,       /*     Report Count (5) */
  0x81, 0x02,       /*     Input (Data, Variable, Absolute) */
  0x75, 0x03,       /*     Report Size (3) */
  0x95, 0x01,       /*     Report Count (1) */
  0x81, 0x03,       /*     Input (Constant) */
  0x05, 0x01,       /*     Usage Page (Generic Desktop) */
  0x09, 0x30,       /*     Usage (X) */
  0x09, 0x31,       /*     Usage (Y) */
  0x16, 0x01, 0x80, /*     Logical Minimum (-32767) */
  0x26, 0xFF, 0x7F, /*     Logical Maximum (32767) */
  0x75, 0x10,       /*     Report Size (16) */
  0x95, 0x02,       /*     Report Count (2) */
  0x81, 0x06,       /*     Input (Data, Variable, Relative) */
  0x09, 0x38,       /*     Usage (Wheel) */
  0x15, 0x81,       /*     Logical Minimum (-127) */
  0x25, 0x7F,       /*     Logical Maximum (127) */
  0x75, 0x08,       /*     Report Size (8) */
  0x95, 0x01,       /*     Report Count (1) */
  0x81, 0x06,       /*     Input (Data, Variable, Relative) */
  0x05, 0x0C,       /*     Usage Page (Consumer) */
  0x0A, 0x38, 0x02, /*     Usage (AC Pan) */
  0x15, 0x81,       /*     Logical Minimum (-127) */
  0x25, 0x7F,       /*     Logical Maximum (127) */
  0x75, 0x08,       /*     Report Size (8) */
  0x95, 0x01,       /*     Report Count (1) */
  0x81, 0x06,       /*     Input (Data, Variable, Relative) */
  0xC0,             /*   End Collection */
  0xC0,             /* End Collection */
};

/* one game controller */
static const unsigned char screeen_vinput_pad_descriptor[] = {
  0x05, 0x01,       /* Usage Page (Generic Desktop) */
  0x09, 0x05,       /* Usage (Game Pad) */
  0xA1, 0x01,       /* Collection (Application) */
  0x85, 0x03,       /*   Report ID (3) */
  0x09, 0x39,       /*   Usage (Hat Switch) */
  0x15, 0x00,       /*   Logical Minimum (0) */
  0x25, 0x07,       /*   Logical Maximum (7) */
  0x35, 0x00,       /*   Physical Minimum (0) */
  0x46, 0x3B, 0x01, /*   Physical Maximum (315) */
  0x65, 0x14,       /*   Unit (Degrees) */
  0x75, 0x04,       /*   Report Size (4) */
  0x95, 0x01,       /*   Report Count (1) */
  0x81, 0x42,       /*   Input (Data, Variable, Absolute, Null State) */
  0x65, 0x00,       /*   Unit (None) */
  0x45, 0x00,       /*   Physical Maximum (0) */
  0x05, 0x09,       /*   Usage Page (Button) */
  0x19, 0x01,       /*   Usage Minimum (1) */
  0x29, 0x0C,       /*   Usage Maximum (12) */
  0x15, 0x00,       /*   Logical Minimum (0) */
  0x25, 0x01,       /*   Logical Maximum (1) */
  0x75, 0x01,       /*   Report Size (1) */
  0x95, 0x0C,       /*   Report Count (12) */
  0x81, 0x02,       /*   Input (Data, Variable, Absolute) */
  0x05, 0x01,       /*   Usage Page (Generic Desktop) */
  0x09, 0x30,       /*   Usage (X) */
  0x09, 0x31,       /*   Usage (Y) */
  0x09, 0x33,       /*   Usage (Rx) */
  0x09, 0x34,       /*   Usage (Ry) */
  0x16, 0x00, 0x80, /*   Logical Minimum (-32768) */
  0x26, 0xFF, 0x7F, /*   Logical Maximum (32767) */
  0x75, 0x10,       /*   Report Size (16) */
  0x95, 0x04,       /*   Report Count (4) */
  0x81, 0x02,       /*   Input (Data, Variable, Absolute) */
  0x09, 0x32,       /*   Usage (Z: left trigger) */
  0x09, 0x35,       /*   Usage (Rz: right trigger) */
  0x15, 0x00,       /*   Logical Minimum (0) */
  0x26, 0xFF, 0x00, /*   Logical Maximum (255) */
  0x75, 0x08,       /*   Report Size (8) */
  0x95, 0x02,       /*   Report Count (2) */
  0x81, 0x02,       /*   Input (Data, Variable, Absolute) */
  0xC0,             /* End Collection */
};

/* The pad's buttons, in its report's order (button n: bit n-1), from the XInput bits the app carries. */
static const unsigned short screeen_vinput_pad_buttons[12] = {
  0x1000 /* A */, 0x2000 /* B */, 0x4000 /* X */, 0x8000 /* Y */, 0x0100 /* LB */, 0x0200 /* RB */,
  0x0020 /* Back */, 0x0010 /* Start */, 0x0040 /* LS */, 0x0080 /* RS */, 0x0400 /* Guide */, 0
};

/* the d-pad bits (up 1, down 2, left 4, right 8) as a hat: 0 up, 1 up-right … 7 up-left, 15 none */
SCREEEN_VINPUT_INLINE unsigned char screeen_vinput_hat(unsigned short xinputButtons) {
  const int up = (xinputButtons & 1) != 0, down = (xinputButtons & 2) != 0, left = (xinputButtons & 4) != 0,
            right = (xinputButtons & 8) != 0;
  const int v = (up && !down) ? 1 : (down && !up) ? -1 : 0, h = (right && !left) ? 1 : (left && !right) ? -1 : 0;
  if (v == 1) return h == 1 ? 1 : h == -1 ? 7 : 0;
  if (v == -1) return h == 1 ? 3 : h == -1 ? 5 : 4;
  return h == 1 ? 2 : h == -1 ? 6 : 15;
}

SCREEEN_VINPUT_INLINE void screeen_vinput_put16(unsigned char* p, int v) {
  p[0] = (unsigned char)(v & 0xFF);
  p[1] = (unsigned char)((v >> 8) & 0xFF);
}

/* one controller's state (XInput layout, sticks up positive) → its report */
SCREEEN_VINPUT_INLINE void screeen_vinput_pad_report(unsigned char out[SCREEEN_VINPUT_PAD_LEN], unsigned short buttons,
                                      unsigned char lt, unsigned char rt, short lx, short ly, short rx, short ry) {
  unsigned int bits = 0;
  int i;
  for (i = 0; i < 12; ++i)
    if (screeen_vinput_pad_buttons[i] && (buttons & screeen_vinput_pad_buttons[i])) bits |= 1u << i;
  out[0] = SCREEEN_VINPUT_ID_PAD;
  /* hat in the low 4 bits, then buttons 1…12 */
  out[1] = (unsigned char)(screeen_vinput_hat(buttons) | ((bits & 0x0F) << 4));
  out[2] = (unsigned char)(bits >> 4);
  /* up positive → HID's down positive (-32768 has no opposite: it stays the far end) */
  screeen_vinput_put16(out + 3, lx);
  screeen_vinput_put16(out + 5, ly == -32768 ? 32767 : -ly);
  screeen_vinput_put16(out + 7, rx);
  screeen_vinput_put16(out + 9, ry == -32768 ? 32767 : -ry);
  out[11] = lt;
  out[12] = rt;
}

SCREEEN_VINPUT_INLINE void screeen_vinput_mouse_report(unsigned char out[SCREEEN_VINPUT_MOUSE_LEN], unsigned char buttons, int dx,
                                        int dy, int wheel, int hwheel) {
  out[0] = SCREEEN_VINPUT_ID_MOUSE;
  out[1] = (unsigned char)(buttons & 0x1F);
  screeen_vinput_put16(out + 2, dx);
  screeen_vinput_put16(out + 4, dy);
  out[6] = (unsigned char)(signed char)wheel;
  out[7] = (unsigned char)(signed char)hwheel;
}

#endif
