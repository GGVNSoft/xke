#pragma once
#include "TYPES.H"

#define HID_RING_TRBS  4096
#define HID_RING_ADDR  0x200000


#define KEY_UP     0x100
#define KEY_DOWN   0x101
#define KEY_LEFT   0x102
#define KEY_RIGHT  0x103
#define KEY_HOME   0x104
#define KEY_END    0x105
#define KEY_DEL    0x106
#define KEY_PGUP   0x107
#define KEY_PGDN   0x108
#define KEY_CTRL_C 0x110
#define KEY_CTRL_L 0x111

#define HID_KEYBOARD 1
#define HID_MOUSE    2
/* configure one boot-protocol interface of an addressed device, then
 * start all interfaces of that slot */
int  xhci_hid_add(u8 slot, u8 dci, u8 iface, int kind, u8 interval, u16 mps);
void xhci_hid_start(u8 slot);
int xhci_hid_ready(void);
u32 xhci_hid_key_count(void);
int xhci_hid_poll(void);

/* USB Boot Mouse (HID class 3, protocol 2) */
int  xhci_mouse_ready(void);
int  xhci_mouse_poll(int *dx, int *dy, int *buttons);
void xhci_mouse_position(int *x, int *y);
void xhci_mouse_set_position(int x, int y);

