#include "text_edit.h"
#include "pinyin.h"

#include <string.h>

static const char *const ROWS_LOWER[TEXT_EDIT_ROWS - 1] = {
    "1234567890", "qwertyuiop", "asdfghjkl@", "zxcvbnm._-"
};
static const char *const ROWS_UPPER[TEXT_EDIT_ROWS - 1] = {
    "1234567890", "QWERTYUIOP", "ASDFGHJKL@", "ZXCVBNM._-"
};
static const char *const ROWS_SYMBOLS[TEXT_EDIT_ROWS - 1] = {
    "1234567890", "!@#$%^&*()", "`~=+[]{}\\|", ";:'\",./<>?"
};

void text_edit_init(TextEdit *edit, int kind, int max_length,
                    const uint32_t *initial, int initial_length) {
    memset(edit, 0, sizeof(*edit));
    edit->kind = kind;
    if (max_length > TEXT_EDIT_MAX_CODEPOINTS) max_length = TEXT_EDIT_MAX_CODEPOINTS;
    if (max_length < 0) max_length = 0;
    edit->max_length = max_length;
    if (initial && initial_length > 0) {
        for (int i = 0; i < initial_length && edit->length < edit->max_length; ++i)
            if (text_edit_accepts(edit, initial[i])) edit->text[edit->length++] = initial[i];
    }
    /* Chinese pinyin is a sensible default for free-text fields.  Passwords
     * and numeric fields start in Latin/digit mode; Y always toggles it. */
    edit->chinese = (kind == TEXT_EDIT_ANY || kind == TEXT_EDIT_ALPHA);
    edit->row = kind == TEXT_EDIT_NUMERIC ? 0 : 1;
    edit->col = 0;
}

bool text_edit_accepts(const TextEdit *edit, uint32_t cp) {
    if (cp < 0x20 || cp > 0xffff || (cp >= 0xd800 && cp <= 0xdfff)) return false;
    if (edit->kind == TEXT_EDIT_NUMERIC && (cp < '0' || cp > '9')) return false;
    return true;
}

int text_edit_candidates(const TextEdit *edit, const uint16_t **candidates) {
    int count = 0;
    const uint16_t *list = pinyin_candidates(edit->composition, &count);
    if (candidates) *candidates = list;
    return list ? count : 0;
}

void text_edit_navigate(TextEdit *edit, int dx, int dy) {
    if (dx) {
        if (edit->row == TEXT_EDIT_ROWS - 1) edit->col = (edit->col + dx * 2 + TEXT_EDIT_COLS) % TEXT_EDIT_COLS;
        else edit->col = (edit->col + dx + TEXT_EDIT_COLS) % TEXT_EDIT_COLS;
    }
    if (dy) edit->row = (edit->row + dy + TEXT_EDIT_ROWS) % TEXT_EDIT_ROWS;
}

static int candidates_bound(TextEdit *edit, const uint16_t **list) {
    int count = text_edit_candidates(edit, list);
    if (count <= 0) { edit->candidate_index = 0; return 0; }
    if (edit->candidate_index < 0 || edit->candidate_index >= count) edit->candidate_index = 0;
    return count;
}

void text_edit_cycle_candidate(TextEdit *edit, int direction) {
    const uint16_t *list = NULL;
    int count = candidates_bound(edit, &list);
    if (count > 0) edit->candidate_index = (edit->candidate_index + direction + count) % count;
}

static void composition_changed(TextEdit *edit) {
    edit->composition[edit->composition_length] = '\0';
    edit->candidate_index = 0;
}

bool text_edit_commit_candidate(TextEdit *edit, int index) {
    const uint16_t *list = NULL;
    int count = candidates_bound(edit, &list);
    if (count <= 0 || index < 0 || index >= count) return false;
    if (edit->length >= edit->max_length) return false;
    edit->text[edit->length++] = list[index];
    edit->composition_length = 0;
    composition_changed(edit);
    return true;
}

static void append_composition_letter(TextEdit *edit, char letter) {
    if (letter >= 'A' && letter <= 'Z') letter = (char)(letter - 'A' + 'a');
    if (edit->composition_length >= TEXT_EDIT_MAX_COMPOSITION) return;
    edit->composition[edit->composition_length++] = letter;
    composition_changed(edit);
}

static bool insert_codepoint(TextEdit *edit, uint32_t cp) {
    if (!text_edit_accepts(edit, cp) || edit->length >= edit->max_length) return false;
    edit->text[edit->length++] = cp;
    return true;
}

static bool is_ascii_letter(uint32_t cp) {
    return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z');
}

void text_edit_backspace(TextEdit *edit) {
    if (edit->composition_length > 0) {
        --edit->composition_length;
        composition_changed(edit);
    } else if (edit->length > 0) {
        --edit->length;
    }
}

void text_edit_toggle_language(TextEdit *edit) {
    if (edit->kind == TEXT_EDIT_NUMERIC) return;
    edit->chinese = !edit->chinese;
    edit->composition_length = 0;
    composition_changed(edit);
}

TextEditAction text_edit_action_at(int col) {
    int index = col / 2;
    if (index < 0) index = 0;
    if (index > 4) index = 4;
    return (TextEditAction)index;
}

bool text_edit_submit(TextEdit *edit) {
    if (edit->chinese && edit->composition_length > 0) {
        if (!text_edit_commit_candidate(edit, edit->candidate_index)) return false;
    }
    return true;
}

bool text_edit_activate(TextEdit *edit) {
    if (edit->row == TEXT_EDIT_ROWS - 1) {
        switch (text_edit_action_at(edit->col)) {
        case TEXT_EDIT_ACTION_SHIFT:
            edit->shift = !edit->shift;
            return false;
        case TEXT_EDIT_ACTION_SYMBOLS:
            edit->symbols = !edit->symbols;
            edit->shift = false;
            return false;
        case TEXT_EDIT_ACTION_SPACE:
            if (edit->chinese && edit->composition_length > 0) {
                (void)text_edit_commit_candidate(edit, edit->candidate_index);
                return false;
            }
            (void)insert_codepoint(edit, ' ');
            return false;
        case TEXT_EDIT_ACTION_BACKSPACE:
            text_edit_backspace(edit);
            return false;
        case TEXT_EDIT_ACTION_DONE: {
            return text_edit_submit(edit);
        }
        }
    }
    char ch = 0;
    if (!text_edit_char_at(edit, edit->row, edit->col, &ch) || !ch) return false;
    if (edit->chinese && edit->composition_length > 0) {
        if (is_ascii_letter((unsigned char)ch)) {
            append_composition_letter(edit, ch);
            return false;
        }
        (void)text_edit_commit_candidate(edit, edit->candidate_index);
    }
    if (edit->chinese && is_ascii_letter((unsigned char)ch) && !edit->symbols) {
        append_composition_letter(edit, ch);
        return false;
    }
    uint32_t cp = (unsigned char)ch;
    bool letter = is_ascii_letter((unsigned char)ch);
    if (edit->shift && letter && cp >= 'a' && cp <= 'z') cp = cp - 'a' + 'A';
    if (insert_codepoint(edit, cp) && edit->shift && !edit->symbols && letter)
        edit->shift = false;
    return false;
}

bool text_edit_char_at(const TextEdit *edit, int row, int col, char *out) {
    if (row < 0 || row >= TEXT_EDIT_ROWS - 1 || col < 0 || col >= TEXT_EDIT_COLS) return false;
    const char *const *rows = edit->symbols ? ROWS_SYMBOLS
        : (edit->shift ? ROWS_UPPER : ROWS_LOWER);
    char ch = rows[row][col];
    if (!ch) return false;
    if (out) *out = ch;
    return true;
}

static int append_utf8_codepoint(uint32_t cp, char *out, size_t out_size) {
    if (cp < 0x80) {
        if (out_size < 2) return -1;
        out[0] = (char)cp; out[1] = '\0';
        return 1;
    }
    if (cp < 0x800) {
        if (out_size < 3) return -1;
        out[0] = (char)(0xc0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3f));
        out[2] = '\0';
        return 2;
    }
    if (out_size < 4) return -1;
    out[0] = (char)(0xe0 | (cp >> 12));
    out[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
    out[2] = (char)(0x80 | (cp & 0x3f));
    out[3] = '\0';
    return 3;
}

static int decode_utf8_one(const char **cursor, uint32_t *cp) {
    const unsigned char *p = (const unsigned char *)*cursor;
    if (!*p) return 0;
    uint32_t value = 0;
    int extra = 0;
    if (*p < 0x80) value = *p;
    else if ((*p & 0xe0) == 0xc0) { value = *p & 0x1f; extra = 1; if (value < 2) return -1; }
    else if ((*p & 0xf0) == 0xe0) { value = *p & 0x0f; extra = 2; }
    else if ((*p & 0xf8) == 0xf0) { value = *p & 0x07; extra = 3; }
    else return -1;
    ++p;
    for (int i = 0; i < extra; ++i) {
        if ((*p & 0xc0) != 0x80) return -1;
        value = (value << 6) | (*p++ & 0x3f);
    }
    if ((extra == 2 && value < 0x800) || (extra == 3 && value < 0x10000) ||
        value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return -1;
    *cursor = (const char *)p;
    *cp = value;
    return 1;
}

int text_edit_external_utf8(TextEdit *edit, const char *utf8) {
    if (!edit || !utf8) return 0;
    int inserted = 0;
    const char *p = utf8;
    uint32_t cp;
    while (true) {
        const char *before = p;
        int r = decode_utf8_one(&p, &cp);
        if (r == 0) break;
        if (r < 0) { p = before + 1; continue; }
        if (cp == '\n' || cp == '\r' || cp == '\t') cp = ' ';
        if (cp == ' ' && edit->chinese && edit->composition_length > 0) {
            (void)text_edit_commit_candidate(edit, edit->candidate_index);
            continue;
        }
        if (edit->chinese && is_ascii_letter(cp)) {
            if (edit->length >= edit->max_length) continue;
            append_composition_letter(edit, (char)cp);
            continue;
        }
        if (cp > 0xffff) {
            /* MRP edit strings are UCS-2BE; keep BMP characters only. */
            continue;
        }
        if (edit->composition_length > 0) (void)text_edit_commit_candidate(edit, edit->candidate_index);
        if (insert_codepoint(edit, cp)) ++inserted;
    }
    return inserted;
}

int text_edit_utf32_to_utf8(const uint32_t *text, int length, char *out, size_t out_size) {
    if (!out || out_size == 0) return -1;
    out[0] = '\0';
    size_t used = 0;
    for (int i = 0; i < length; ++i) {
        int n = append_utf8_codepoint(text[i], out + used, out_size - used);
        if (n < 0) { out[used] = '\0'; return -1; }
        used += (size_t)n;
    }
    return (int)used;
}

int text_edit_to_utf8(const TextEdit *edit, char *out, size_t out_size, bool masked) {
    if (!out || out_size == 0) return -1;
    out[0] = '\0';
    size_t used = 0;
    for (int i = 0; i < edit->length; ++i) {
        int n = append_utf8_codepoint(masked ? 0x2022 : edit->text[i], out + used, out_size - used);
        if (n < 0) { out[used] = '\0'; return -1; }
        used += (size_t)n;
    }
    return (int)used;
}

int text_edit_decode_ucs2be(const uint8_t *src, size_t max_bytes,
                            uint32_t *out, int out_capacity) {
    if (!src || !out || out_capacity <= 0) return 0;
    int count = 0;
    for (size_t i = 0; i + 1 < max_bytes && count < out_capacity; i += 2) {
        uint32_t cp = ((uint32_t)src[i] << 8) | src[i + 1];
        if (cp == 0) break;
        out[count++] = cp;
    }
    return count;
}

size_t text_edit_encode_ucs2be(const uint32_t *text, int length, uint8_t *out, size_t out_size) {
    if (!out || out_size < 2) return 0;
    size_t used = 0;
    for (int i = 0; i < length && used + 2 < out_size; ++i) {
        uint32_t cp = text[i];
        if (cp > 0xffff || (cp >= 0xd800 && cp <= 0xdfff)) cp = '?';
        out[used++] = (uint8_t)(cp >> 8);
        out[used++] = (uint8_t)(cp & 0xff);
    }
    if (used + 2 > out_size) used = out_size - 2;
    out[used++] = 0;
    out[used++] = 0;
    return used;
}
