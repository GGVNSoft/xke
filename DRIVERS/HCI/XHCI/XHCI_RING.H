#pragma once
#include "TYPES.H"

typedef struct {
    u64 param;
    u32 status;
    u32 control;
} __packed TRB;


#define TRB_NORMAL          1
#define TRB_SETUP           2
#define TRB_DATA            3
#define TRB_STATUS          4
#define TRB_LINK            6
#define TRB_ENABLE_SLOT     9
#define TRB_DISABLE_SLOT  10
#define TRB_ADDRESS_DEVICE 11
#define TRB_CONFIGURE_EP   12
#define TRB_TRANSFER_EVENT 32
#define TRB_CMD_COMPLETION 33


#define XHCI_CC_SUCCESS        1
#define XHCI_CC_USB_TX_ERROR   4
#define XHCI_CC_PARAM_ERROR    5
#define XHCI_CC_SLOT_NOT_ON   17


#define DCBAA_SIZE     64
#define CMD_RING_TRBS  256
#define EVT_RING_TRBS  256
#define EP0_RING_TRBS  16

/* The controller may support 64 slots, but only this many are ever
 * enabled (CONFIG.MaxSlotsEn caps the ids it may hand out, and
 * xhci_enable_slot rejects anything above it).  Keeps the per-slot
 * device contexts at 16 KB instead of 64 KB. */
#define SLOT_CTX_MAX   32


int  xhci_rings_init(void);
/* all calls below act on the selected controller (0..XHCI_MAX_CTRL-1) */
void xhci_select(int i);
int  xhci_update_ep0_mps(u8 slot_id, u8 speed);
void xhci_rings_dump(void);

int  xhci_enable_slot(u8 *slot_id);
int  xhci_disable_slot(u8 slot_id);

/* Address a device on the bus.  "path" holds the hub port numbers from
 * the root port down to the device (depth entries, root-most first);
 * they form the xHCI route string so devices behind hubs resolve to the
 * right downstream port.  tt_slot/tt_port name the transaction
 * translator to use for low/full speed devices behind a high speed hub
 * (0 when there is none). */
int  xhci_address_device(u8 slot_id, u8 port_id, u8 speed,
                         const u8 *path, u8 depth,
                         u8 tt_slot, u8 tt_port);
int  xhci_get_device_descriptor(u8 slot_id, u8 *buf, u16 len);
int  xhci_get_config_descriptor(u8 slot_id, u8 *buf, u16 len);
int  xhci_set_configuration(u8 slot_id, u8 config_value);
int  xhci_ep0_transfer(u8 slot_id, u8 *setup, void *data, u16 len);
int  xhci_ep0_no_data(u8 slot_id, u8 *setup);

/* Mark the slot of an addressed device as a hub (DEV_HUB) with a
 * Configure Endpoint command, as required by the xHCI spec 6.2.2.1.
 * speed/nports/tt_think describe the hub itself: on controllers above
 * 0.95 the slot context must carry the port count (and the TT think
 * time below 1.0 or for a high speed hub), and the input context has
 * to mirror the full device context or the command fails with CC=17. */
int  xhci_set_hub_slot(u8 slot_id, u8 speed, u8 nports, u8 tt_think);
int  xhci_configure_endpoint_in(u8 slot_id, u8 dci, u8 ep_type,
                                u16 maxpacket, void *ring_ptr, u8 interval);

int  xhci_wait_event(TRB *out);
int  xhci_poll_event(TRB *out);

void xhci_scan_ports(void);
void xhci_dump_event(TRB *evt);
u32  xhci_op_base(void);
u32  xhci_portsc(u8 port);

/* Reset a connected root port (PORTSC.PR) and wait for the controller
 * to raise the reset change flag (PORTSC.PRC), then acknowledge it.
 * The spec wants the port reset before Address Device: firmware may
 * hand the port over in any state and real devices only return to the
 * default state through a reset.  Returns 0 when the port came back. */
int  xhci_port_reset(u8 port);

extern u16 xhci_scan_ports_result;
int  xhci_wait_event_for(u8 slot, u8 dci, u8 type, TRB *out);
int  xhci_wait_event_trb(u8 slot, u8 dci, u64 trb_addr, TRB *out);
int  xhci_wait_event_trb2(u8 slot, u8 dci, u64 a, u64 b, TRB *out);
int  xhci_wait_event_param(u8 type, u64 trb_addr, TRB *out);
int  xhci_configure_bulk(u8 slot_id, u8 in_dci, u16 in_mps, void *in_ring, u8 out_dci, u16 out_mps, void *out_ring);
int  xhci_bulk_transfer(u8 slot_id, u8 dci, void *buf, u32 len, int dir_in, TRB *ring, u32 ring_trbs, u32 *idx, u8 *cycle);
#define TRB_BULK_RING_TRBS 64
