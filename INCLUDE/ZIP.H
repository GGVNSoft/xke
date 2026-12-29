/* ZIP.H - PKZIP archive support for Xeno.
 *
 * Everything the package side needs in one place: CRC-32, raw DEFLATE
 * (RFC 1951) in both directions, the legacy ZipCrypto password cipher
 * and a reader/writer for the archive container itself.
 *
 * The library is freestanding: callers own every buffer and the writer
 * keeps its state on the heap.  It is used by the shell's zip/unzip
 * commands and by the Invoker package manager, and it is unit tested on
 * the host against Python's zipfile.
 */
#pragma once
#include "TYPES.H"

/* ---- CRC-32 (PKZIP/IEEE polynomial, reflected) --------------------- */
/* Feed bytes with crc = crc32_update(crc, data, len) starting from 0.  */
u32 crc32_update(u32 crc, const void *data, u32 len);

/* ---- DEFLATE (RFC 1951) ------------------------------------------- */
/* Compress src into dst.
 * Returns the number of bytes written, or:
 *   -1  malformed input / out of memory
 *   -2  dst too small
 * level 0 stores the data uncompressed, 1..9 enables LZ77 matching
 * with a longer search at higher levels.                                */
int deflate_raw(const u8 *src, u32 srclen, u8 *dst, u32 dstcap, int level);

/* Decompress src into dst.
 * Returns 0 on success, -1 for a malformed stream, -2 when dst is too
 * small; *outlen receives the number of bytes produced (may be NULL).  */
int inflate_raw(const u8 *src, u32 srclen, u8 *dst, u32 dstcap, u32 *outlen);

/* ---- ZipCrypto (legacy PKWARE password protection) ----------------- */
/* The same routine encrypts and decrypts: it is an XOR stream keyed by
 * three 32-bit words that are updated with every plain-text byte.      */
typedef struct {
    u32 k0, k1, k2;
} zipcrypt_t;

void zipcrypt_init(zipcrypt_t *c, const char *password);
void zipcrypt_crypt(zipcrypt_t *c, void *buf, u32 len, int decrypt);

/* ---- archive reader ------------------------------------------------ */
#define ZIP_MAX_NAME    256

/* compression methods we understand */
#define ZIP_METHOD_STORE   0
#define ZIP_METHOD_DEFLATE 8

#define ZIP_FLAG_ENCRYPTED 0x0001
#define ZIP_FLAG_DATADESC  0x0008   /* CRC and sizes follow the data   */
#define ZIP_FLAG_UTF8      0x0800   /* names are UTF-8, not CP437      */

typedef struct {
    char name[ZIP_MAX_NAME];   /* NUL terminated, '/' separators        */
    u32  comp_size;            /* on-disk size (after encryption)       */
    u32  uncomp_size;          /* size after inflate                    */
    u32  crc;                  /* CRC-32 of the plain data              */
    u16  method;               /* ZIP_METHOD_*                          */
    u16  flags;                /* ZIP_FLAG_*                            */
    u32  local_off;            /* offset of the local file header      */
    u32  dos_time;             /* MS-DOS time, for display             */
    u32  dos_date;             /* MS-DOS date, for display             */
} zip_entry_t;

typedef struct {
    const u8 *data;            /* whole archive, owned by the caller   */
    u32       size;
    u32       count;           /* entries in the central directory     */
    u32       cd_off;          /* offset of the central directory      */
} zip_t;

/* Parse the end-of-central-directory record.  Returns 0 or -1.        */
int zip_open(zip_t *z, const u8 *data, u32 size);
int zip_count(const zip_t *z);
/* Fill out for entry idx.  Returns 0 or -1.                            */
int zip_get(const zip_t *z, int idx, zip_entry_t *out);
/* Index of an entry by exact name, or -1.                              */
int zip_find(const zip_t *z, const char *name);
/* Extract entry idx into dst.  password may be NULL for plain entries.
 * Returns 0, -1 (malformed, wrong password, CRC mismatch) or -2 (dst
 * too small); *outlen receives the plain size (may be NULL).           */
int zip_extract(const zip_t *z, int idx, const char *password,
                u8 *dst, u32 dstcap, u32 *outlen);

/* ---- archive writer ------------------------------------------------ */
typedef struct zip_writer zip_writer_t;

/* cap is the largest archive the writer may produce.                   */
zip_writer_t *zip_writer_new(u32 cap);
void          zip_writer_free(zip_writer_t *w);

/* Append one file.  password NULL stores it plain, level as deflate_raw.
 * Returns 0, -1 (bad args / out of memory) or -2 (no room left).       */
int zip_writer_add(zip_writer_t *w, const char *name, const u8 *data, u32 len,
                   const char *password, int level);

/* Append the central directory and the EOCD record.  Idempotent, and
 * called for you by zip_writer_size().  Returns 0 or -1 (no room).     */
int zip_writer_finish(zip_writer_t *w);

/* Both finish the archive first, so data() must follow size().         */
u32          zip_writer_size(zip_writer_t *w);
const u8    *zip_writer_data(const zip_writer_t *w);
