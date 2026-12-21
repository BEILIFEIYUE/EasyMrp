#include "settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const int default_mapping[MAP_SOURCE_COUNT] = {
    [PAD_Y] = MRP_TARGET_SOFTLEFT,
    [PAD_A] = MRP_TARGET_SOFTRIGHT,
    [PAD_B] = MRP_TARGET_OK,
    [PAD_X] = MRP_TARGET_KEY_0,
    [PAD_DPAD_UP] = MRP_TARGET_UP,
    [PAD_DPAD_DOWN] = MRP_TARGET_DOWN,
    [PAD_DPAD_LEFT] = MRP_TARGET_LEFT,
    [PAD_DPAD_RIGHT] = MRP_TARGET_RIGHT,
    [PAD_LSTICK_UP] = MRP_TARGET_KEY_2,
    [PAD_LSTICK_DOWN] = MRP_TARGET_KEY_8,
    [PAD_LSTICK_LEFT] = MRP_TARGET_KEY_4,
    [PAD_LSTICK_RIGHT] = MRP_TARGET_KEY_6,
    [PAD_L3] = MRP_TARGET_KEY_5,
    [PAD_L1] = MRP_TARGET_KEY_1,
    [PAD_R1] = MRP_TARGET_KEY_3,
    [PAD_L2] = MRP_TARGET_KEY_7,
    [PAD_R2] = MRP_TARGET_KEY_9,
    [PAD_RSTICK_LEFT] = MRP_TARGET_STAR,
    [PAD_RSTICK_RIGHT] = MRP_TARGET_POUND,
    [PAD_RSTICK_UP] = MRP_TARGET_NONE,
    [PAD_RSTICK_DOWN] = MRP_TARGET_NONE,
    [PAD_R3] = MRP_TARGET_NONE,
};

void settings_defaults(Settings *settings) {
    if (!settings) return;
    memset(settings, 0, sizeof(*settings));
    settings->position = DISPLAY_POSITION_CENTER;
    settings->mode = DISPLAY_MODE_AUTO;
    settings->orientation = DISPLAY_ORIENTATION_0;
    settings->sort_mode = PROGRAM_SORT_NAME_ASC;
    settings->frame_rate = MRP_FRAME_RATE_30;
    settings->data_dir[0] = '\0';
    for (int i = 0; i < MAP_SOURCE_COUNT; ++i) settings->mapping[i] = default_mapping[i];
}

bool settings_valid_position(int value) {
    return value >= DISPLAY_POSITION_TOP && value < DISPLAY_POSITION_COUNT;
}
bool settings_valid_mode(int value) {
    return value >= DISPLAY_MODE_AUTO && value < DISPLAY_MODE_COUNT;
}
bool settings_valid_orientation(int value) {
    return value >= DISPLAY_ORIENTATION_0 && value < DISPLAY_ORIENTATION_COUNT;
}

bool settings_valid_sort_mode(int value) {
    return value >= 0 && value < PROGRAM_SORT_COUNT;
}

bool settings_valid_frame_rate(int value) {
    return value == MRP_FRAME_RATE_UNLIMITED || value == MRP_FRAME_RATE_20 ||
           value == MRP_FRAME_RATE_30 || value == MRP_FRAME_RATE_60;
}
bool settings_valid_mapping(int value) {
    return value >= 0 && value <= MRP_TARGET_NONE;
}

bool settings_load(Settings *settings, const char *path) {
    if (!settings) return false;
    settings_defaults(settings);
    if (!path || !*path) return false;
    FILE *file = fopen(path, "rb");
    if (!file) return false;

    bool read_any = false;
    int version = 1;
    char line[1024];
    while (fgets(line, sizeof(line), file)) {
        char *newline = strpbrk(line, "\r\n");
        if (newline) *newline = '\0';
        char *trim = line;
        while (*trim == ' ' || *trim == '\t') ++trim;
        if (!*trim || *trim == '[') continue;
        if (*trim == '#') {
            const char *marker = strstr(trim, "settings v");
            if (marker) version = atoi(marker + 10);
            continue;
        }
        char *equals = strchr(trim, '=');
        if (!equals) continue;
        *equals++ = '\0';
        char *key = trim;
        char *end = equals + strlen(equals);
        while (end > equals && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
        while (*key == ' ' || *key == '\t') ++key;
        char *key_end = key + strlen(key);
        while (key_end > key && (key_end[-1] == ' ' || key_end[-1] == '\t')) *--key_end = '\0';

        if (strcmp(key, "data_dir") == 0) {
            char *value_text = equals;
            while (*value_text == ' ' || *value_text == '\t') ++value_text;
            if (*value_text && strlen(value_text) < sizeof(settings->data_dir)) {
                snprintf(settings->data_dir, sizeof(settings->data_dir), "%s", value_text);
                read_any = true;
            }
            continue;
        }
        char *value_end = NULL;
        long value = strtol(equals, &value_end, 10);
        if (value_end == equals) continue;
        if (strcmp(key, "position") == 0 && settings_valid_position((int)value)) {
            settings->position = (int)value; read_any = true;
        } else if (strcmp(key, "mode") == 0 && settings_valid_mode((int)value)) {
            settings->mode = (int)value; read_any = true;
        } else if (strcmp(key, "orientation") == 0 && settings_valid_orientation((int)value)) {
            settings->orientation = (int)value; read_any = true;
        } else if (strcmp(key, "sort_mode") == 0 && settings_valid_sort_mode((int)value)) {
            settings->sort_mode = (int)value; read_any = true;
        } else if (strcmp(key, "frame_rate") == 0 && settings_valid_frame_rate((int)value)) {
            settings->frame_rate = (int)value; read_any = true;
        } else if (strncmp(key, "map.", 4) == 0) {
            char *index_end = NULL;
            long index = strtol(key + 4, &index_end, 10);
            if (index_end != key + 4 && *index_end == '\0' &&
                index >= 0 && index < MAP_SOURCE_COUNT && settings_valid_mapping((int)value)) {
                settings->mapping[index] = (int)value;
                read_any = true;
            }
        }
    }
    /* v1.4.0 changed the default Y/A targets.  Migrate only a file written
     * by an older version that still held the exact previous defaults
     * (Y=right softkey, A=left softkey); any other remap is user intent and
     * is left alone. */
    if (version < 2 &&
        settings->mapping[PAD_Y] == MRP_TARGET_SOFTRIGHT &&
        settings->mapping[PAD_A] == MRP_TARGET_SOFTLEFT) {
        settings->mapping[PAD_Y] = MRP_TARGET_SOFTLEFT;
        settings->mapping[PAD_A] = MRP_TARGET_SOFTRIGHT;
        read_any = true;
    }
    /* v2.0.5 gives the formerly unmapped X button the default MRP key 0.
     * Only migrate a file that still carries the old default (unmapped X);
     * a user-chosen remap is preserved. */
    if (version < 3 && settings->mapping[PAD_X] == MRP_TARGET_NONE) {
        settings->mapping[PAD_X] = MRP_TARGET_KEY_0;
        read_any = true;
    }
    fclose(file);
    return read_any;
}

bool settings_save(const Settings *settings, const char *path) {
    if (!settings || !path || !*path) return false;
    char temporary[1024];
    int written = snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    if (written < 0 || (size_t)written >= sizeof(temporary)) return false;
    FILE *file = fopen(temporary, "wb");
    if (!file) return false;

    bool ok = fprintf(file, "# EasyMrp settings v4\n") > 0;
    ok = ok && fprintf(file, "position=%d\nmode=%d\norientation=%d\nsort_mode=%d\nframe_rate=%d\n",
                       settings->position, settings->mode, settings->orientation,
                       settings->sort_mode, settings->frame_rate) > 0;
    if (ok && settings->data_dir[0]) {
        ok = fprintf(file, "data_dir=%s\n", settings->data_dir) > 0;
    }
    for (int i = 0; i < MAP_SOURCE_COUNT && ok; ++i) {
        ok = fprintf(file, "map.%d=%d\n", i, settings->mapping[i]) > 0;
    }
    if (fclose(file) != 0) ok = false;
    if (!ok) {
        remove(temporary);
        return false;
    }
    remove(path);
    if (rename(temporary, path) != 0) {
        remove(temporary);
        return false;
    }
    return true;
}

static int wrap_cycle(int value, int delta, int count) {
    value = (value + delta) % count;
    if (value < 0) value += count;
    return value;
}

void settings_cycle(Settings *settings, int field, int direction) {
    if (!settings) return;
    if (direction == 0) direction = 1;
    direction = direction > 0 ? 1 : -1;
    switch (field) {
        case 0: settings->position = wrap_cycle(settings->position, direction, DISPLAY_POSITION_COUNT); break;
        case 1: settings->mode = wrap_cycle(settings->mode, direction, DISPLAY_MODE_COUNT); break;
        case 2: settings->orientation = wrap_cycle(settings->orientation, direction, DISPLAY_ORIENTATION_COUNT); break;
        case 3: {
            static const int choices[DISPLAY_FIELD_COUNT] = {
                MRP_FRAME_RATE_20, MRP_FRAME_RATE_30, MRP_FRAME_RATE_60, MRP_FRAME_RATE_UNLIMITED
            };
            int index = 0;
            for (int i = 0; i < DISPLAY_FIELD_COUNT; ++i) {
                if (choices[i] == settings->frame_rate) { index = i; break; }
            }
            settings->frame_rate = choices[wrap_cycle(index, direction, DISPLAY_FIELD_COUNT)];
            break;
        }
        default: break;
    }
}

void settings_reset_mappings(Settings *settings) {
    if (!settings) return;
    for (int i = 0; i < MAP_SOURCE_COUNT; ++i) settings->mapping[i] = default_mapping[i];
}

const char *settings_position_label(int value, bool english) {
    static const char *zh[] = {"顶部", "居中", "底部"};
    static const char *en[] = {"Top", "Center", "Bottom"};
    if (!settings_valid_position(value)) return english ? "Invalid" : "无效";
    return english ? en[value] : zh[value];
}

const char *settings_mode_label(int value, bool english) {
    static const char *zh[] = {"自适应", "原生", "拉伸", "整数缩放 2×", "整数缩放 3×", "整数缩放 4×", "整数缩放 5×", "整数缩放 6×"};
    static const char *en[] = {"Fit", "Native", "Stretch", "Integer 2×", "Integer 3×", "Integer 4×", "Integer 5×", "Integer 6×"};
    if (!settings_valid_mode(value)) return english ? "Invalid" : "无效";
    return english ? en[value] : zh[value];
}

const char *settings_orientation_label(int value, bool english) {
    (void)english;
    static const char *labels[] = {"0°", "90°", "180°", "270°"};
    if (!settings_valid_orientation(value)) return "—";
    return labels[value];
}

const char *settings_field_label(int field, bool english) {
    static const char *zh[] = {"显示位置", "显示方式", "显示方向", "帧率"};
    static const char *en[] = {"Position", "Display mode", "Orientation", "Frame rate"};
    if (field < 0 || field >= DISPLAY_FIELD_COUNT) return "";
    return english ? en[field] : zh[field];
}

const char *settings_frame_rate_label(int value, bool english) {
    if (value == MRP_FRAME_RATE_20) return "20 FPS";
    if (value == MRP_FRAME_RATE_30) return "30 FPS";
    if (value == MRP_FRAME_RATE_60) return "60 FPS";
    if (value == MRP_FRAME_RATE_UNLIMITED) return english ? "Unlimited" : "无限制";
    return english ? "Invalid" : "无效";
}

unsigned int settings_mrp_period_ms(int frame_rate, unsigned int requested_ms) {
    if (requested_ms == 0) requested_ms = 1;
    if (frame_rate == MRP_FRAME_RATE_UNLIMITED) return requested_ms;
    if (frame_rate != MRP_FRAME_RATE_20 && frame_rate != MRP_FRAME_RATE_30 &&
        frame_rate != MRP_FRAME_RATE_60) {
        frame_rate = MRP_FRAME_RATE_30;
    }
    unsigned int frame_ms = (1000u + (unsigned int)frame_rate - 1u) / (unsigned int)frame_rate;
    return requested_ms > frame_ms ? requested_ms : frame_ms;
}

const char *settings_source_label(int source, bool english) {
    static const char *zh[MAP_SOURCE_COUNT] = {
        "Y 键", "A 键", "B 键", "X 键",
        "十字键 上", "十字键 下", "十字键 左", "十字键 右",
        "左摇杆 上", "左摇杆 下", "左摇杆 左", "左摇杆 右", "左摇杆按下",
        "L1", "R1", "L2", "R2",
        "右摇杆 左", "右摇杆 右", "右摇杆 上", "右摇杆 下", "右摇杆按下"
    };
    static const char *en[MAP_SOURCE_COUNT] = {
        "Y", "A", "B", "X",
        "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right",
        "Left Stick Up", "Left Stick Down", "Left Stick Left", "Left Stick Right", "Left Stick Press",
        "L1", "R1", "L2", "R2",
        "Right Stick Left", "Right Stick Right", "Right Stick Up", "Right Stick Down", "Right Stick Press"
    };
    if (source < 0 || source >= MAP_SOURCE_COUNT) return "";
    return english ? en[source] : zh[source];
}

const char *settings_target_label(int target, bool english) {
    static const char *zh[MRP_TARGET_CHOICE_COUNT] = {
        "左软键", "右软键", "OK 键", "方向键 上", "方向键 下", "方向键 左", "方向键 右",
        "数字键 0", "数字键 1", "数字键 2", "数字键 3", "数字键 4", "数字键 5",
        "数字键 6", "数字键 7", "数字键 8", "数字键 9", "数字键 *", "数字键 #", "未映射"
    };
    static const char *en[MRP_TARGET_CHOICE_COUNT] = {
        "Left Softkey", "Right Softkey", "OK", "Up", "Down", "Left", "Right",
        "Key 0", "Key 1", "Key 2", "Key 3", "Key 4", "Key 5",
        "Key 6", "Key 7", "Key 8", "Key 9", "Key *", "Key #", "Unmapped"
    };
    if (target < 0 || target >= MRP_TARGET_CHOICE_COUNT) return "";
    return english ? en[target] : zh[target];
}

int settings_selected_mapping(const Settings *settings, int source) {
    if (!settings || source < 0 || source >= MAP_SOURCE_COUNT) return MRP_TARGET_NONE;
    return settings->mapping[source];
}

void settings_set_mapping(Settings *settings, int source, int target) {
    if (!settings || source < 0 || source >= MAP_SOURCE_COUNT || !settings_valid_mapping(target)) return;
    settings->mapping[source] = target;
}
