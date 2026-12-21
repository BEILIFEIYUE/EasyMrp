#include "mrp_meta.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mrp_resolution_db.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <iconv.h>
#endif

/* T_MRP_HEAD, as documented in vmrp-master/mrc/mrp.h. */
#define MRP_HEAD_BYTES 240u
#define MRP_OFF_FILENAME 16u
#define MRP_OFF_APPNAME 28u
#define MRP_OFF_VENDOR 88u
#define MRP_OFF_DESCRIPTION 128u
#define MRP_APPNAME_BYTES 24u
#define MRP_VENDOR_BYTES 40u
#define MRP_DESCRIPTION_BYTES 64u

static FILE *mrp_open_read(const char *path) {
#ifdef _WIN32
    wchar_t wide_path[1024];
    int wn = MultiByteToWideChar(CP_UTF8, 0, path, -1, wide_path,
                                 (int)(sizeof(wide_path) / sizeof(wide_path[0])));
    return wn > 0 ? _wfopen(wide_path, L"rb") : NULL;
#else
    return fopen(path, "rb");
#endif
}

static bool mrp_size_is_representable(unsigned int width, unsigned int height) {
    return width >= 64u && width <= 1020u && (width % 4u) == 0u &&
           height >= 64u && height <= 1020u && (height % 4u) == 0u;
}

bool mrp_parse_resolution_label(const char *text, int *width, int *height) {
    if (!text || !width || !height) return false;
    const unsigned char *p = (const unsigned char *)text;
    while (*p) {
        if (*p < '0' || *p > '9') { ++p; continue; }
        unsigned long a = 0;
        while (*p >= '0' && *p <= '9') {
            if (a <= 100000ul) a = a * 10ul + (unsigned long)(*p - '0');
            ++p;
        }
        if (a < 64ul || a > 1020ul || (a % 4ul) != 0ul) continue;
        const unsigned char *q = p;
        if (*q == 'x' || *q == 'X' || *q == '*') ++q;
        else if (q[0] == 0xC3 && q[1] == 0x97) q += 2; /* UTF-8 × */
        else continue;
        if (*q < '0' || *q > '9') continue;
        unsigned long b = 0;
        while (*q >= '0' && *q <= '9') {
            if (b <= 100000ul) b = b * 10ul + (unsigned long)(*q - '0');
            ++q;
        }
        if (b >= 64ul && b <= 1020ul && (b % 4ul) == 0ul) {
            *width = (int)a;
            *height = (int)b;
            return true;
        }
        p = q;
    }
    return false;
}

bool mrp_resolution_from_crc(unsigned int crc, unsigned int size, int *width, int *height) {
    if (!width || !height) return false;
    for (size_t i = 0; i < sizeof(kMrpResolutionDb) / sizeof(kMrpResolutionDb[0]); ++i) {
        if (kMrpResolutionDb[i].crc == crc && kMrpResolutionDb[i].size == size) {
            *width = kMrpResolutionDb[i].width;
            *height = kMrpResolutionDb[i].height;
            return true;
        }
    }
    return false;
}

static bool mrp_resolution_for_file(const char *path, long file_size, int *width, int *height) {
    if (!path || file_size <= 0) return false;
    unsigned int size = (unsigned int)file_size;
    bool size_known = false;
    for (size_t i = 0; i < sizeof(kMrpResolutionDb) / sizeof(kMrpResolutionDb[0]); ++i) {
        if (kMrpResolutionDb[i].size == size) { size_known = true; break; }
    }
    if (!size_known) return false;
    FILE *file = mrp_open_read(path);
    if (!file) return false;
    unsigned int crc = 0xFFFFFFFFu;
    unsigned char buffer[65536];
    size_t got;
    while ((got = fread(buffer, 1, sizeof(buffer), file)) > 0) {
        for (size_t i = 0; i < got; ++i) {
            crc ^= buffer[i];
            for (int bit = 0; bit < 8; ++bit)
                crc = (crc >> 1) ^ (0xEDB88320u & (unsigned int)-(int)(crc & 1u));
        }
    }
    bool failed = ferror(file) != 0;
    fclose(file);
    if (failed) return false;
    return mrp_resolution_from_crc(~crc, size, width, height);
}

static bool mrp_folder_resolution(const char *relative_path, int *width, int *height) {
    if (!relative_path) return false;
    static const struct { const char *folder; int width, height; } known[] = {
        {"app176220", 176, 220},
        {"app240320", 240, 320},
        {"app240400", 240, 400},
        {"app320480", 320, 480},
        {"app480800", 480, 800},
        {"app480320", 480, 320},
    };
    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); ++i) {
        size_t n = strlen(known[i].folder);
        if (strncmp(relative_path, known[i].folder, n) == 0 &&
            (relative_path[n] == '\0' || relative_path[n] == '/' || relative_path[n] == '\\')) {
            *width = known[i].width;
            *height = known[i].height;
            return true;
        }
    }
    return false;
}

void mrp_detect_screen_size(const char *path, const char *relative_path, long file_size,
                            int *width, int *height) {
    int found_w = MRP_DEFAULT_SCREEN_WIDTH;
    int found_h = MRP_DEFAULT_SCREEN_HEIGHT;
    if (relative_path) {
        const char *base = relative_path;
        for (const char *p = relative_path; *p; ++p)
            if (*p == '/' || *p == '\\') base = p + 1;
        int w, h;
        if (mrp_parse_resolution_label(base, &w, &h)) {
            found_w = w; found_h = h;
        } else if (mrp_resolution_for_file(path, file_size, &w, &h)) {
            found_w = w; found_h = h;
        } else if (base > relative_path) {
            size_t parent_len = (size_t)(base - relative_path);
            if (parent_len >= 1024) parent_len = 1023;
            char parent[1024];
            memcpy(parent, relative_path, parent_len);
            parent[parent_len] = '\0';
            if (mrp_parse_resolution_label(parent, &w, &h)) {
                found_w = w; found_h = h;
            } else if (mrp_folder_resolution(relative_path, &w, &h)) {
                found_w = w; found_h = h;
            }
        }
    }
    if (!mrp_size_is_representable((unsigned int)found_w, (unsigned int)found_h)) {
        found_w = MRP_DEFAULT_SCREEN_WIDTH;
        found_h = MRP_DEFAULT_SCREEN_HEIGHT;
    }
    if (width) *width = found_w;
    if (height) *height = found_h;
}

static void copy_clean_fallback(const unsigned char *src, size_t len, char *out, size_t out_size) {
    if (!out || out_size == 0) return;
    size_t used = 0;
    for (size_t i = 0; i < len && src[i]; ++i) {
        unsigned char c = src[i];
        if (c < 0x20 || c == 0x7f) c = '?';
        if (used + 1 >= out_size) break;
        out[used++] = (char)c;
    }
    out[used] = '\0';
}

bool mrp_decode_gbk(const unsigned char *src, size_t max_len, char *out, size_t out_size) {
    if (!out || out_size == 0) return false;
    out[0] = '\0';
    if (!src) return false;
    size_t len = 0;
    while (len < max_len && src[len] != 0) ++len;
    if (len == 0) return true;

    unsigned char temp[128];
    if (len >= sizeof(temp)) len = sizeof(temp) - 1;
    memcpy(temp, src, len);
    temp[len] = '\0';
    while (len > 0 && (temp[len - 1] == ' ' || temp[len - 1] == '\t')) temp[--len] = '\0';

#ifdef _WIN32
    wchar_t wide[160];
    int wn = MultiByteToWideChar(936, 0, (const char *)temp, len + 1, wide,
                                 (int)(sizeof(wide) / sizeof(wide[0])));
    if (wn > 0) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wide, wn, out, (int)out_size, NULL, NULL);
        if (n > 0) {
            out[out_size - 1] = '\0';
            return true;
        }
    }
    copy_clean_fallback(temp, len, out, out_size);
    return false;
#else
    iconv_t cd = iconv_open("UTF-8", "GB18030");
    if (cd == (iconv_t)-1) cd = iconv_open("UTF-8", "GBK");
    if (cd == (iconv_t)-1) {
        copy_clean_fallback(temp, len, out, out_size);
        return false;
    }
    char *in_ptr = (char *)temp;
    size_t in_left = len;
    char *out_ptr = out;
    size_t out_left = out_size - 1;
    size_t res = iconv(cd, &in_ptr, &in_left, &out_ptr, &out_left);
    iconv_close(cd);
    if (res == (size_t)-1 || in_left != 0) {
        copy_clean_fallback(temp, len, out, out_size);
        return false;
    }
    *out_ptr = '\0';
    return true;
#endif
}

bool mrp_read_meta(const char *path, MrpMeta *meta) {
    if (!meta) return false;
    memset(meta, 0, sizeof(*meta));
    if (!path || !*path) return false;
    FILE *file = mrp_open_read(path);
    if (!file) return false;
    unsigned char head[MRP_HEAD_BYTES];
    size_t got = fread(head, 1, sizeof(head), file);
    fclose(file);
    if (got < MRP_HEAD_BYTES || memcmp(head, "MRPG", 4) != 0) return false;

    mrp_decode_gbk(head + MRP_OFF_APPNAME, MRP_APPNAME_BYTES, meta->appname, sizeof(meta->appname));
    mrp_decode_gbk(head + MRP_OFF_VENDOR, MRP_VENDOR_BYTES, meta->vendor, sizeof(meta->vendor));
    mrp_decode_gbk(head + MRP_OFF_DESCRIPTION, MRP_DESCRIPTION_BYTES, meta->description,
                   sizeof(meta->description));
    return true;
}
