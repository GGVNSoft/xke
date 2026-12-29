#pragma once
#include "TYPES.H"

#define PCI_CONFIG_ADDR  0xCF8
#define PCI_CONFIG_DATA  0xCFC


#define PCI_CLASS_STORAGE   0x01
#define PCI_CLASS_NETWORK   0x02
#define PCI_CLASS_DISPLAY   0x03
#define PCI_CLASS_MULTIMEDIA 0x04
#define PCI_CLASS_BRIDGE    0x06
#define PCI_CLASS_SERIAL    0x0C
#define PCI_CLASS_USB       0x03


#define PCI_USB_UHCI  0x00
#define PCI_USB_OHCI  0x10
#define PCI_USB_EHCI  0x20
#define PCI_USB_XHCI  0x30

typedef struct {
    u8 bus;
    u8 slot;
    u8 func;
    u16 vendor_id;
    u16 device_id;
    u32 bar[6];
} pci_device_t;

u32  pci_read32(u8 bus, u8 slot, u8 func, u8 offset);
void pci_write32(u8 bus, u8 slot, u8 func, u8 offset, u32 val);

void pci_scan(void);


u64  pci_find_usb(u8 prog_if);
/* Number of matching USB controllers, first `max` BARs stored in out. */
int  pci_find_usb_all(u8 prog_if, u64 *out, int max);
u64  pci_find_xhci(void);


int  pci_find_class(u8 cls, u8 sub, u8 prog_if, u8 *bus, u8 *slot, u8 *func);

u64  pci_bar0(u8 bus, u8 slot, u8 func);

void pci_enable_device(u8 bus, u8 slot, u8 func);
pci_device_t *pci_find_device(u16 vendor_id, u16 device_id);
void pci_enable_memory_space(pci_device_t *dev);
void pci_enable_bus_master(pci_device_t *dev);

u64  pci_find_nvme(void);
