#ifndef EASYMRP_PINYIN_H
#define EASYMRP_PINYIN_H

#include <stdint.h>

/* Offline Mandarin pinyin lookup: exact syllable (lowercase ASCII, "v" for
 * ü) -> common GB2312 Hanzi, most frequent first.  NULL/0 when no syllable
 * matches.  The returned table is static and read-only. */
const uint16_t *pinyin_candidates(const char *syllable, int *count);

#endif
