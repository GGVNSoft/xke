#pragma once

/* The boot walk visits every USB port once and cannot wait for the
 * devices that are still coming up.  usb_hotplug_poll() keeps watching
 * the ports and the hubs we have seen afterwards and addresses whatever
 * turns up late; the USB HID poll calls it, because that is the one
 * function every UI loop runs. */
void usb_hotplug_poll(void);
