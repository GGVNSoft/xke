#pragma once
#include "TYPES.H"

/* QOI (qoiformat.org). Pixels come out as 0xAARRGGBB. */
int qoi_info(const u8 *data, u32 len, u32 *w, u32 *h);          /* 0 = ok */

/* Streaming decode: `row_cb` gets one finished row at a time, so a 4K
 * picture needs memory for a single row. `row` holds at least w pixels. */
typedef void (*qoi_row_cb)(void *ctx, u32 y, const u32 *row);
int qoi_decode_rows(const u8 *data, u32 len, u32 *row, qoi_row_cb cb, void *ctx);
