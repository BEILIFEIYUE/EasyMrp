#ifndef EASYMRP_TEXT_EDIT_H
#define EASYMRP_TEXT_EDIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TEXT_EDIT_MAX_CODEPOINTS 256
#define TEXT_EDIT_MAX_COMPOSITION 12
#define TEXT_EDIT_ROWS 5
#define TEXT_EDIT_COLS 10

enum {
    TEXT_EDIT_ANY = 0,      /* MR_EDIT_ANY */
    TEXT_EDIT_NUMERIC = 1,  /* MR_EDIT_NUMERIC */
    TEXT_EDIT_PASSWORD = 2, /* MR_EDIT_PASSWORD */
    TEXT_EDIT_ALPHA = 3     /* MR_EDIT_ALPHA */
};

typedef enum {
    TEXT_EDIT_ACTION_SHIFT = 0,
    TEXT_EDIT_ACTION_SYMBOLS,
    TEXT_EDIT_ACTION_SPACE,
    TEXT_EDIT_ACTION_BACKSPACE,
    TEXT_EDIT_ACTION_DONE
} TextEditAction;

typedef struct TextEdit {
    uint32_t text[TEXT_EDIT_MAX_CODEPOINTS];
    int length;
    int max_length;
    int kind;
    char composition[TEXT_EDIT_MAX_COMPOSITION + 1];
    int composition_length;
    int candidate_index;
    bool chinese;
    bool shift;
    bool symbols;
    int row;
    int col;
} TextEdit;

void text_edit_init(TextEdit *edit, int kind, int max_length,
                    const uint32_t *initial, int initial_length);
bool text_edit_accepts(const TextEdit *edit, uint32_t codepoint);
int text_edit_candidates(const TextEdit *edit, const uint16_t **candidates);
void text_edit_navigate(TextEdit *edit, int dx, int dy);
void text_edit_cycle_candidate(TextEdit *edit, int direction);
bool text_edit_commit_candidate(TextEdit *edit, int index);
bool text_edit_activate(TextEdit *edit);
bool text_edit_submit(TextEdit *edit);
void text_edit_backspace(TextEdit *edit);
void text_edit_toggle_language(TextEdit *edit);
int text_edit_external_utf8(TextEdit *edit, const char *utf8);
bool text_edit_char_at(const TextEdit *edit, int row, int col, char *out);
TextEditAction text_edit_action_at(int col);

int text_edit_to_utf8(const TextEdit *edit, char *out, size_t out_size, bool masked);
int text_edit_utf32_to_utf8(const uint32_t *text, int length, char *out, size_t out_size);
int text_edit_decode_ucs2be(const uint8_t *src, size_t max_bytes,
                            uint32_t *out, int out_capacity);
size_t text_edit_encode_ucs2be(const uint32_t *text, int length, uint8_t *out, size_t out_size);

#endif
