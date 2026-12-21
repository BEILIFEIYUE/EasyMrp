#ifndef EASYMRP_MRP_META_H
#define EASYMRP_MRP_META_H

#include <stdbool.h>
#include <stddef.h>

#define MRP_DEFAULT_SCREEN_WIDTH 240
#define MRP_DEFAULT_SCREEN_HEIGHT 320

/* Text fields from the 208-byte T_MRP_HEAD (MRPG container) header.  The
 * header strings are GBK; mrp_read_meta() returns them as UTF-8. */
typedef struct MrpMeta {
    char appname[128];
    char vendor[192];
    char description[320];
} MrpMeta;

/* Reads the built-in app name / vendor / description from an MRP file.
 * Returns false when the file is missing, too short, or has no MRPG magic;
 * output strings are empty in that case. */
bool mrp_read_meta(const char *path, MrpMeta *meta);

/* Converts a NUL-terminated or fixed-width GBK header field to UTF-8.
 * Always NUL-terminates out; falls back to a byte-clean copy on failure. */
bool mrp_decode_gbk(const unsigned char *src, size_t max_len, char *out, size_t out_size);

/* Parses an explicit WxH label (separator x, X, × or *) in a filename or folder name.
 * Accepted phone-panel sizes are multiples of 4 from 64 through 1020. */
bool mrp_parse_resolution_label(const char *text, int *width, int *height);

/* Looks up an exact MRP content CRC32 + byte size in the embedded known-build
 * resolution database (from MrpEmu, GPL-3.0-or-later). */
bool mrp_resolution_from_crc(unsigned int crc, unsigned int size, int *width, int *height);

/* Chooses the physical MRP screen size. Precedence: explicit WxH in the
 * filename, exact known-build CRC+size, WxH in a parent folder name, then the
 * common app176220/app240320/app240400 folder labels, else 240x320. */
void mrp_detect_screen_size(const char *path, const char *relative_path, long file_size,
                            int *width, int *height);

#endif
