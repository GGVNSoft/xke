#pragma once
#include "TYPES.H"

int  msc_bind(u8 s, const u8 *cfg, u16 len);
int  msc_ready(void);
int  msc_read_sectors(u32 lba, u32 count, void *buf);
int  msc_write_sectors(u32 lba, u32 count, const void *buf);
int  msc_flush(void);
u32  msc_block_count(void);
u32  msc_block_size(void);
