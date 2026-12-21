#ifndef EASYMRP_SETTINGS_H
#define EASYMRP_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>

/* User-facing display settings.  Keeping these as small integers makes the
 * settings file easy to validate and keeps the UI independent of SDL. */
typedef enum DisplayPosition {
    DISPLAY_POSITION_TOP = 0,
    DISPLAY_POSITION_CENTER = 1,
    DISPLAY_POSITION_BOTTOM = 2,
    DISPLAY_POSITION_COUNT = 3
} DisplayPosition;

typedef enum DisplayMode {
    DISPLAY_MODE_AUTO = 0,
    DISPLAY_MODE_NATIVE = 1,
    DISPLAY_MODE_STRETCH = 2,
    DISPLAY_MODE_INTEGER_2X = 3,
    DISPLAY_MODE_INTEGER_3X = 4,
    DISPLAY_MODE_INTEGER_4X = 5,
    DISPLAY_MODE_INTEGER_5X = 6,
    DISPLAY_MODE_INTEGER_6X = 7,
    DISPLAY_MODE_COUNT = 8
} DisplayMode;

typedef enum DisplayOrientation {
    DISPLAY_ORIENTATION_0 = 0,
    DISPLAY_ORIENTATION_90 = 1,
    DISPLAY_ORIENTATION_180 = 2,
    DISPLAY_ORIENTATION_270 = 3,
    DISPLAY_ORIENTATION_COUNT = 4
} DisplayOrientation;

#define DISPLAY_FIELD_COUNT 4

/* MRP timer/frame-rate cap.  Values other than UNLIMITED are frames per
 * second; 30 is the compatibility default for the old feature-phone games. */
typedef enum MrpFrameRate {
    MRP_FRAME_RATE_UNLIMITED = 0,
    MRP_FRAME_RATE_20 = 20,
    MRP_FRAME_RATE_30 = 30,
    MRP_FRAME_RATE_60 = 60,
    MRP_FRAME_RATE_CHOICE_COUNT = 4
} MrpFrameRate;

typedef enum ProgramSortMode {
    PROGRAM_SORT_NAME_ASC = 0,
    PROGRAM_SORT_NAME_DESC,
    PROGRAM_SORT_SIZE_ASC,
    PROGRAM_SORT_SIZE_DESC,
    PROGRAM_SORT_COUNT
} ProgramSortMode;

/* MRP keypad events a physical input can be assigned to.  These are not the
 * emulator's own UI actions: the emulator always reads D-pad, A, B, SELECT
 * and START directly.  The numeric values are the stable settings file IDs. */
typedef enum MrpTarget {
    MRP_TARGET_SOFTLEFT = 0,
    MRP_TARGET_SOFTRIGHT = 1,
    MRP_TARGET_OK = 2,
    MRP_TARGET_UP = 3,
    MRP_TARGET_DOWN = 4,
    MRP_TARGET_LEFT = 5,
    MRP_TARGET_RIGHT = 6,
    MRP_TARGET_KEY_0 = 7,
    MRP_TARGET_KEY_1 = 8,
    MRP_TARGET_KEY_2 = 9,
    MRP_TARGET_KEY_3 = 10,
    MRP_TARGET_KEY_4 = 11,
    MRP_TARGET_KEY_5 = 12,
    MRP_TARGET_KEY_6 = 13,
    MRP_TARGET_KEY_7 = 14,
    MRP_TARGET_KEY_8 = 15,
    MRP_TARGET_KEY_9 = 16,
    MRP_TARGET_STAR = 17,
    MRP_TARGET_POUND = 18,
    MRP_TARGET_COUNT = 19,
    MRP_TARGET_NONE = 19,
    MRP_TARGET_CHOICE_COUNT = 20
} MrpTarget;

/* Physical inputs that can be mapped into an MRP program.  SELECT and START
 * deliberately do not appear here: they belong to the emulator in every
 * state, including while a program is running. */
typedef enum PadButton {
    PAD_Y = 0,
    PAD_A,
    PAD_B,
    PAD_X,
    PAD_DPAD_UP,
    PAD_DPAD_DOWN,
    PAD_DPAD_LEFT,
    PAD_DPAD_RIGHT,
    PAD_LSTICK_UP,
    PAD_LSTICK_DOWN,
    PAD_LSTICK_LEFT,
    PAD_LSTICK_RIGHT,
    PAD_L3,
    PAD_L1,
    PAD_R1,
    PAD_L2,
    PAD_R2,
    PAD_RSTICK_LEFT,
    PAD_RSTICK_RIGHT,
    PAD_RSTICK_UP,
    PAD_RSTICK_DOWN,
    PAD_R3,
    PAD_SELECT,
    PAD_START,
    PAD_COUNT
} PadButton;

#define MAP_SOURCE_COUNT ((int)PAD_SELECT)
#define SETTINGS_DATA_DIR_MAX 960

typedef struct Settings {
    int position;
    int mode;
    int orientation;
    int sort_mode;
    int frame_rate;
    int mapping[MAP_SOURCE_COUNT];
    /* Empty means "not set": use /home/mythroad (device default) or the
     * workstation fallback.  A non-empty value is an absolute MRP directory. */
    char data_dir[SETTINGS_DATA_DIR_MAX];
} Settings;

void settings_defaults(Settings *settings);
bool settings_valid_position(int value);
bool settings_valid_mode(int value);
bool settings_valid_orientation(int value);
bool settings_valid_sort_mode(int value);
bool settings_valid_frame_rate(int value);
bool settings_valid_mapping(int value);

/* load applies only valid fields; anything missing or invalid keeps the
 * matching default.  It returns true when at least one setting was read. */
bool settings_load(Settings *settings, const char *path);
bool settings_save(const Settings *settings, const char *path);
void settings_cycle(Settings *settings, int field, int direction);
void settings_reset_mappings(Settings *settings);

const char *settings_position_label(int value, bool english);
const char *settings_mode_label(int value, bool english);
const char *settings_orientation_label(int value, bool english);
const char *settings_source_label(int source, bool english);
const char *settings_target_label(int target, bool english);
const char *settings_field_label(int field, bool english);
const char *settings_frame_rate_label(int value, bool english);
/* Return the effective MRP timer period after applying the FPS cap. */
unsigned int settings_mrp_period_ms(int frame_rate, unsigned int requested_ms);
int settings_selected_mapping(const Settings *settings, int source);
void settings_set_mapping(Settings *settings, int source, int target);

#endif
