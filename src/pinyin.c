#include "pinyin.h"
#include "pinyin_data.h"

#include <string.h>

const uint16_t *pinyin_candidates(const char *syllable, int *count) {
    if (count) *count = 0;
    if (!syllable || !*syllable) return NULL;
    int lo = 0, hi = PINYIN_SYLLABLE_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int cmp = strcmp(syllable, PINYIN_SYLLABLE_NAMES[mid]);
        if (cmp == 0) {
            int first = PINYIN_OFFSETS[mid], last = PINYIN_OFFSETS[mid + 1];
            if (count) *count = last - first;
            return &PINYIN_CODEPOINTS[first];
        }
        if (cmp < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return NULL;
}
