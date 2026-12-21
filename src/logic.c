#include "logic.h"

#include <string.h>

/* MRP keypad codes, mirrored from header/types.h so this module can be tested
 * as plain C without pulling in the emulator headers. */
enum {
    LOGIC_MR_KEY_0 = 0, LOGIC_MR_KEY_1, LOGIC_MR_KEY_2, LOGIC_MR_KEY_3, LOGIC_MR_KEY_4,
    LOGIC_MR_KEY_5, LOGIC_MR_KEY_6, LOGIC_MR_KEY_7, LOGIC_MR_KEY_8, LOGIC_MR_KEY_9,
    LOGIC_MR_KEY_STAR, LOGIC_MR_KEY_POUND, LOGIC_MR_KEY_UP, LOGIC_MR_KEY_DOWN,
    LOGIC_MR_KEY_LEFT, LOGIC_MR_KEY_RIGHT, LOGIC_MR_KEY_POWER, LOGIC_MR_KEY_SOFTLEFT,
    LOGIC_MR_KEY_SOFTRIGHT, LOGIC_MR_KEY_SEND, LOGIC_MR_KEY_SELECT
};

static const int target_to_mrp_key[MRP_TARGET_COUNT] = {
    [MRP_TARGET_SOFTLEFT] = LOGIC_MR_KEY_SOFTLEFT,
    [MRP_TARGET_SOFTRIGHT] = LOGIC_MR_KEY_SOFTRIGHT,
    [MRP_TARGET_OK] = LOGIC_MR_KEY_SELECT,
    [MRP_TARGET_UP] = LOGIC_MR_KEY_UP,
    [MRP_TARGET_DOWN] = LOGIC_MR_KEY_DOWN,
    [MRP_TARGET_LEFT] = LOGIC_MR_KEY_LEFT,
    [MRP_TARGET_RIGHT] = LOGIC_MR_KEY_RIGHT,
    [MRP_TARGET_KEY_0] = LOGIC_MR_KEY_0,
    [MRP_TARGET_KEY_1] = LOGIC_MR_KEY_1,
    [MRP_TARGET_KEY_2] = LOGIC_MR_KEY_2,
    [MRP_TARGET_KEY_3] = LOGIC_MR_KEY_3,
    [MRP_TARGET_KEY_4] = LOGIC_MR_KEY_4,
    [MRP_TARGET_KEY_5] = LOGIC_MR_KEY_5,
    [MRP_TARGET_KEY_6] = LOGIC_MR_KEY_6,
    [MRP_TARGET_KEY_7] = LOGIC_MR_KEY_7,
    [MRP_TARGET_KEY_8] = LOGIC_MR_KEY_8,
    [MRP_TARGET_KEY_9] = LOGIC_MR_KEY_9,
    [MRP_TARGET_STAR] = LOGIC_MR_KEY_STAR,
    [MRP_TARGET_POUND] = LOGIC_MR_KEY_POUND,
};
static void add_effect(LogicEffects *effects, LogicEffectKind kind, int value, int pressed) {
    if (!effects || effects->count >= LOGIC_MAX_EFFECTS) return;
    effects->items[effects->count].kind = kind;
    effects->items[effects->count].value = value;
    effects->items[effects->count].pressed = pressed;
    effects->count++;
}

static int wrap_index(int value, int count) {
    if (count <= 0) return 0;
    value %= count;
    if (value < 0) value += count;
    return value;
}

static int target_mrp_key(int target) {
    if (target < 0 || target >= MRP_TARGET_COUNT) return -1;
    return target_to_mrp_key[target];
}

static void release_all_mrp(AppLogic *logic, LogicEffects *effects) {
    for (int target = 0; target < MRP_TARGET_COUNT; ++target) {
        if (logic->target_refs[target] > 0) {
            int key = target_mrp_key(target);
            if (key >= 0) add_effect(effects, LOGIC_EFFECT_MRP_EVENT, key, 0);
        }
        logic->target_refs[target] = 0;
    }
    memset(logic->mapped_source_down, 0, sizeof(logic->mapped_source_down));
    memset(logic->source_order, 0, sizeof(logic->source_order));
    memset(logic->target_order, 0, sizeof(logic->target_order));
    logic->next_source_order = 0;
}

/*
 * Recompute the complete set of MRP targets from the physical buttons that
 * are still held in gameplay.  The old implementation cleared an overridden
 * source permanently, so releasing the new conflicting direction did not
 * bring the still-held direction back.  Here every state is derived from the
 * held set + press order:
 *   - same target: one MRP key, reference counted by eligible sources;
 *   - orthogonal directions (DOWN+RIGHT): both targets active;
 *   - opposite directions (LEFT vs RIGHT): the most recently pressed held
 *     direction is active; if it is released while the older one is still
 *     held, the older direction becomes active again automatically;
 *   - single-key guests that drop an older held key when a newer key is
 *     pressed get that older key pressed again when the newer key is
 *     released.  Only the most recent still-held older target is re-sent,
 *     so a single-active-key game lands on the right key without spurious
 *     presses of even older keys (for example OK + DOWN/RIGHT);
 *   - never synthesize extra buttons: only real mapped targets are sent.
 *     D-pad/stick diagonals hold their two mapped direction keys; keys such
 *     as 1/3/7/9, softkeys, OK, star/hash/0 are never generated automatically.
 */
static unsigned int direction_group_newest(const int *refs, const unsigned int *order,
                                            const int *targets, int count) {
    unsigned int newest = 0;
    for (int i = 0; i < count; ++i) {
        int target = targets[i];
        if (refs[target] > 0 && order[target] > newest) newest = order[target];
    }
    return newest;
}

static void clear_direction_group(int *refs, const int *targets, int count) {
    for (int i = 0; i < count; ++i) refs[targets[i]] = 0;
}

static void recompute_program_targets(AppLogic *logic, LogicEffects *effects,
                                      bool allow_restore) {
    int next_refs[MRP_TARGET_COUNT] = {0};
    unsigned int newest_order[MRP_TARGET_COUNT] = {0};
    for (int source = 0; source < MAP_SOURCE_COUNT; ++source) {
        if (!logic->mapped_source_down[source] || !logic->settings) continue;
        int target = logic->settings->mapping[source];
        if (target < 0 || target >= MRP_TARGET_COUNT) continue;
        ++next_refs[target];
        if (logic->source_order[source] > newest_order[target]) {
            newest_order[target] = logic->source_order[source];
        }
    }

    /* Cardinal direction groups include both arrow targets and the historic
     * keypad movement keys: 2=up, 8=down, 4=left, 6=right.  Opposing groups
     * on one axis use newest-press priority across arrows and keypad alike. */
    static const int up_targets[] = {MRP_TARGET_UP, MRP_TARGET_KEY_2};
    static const int down_targets[] = {MRP_TARGET_DOWN, MRP_TARGET_KEY_8};
    static const int left_targets[] = {MRP_TARGET_LEFT, MRP_TARGET_KEY_4};
    static const int right_targets[] = {MRP_TARGET_RIGHT, MRP_TARGET_KEY_6};
    unsigned int up_order = direction_group_newest(next_refs, newest_order,
                                                   up_targets, 2);
    unsigned int down_order = direction_group_newest(next_refs, newest_order,
                                                     down_targets, 2);
    unsigned int left_order = direction_group_newest(next_refs, newest_order,
                                                     left_targets, 2);
    unsigned int right_order = direction_group_newest(next_refs, newest_order,
                                                      right_targets, 2);
    if (up_order && down_order) {
        if (up_order > down_order) {
            clear_direction_group(next_refs, down_targets, 2);
            down_order = 0;
        } else {
            clear_direction_group(next_refs, up_targets, 2);
            up_order = 0;
        }
    }
    if (left_order && right_order) {
        if (left_order > right_order) {
            clear_direction_group(next_refs, right_targets, 2);
            right_order = 0;
        } else {
            clear_direction_group(next_refs, left_targets, 2);
            left_order = 0;
        }
    }

    bool deactivated = false;
    unsigned int deactivated_order = 0;
    /* Releases first, then presses: a conflicting change always ends with the
     * newly active direction pressed last, as the guest expects. */
    for (int target = 0; target < MRP_TARGET_COUNT; ++target) {
        if (logic->target_refs[target] > 0 && next_refs[target] == 0) {
            int key = target_mrp_key(target);
            if (key >= 0) add_effect(effects, LOGIC_EFFECT_MRP_EVENT, key, 0);
            deactivated = true;
            if (logic->target_order[target] > deactivated_order) {
                deactivated_order = logic->target_order[target];
            }
        }
    }

    bool press_target[MRP_TARGET_COUNT] = {false};
    for (int target = 0; target < MRP_TARGET_COUNT; ++target) {
        if (logic->target_refs[target] == 0 && next_refs[target] > 0) {
            press_target[target] = true;
        }
    }
    if (allow_restore && deactivated && deactivated_order > 0) {
        /* A game that only remembers the latest key has forgotten older
         * held keys.  The most recently pressed key that is still held at or
         * below the released stack-top order is the one that should now be
         * active; re-send its press. */
        int restore_target = -1;
        unsigned int best = 0;
        for (int target = 0; target < MRP_TARGET_COUNT; ++target) {
            if (next_refs[target] == 0 || newest_order[target] > deactivated_order) continue;
            bool better = restore_target < 0 || newest_order[target] > best;
            if (better) {
                restore_target = target;
                best = newest_order[target];
            }
        }
        if (restore_target >= 0 && logic->target_refs[restore_target] > 0) {
            press_target[restore_target] = true;
        }
    }

    /* Press oldest first so the freshest held key is the last event seen by
     * a game that only keeps one active key. */
    bool emitted[MRP_TARGET_COUNT] = {false};
    for (;;) {
        int pick = -1;
        unsigned int pick_order = 0;
        for (int target = 0; target < MRP_TARGET_COUNT; ++target) {
            if (!press_target[target] || emitted[target]) continue;
            bool better = pick < 0 || newest_order[target] < pick_order;
            if (better) {
                pick = target;
                pick_order = newest_order[target];
            }
        }
        if (pick < 0) break;
        emitted[pick] = true;
        int key = target_mrp_key(pick);
        if (key >= 0) add_effect(effects, LOGIC_EFFECT_MRP_EVENT, key, 1);
    }
    for (int target = 0; target < MRP_TARGET_COUNT; ++target) {
        logic->target_refs[target] = next_refs[target];
        logic->target_order[target] = next_refs[target] > 0 ? newest_order[target] : 0;
    }
}

static void program_press(AppLogic *logic, int pad, LogicEffects *effects) {
    if (pad < 0 || pad >= MAP_SOURCE_COUNT || logic->mapped_source_down[pad]) return;
    logic->mapped_source_down[pad] = true;
    if (++logic->next_source_order == 0) ++logic->next_source_order;
    logic->source_order[pad] = logic->next_source_order;
    recompute_program_targets(logic, effects, false);
}

static void program_release(AppLogic *logic, int pad, LogicEffects *effects) {
    if (pad < 0 || pad >= MAP_SOURCE_COUNT || !logic->mapped_source_down[pad]) return;
    logic->mapped_source_down[pad] = false;
    logic->source_order[pad] = 0;
    recompute_program_targets(logic, effects, true);
}

void logic_init(AppLogic *logic, Settings *settings, int program_count, bool running) {
    if (!logic) return;
    memset(logic, 0, sizeof(*logic));
    logic->settings = settings;
    logic->screen = running ? APP_SCREEN_RUNNING : APP_SCREEN_LIBRARY;
    logic->overlay = OVERLAY_NONE;
    logic->program_count = program_count > 0 ? program_count : 0;
    logic->program_focus = 0;
    logic->root_item_count = 3;
}

void logic_set_library(AppLogic *logic, int program_count) {
    if (!logic) return;
    logic->screen = APP_SCREEN_LIBRARY;
    logic->overlay = OVERLAY_NONE;
    logic->program_count = program_count > 0 ? program_count : 0;
    if (logic->program_focus >= logic->program_count) logic->program_focus = logic->program_count > 0 ? logic->program_count - 1 : 0;
    release_all_mrp(logic, NULL);
    /* Keep physical button-down state across the mode switch.  The A press
     * that confirms a menu exit is still held when the library appears (and
     * its release has not arrived yet); clearing pad_down here would let a
     * duplicate/continued button-down event act as a fresh library A press
     * and immediately relaunch the intercepted program.  Releases clear the
     * flags normally, so held library buttons stay inactive until re-pressed. */
}

void logic_set_running(AppLogic *logic) {
    if (!logic) return;
    logic->screen = APP_SCREEN_RUNNING;
    logic->overlay = OVERLAY_NONE;
    release_all_mrp(logic, NULL);
    /* As in logic_set_library(): consume the matching release instead of
     * forgetting that the launch button is still physically held. */
}

void logic_update_program_count(AppLogic *logic, int program_count) {
    if (!logic) return;
    logic->program_count = program_count > 0 ? program_count : 0;
    if (logic->program_focus >= logic->program_count) logic->program_focus = logic->program_count > 0 ? logic->program_count - 1 : 0;
}

void logic_move_program_focus(AppLogic *logic, int delta) {
    if (!logic || logic->program_count <= 0) return;
    logic->program_focus = wrap_index(logic->program_focus + delta, logic->program_count);
}

int logic_mapping_count(void) { return MAP_SOURCE_COUNT; }
int logic_picker_count(void) { return MRP_TARGET_CHOICE_COUNT; }

unsigned int logic_library_repeat_interval_ms(unsigned int held_ms) {
    if (held_ms >= LIBRARY_REPEAT_RAMP_MS) return LIBRARY_REPEAT_FAST_MS;
    if (held_ms <= LIBRARY_REPEAT_DELAY_MS) return LIBRARY_REPEAT_SLOW_MS;
    unsigned int elapsed = held_ms - LIBRARY_REPEAT_DELAY_MS;
    unsigned int span = LIBRARY_REPEAT_RAMP_MS - LIBRARY_REPEAT_DELAY_MS;
    unsigned int drop = (unsigned int)(((unsigned long long)(LIBRARY_REPEAT_SLOW_MS - LIBRARY_REPEAT_FAST_MS) * elapsed) / span);
    return LIBRARY_REPEAT_SLOW_MS - drop;
}

int logic_effective_pad(int pad, bool swap_ab) {
    if (!swap_ab) return pad;
    if (pad == PAD_A) return PAD_B;
    if (pad == PAD_B) return PAD_A;
    return pad;
}

int logic_sdl_ab_to_pad(bool sdl_button_a) {
    /* Gizlet OS update: the controller's A/B labels now follow SDL's
     * standard (south=A, east=B) for the emulator body and menus. */
    return sdl_button_a ? PAD_A : PAD_B;
}

int logic_mapping_visible_first(const AppLogic *logic, int visible_rows) {
    if (!logic || visible_rows <= 0) return 0;
    int first = logic->mapping_focus - visible_rows / 2;
    if (first < 0) first = 0;
    if (first + visible_rows > MAP_SOURCE_COUNT) first = MAP_SOURCE_COUNT - visible_rows;
    if (first < 0) first = 0;
    return first;
}

int logic_picker_visible_first(const AppLogic *logic, int visible_rows) {
    if (!logic || visible_rows <= 0) return 0;
    int first = logic->picker_focus - visible_rows / 2;
    if (first < 0) first = 0;
    if (first + visible_rows > MRP_TARGET_CHOICE_COUNT) first = MRP_TARGET_CHOICE_COUNT - visible_rows;
    if (first < 0) first = 0;
    return first;
}

static void toggle_overlay_from_select(AppLogic *logic, LogicEffects *effects) {
    if (logic->overlay == OVERLAY_ROOT_MENU) {
        logic->overlay = OVERLAY_NONE;
        return;
    }
    release_all_mrp(logic, effects);
    logic->overlay = OVERLAY_ROOT_MENU;
    logic->root_focus = 0;
}

static void start_pressed(AppLogic *logic, LogicEffects *effects) {
    /* START asks whether to leave the running MRP and go back to the
     * library/home page.  It never reinitialises the VM: a restart used to
     * leave the emulator frozen, so that path has been removed entirely. */
    if (logic->screen != APP_SCREEN_RUNNING) return;
    if (logic->overlay == OVERLAY_CONFIRM_HOME) return;
    release_all_mrp(logic, effects);
    logic->overlay = OVERLAY_CONFIRM_HOME;
}

static void change_display_setting(AppLogic *logic, int display_focus, int difference, LogicEffects *effects) {
    if (!logic->settings) return;
    settings_cycle(logic->settings, display_focus, difference);
    add_effect(effects, LOGIC_EFFECT_SAVE_SETTINGS, 0, 0);
}

static void handle_root(AppLogic *logic, int pad, LogicEffects *effects) {
    (void)effects;
    if (pad == PAD_DPAD_UP) logic->root_focus = wrap_index(logic->root_focus - 1, 3);
    else if (pad == PAD_DPAD_DOWN) logic->root_focus = wrap_index(logic->root_focus + 1, 3);
    else if (pad == PAD_B) logic->overlay = OVERLAY_NONE;
    else if (pad == PAD_A) {
        if (logic->root_focus == 0) logic->overlay = OVERLAY_DISPLAY_SETTINGS;
        else if (logic->root_focus == 1) logic->overlay = OVERLAY_MAPPING_LIST;
        else if (logic->root_focus == 2) {
            logic->overlay = logic->screen == APP_SCREEN_RUNNING ? OVERLAY_CONFIRM_EXIT_GAME : OVERLAY_CONFIRM_EXIT_APP;
        }
    }
}

static void handle_display(AppLogic *logic, int pad, LogicEffects *effects) {
    if (pad == PAD_DPAD_UP) logic->display_focus = wrap_index(logic->display_focus - 1, DISPLAY_FIELD_COUNT);
    else if (pad == PAD_DPAD_DOWN) logic->display_focus = wrap_index(logic->display_focus + 1, DISPLAY_FIELD_COUNT);
    else if (pad == PAD_DPAD_LEFT) change_display_setting(logic, logic->display_focus, -1, effects);
    else if (pad == PAD_DPAD_RIGHT || pad == PAD_A) change_display_setting(logic, logic->display_focus, 1, effects);
    else if (pad == PAD_B) logic->overlay = OVERLAY_ROOT_MENU;
}

static void open_mapping_picker(AppLogic *logic) {
    int current = settings_selected_mapping(logic->settings, logic->mapping_focus);
    logic->picker_focus = current == MRP_TARGET_NONE ? MRP_TARGET_NONE : current;
    logic->overlay = OVERLAY_MAPPING_PICKER;
}

static void handle_mapping(AppLogic *logic, int pad, LogicEffects *effects) {
    if (pad == PAD_DPAD_UP) logic->mapping_focus = wrap_index(logic->mapping_focus - 1, MAP_SOURCE_COUNT);
    else if (pad == PAD_DPAD_DOWN) logic->mapping_focus = wrap_index(logic->mapping_focus + 1, MAP_SOURCE_COUNT);
    else if (pad == PAD_A) open_mapping_picker(logic);
    else if (pad == PAD_X) {
        settings_reset_mappings(logic->settings);
        add_effect(effects, LOGIC_EFFECT_SAVE_SETTINGS, 0, 0);
    } else if (pad == PAD_B) logic->overlay = OVERLAY_ROOT_MENU;
}

static void handle_picker(AppLogic *logic, int pad, LogicEffects *effects) {
    if (pad == PAD_DPAD_UP) logic->picker_focus = wrap_index(logic->picker_focus - 1, MRP_TARGET_CHOICE_COUNT);
    else if (pad == PAD_DPAD_DOWN) logic->picker_focus = wrap_index(logic->picker_focus + 1, MRP_TARGET_CHOICE_COUNT);
    else if (pad == PAD_A) {
        settings_set_mapping(logic->settings, logic->mapping_focus, logic->picker_focus);
        add_effect(effects, LOGIC_EFFECT_SAVE_SETTINGS, 0, 0);
        logic->overlay = OVERLAY_MAPPING_LIST;
    } else if (pad == PAD_B) logic->overlay = OVERLAY_MAPPING_LIST;
}

#define PROGRAM_MENU_ITEMS 5

static void handle_program_menu(AppLogic *logic, int pad, LogicEffects *effects) {
    if (pad == PAD_DPAD_UP) {
        logic->program_menu_focus = wrap_index(logic->program_menu_focus - 1, PROGRAM_MENU_ITEMS);
    } else if (pad == PAD_DPAD_DOWN) {
        logic->program_menu_focus = wrap_index(logic->program_menu_focus + 1, PROGRAM_MENU_ITEMS);
    } else if (pad == PAD_B) {
        logic->overlay = OVERLAY_NONE;
    } else if (pad == PAD_A) {
        switch (logic->program_menu_focus) {
            case 0: /* Add favourite */
            case 1: /* Remove favourite */
                if (logic->program_count > 0) {
                    add_effect(effects, LOGIC_EFFECT_SET_FAVORITE,
                               logic->program_menu_focus == 0 ? 1 : 0, 0);
                    logic->overlay = OVERLAY_NONE;
                }
                break;
            case 2: /* Sort order submenu */
                logic->program_sort_focus = logic->settings && settings_valid_sort_mode(logic->settings->sort_mode)
                                                ? logic->settings->sort_mode : PROGRAM_SORT_NAME_ASC;
                logic->overlay = OVERLAY_PROGRAM_SORT;
                break;
            case 3: /* Delete the focused MRP (one more confirmation) */
                if (logic->program_count > 0) logic->overlay = OVERLAY_CONFIRM_DELETE_PROGRAM;
                break;
            default: /* Return */
                logic->overlay = OVERLAY_NONE;
                break;
        }
    }
}

static void handle_program_sort(AppLogic *logic, int pad, LogicEffects *effects) {
    if (pad == PAD_DPAD_UP) {
        logic->program_sort_focus = wrap_index(logic->program_sort_focus - 1, PROGRAM_SORT_COUNT);
    } else if (pad == PAD_DPAD_DOWN) {
        logic->program_sort_focus = wrap_index(logic->program_sort_focus + 1, PROGRAM_SORT_COUNT);
    } else if (pad == PAD_A) {
        int mode = logic->program_sort_focus;
        if (!settings_valid_sort_mode(mode)) mode = PROGRAM_SORT_NAME_ASC;
        if (logic->settings) logic->settings->sort_mode = mode;
        add_effect(effects, LOGIC_EFFECT_SET_PROGRAM_SORT, mode, 0);
        add_effect(effects, LOGIC_EFFECT_SAVE_SETTINGS, 0, 0);
        logic->overlay = OVERLAY_NONE;
    } else if (pad == PAD_B) {
        logic->overlay = OVERLAY_PROGRAM_MENU;
    }
}

static void handle_delete_program_confirm(AppLogic *logic, int pad, LogicEffects *effects) {
    if (pad == PAD_A) {
        if (logic->program_count > 0) {
            add_effect(effects, LOGIC_EFFECT_DELETE_PROGRAM, logic->program_focus, 0);
        }
        logic->overlay = OVERLAY_NONE;
    } else if (pad == PAD_B) {
        logic->overlay = OVERLAY_PROGRAM_MENU;
    }
}

static void handle_ui_press(AppLogic *logic, int pad, LogicEffects *effects) {
    switch (logic->overlay) {
        case OVERLAY_ROOT_MENU:
            handle_root(logic, pad, effects);
            break;
        case OVERLAY_DISPLAY_SETTINGS:
            handle_display(logic, pad, effects);
            break;
        case OVERLAY_MAPPING_LIST:
            handle_mapping(logic, pad, effects);
            break;
        case OVERLAY_MAPPING_PICKER:
            handle_picker(logic, pad, effects);
            break;
        case OVERLAY_CONFIRM_EXIT_GAME:
            if (pad == PAD_A) {
                logic->overlay = OVERLAY_NONE;
                add_effect(effects, LOGIC_EFFECT_EXIT_GAME, 0, 0);
            } else if (pad == PAD_B) logic->overlay = OVERLAY_ROOT_MENU;
            break;
        case OVERLAY_CONFIRM_EXIT_APP:
            if (pad == PAD_A) {
                logic->overlay = OVERLAY_NONE;
                add_effect(effects, LOGIC_EFFECT_EXIT_APP, 0, 0);
            } else if (pad == PAD_B) logic->overlay = OVERLAY_ROOT_MENU;
            break;
        case OVERLAY_CONFIRM_HOME:
            if (pad == PAD_A) {
                logic->overlay = OVERLAY_NONE;
                add_effect(effects, LOGIC_EFFECT_EXIT_GAME, 0, 0);
            } else if (pad == PAD_B) {
                /* Cancel and continue running with no overlay. */
                logic->overlay = OVERLAY_NONE;
            }
            break;
        case OVERLAY_PROGRAM_MENU:
            handle_program_menu(logic, pad, effects);
            break;
        case OVERLAY_PROGRAM_SORT:
            handle_program_sort(logic, pad, effects);
            break;
        case OVERLAY_CONFIRM_DELETE_PROGRAM:
            handle_delete_program_confirm(logic, pad, effects);
            break;
        case OVERLAY_CONFIRM_CLEAR_HISTORY:
            if (pad == PAD_A) {
                logic->overlay = OVERLAY_NONE;
                add_effect(effects, LOGIC_EFFECT_CLEAR_HISTORY, 0, 0);
            } else if (pad == PAD_B) {
                logic->overlay = OVERLAY_NONE;
            }
            break;
        default:
            break;
    }
}

void logic_handle_button(AppLogic *logic, int pad, bool pressed, LogicEffects *effects) {
    if (!logic || pad < 0 || pad >= PAD_COUNT) return;
    if (effects) memset(effects, 0, sizeof(*effects));
    bool was_down = logic->pad_down[pad];
    if (pressed) {
        if (was_down) return;
        logic->pad_down[pad] = true;
        if (pad == PAD_SELECT) {
            toggle_overlay_from_select(logic, effects);
            return;
        }
        if (pad == PAD_START) {
            start_pressed(logic, effects);
            return;
        }
        if (logic->overlay != OVERLAY_NONE) {
            handle_ui_press(logic, pad, effects);
            return;
        }
        if (logic->screen == APP_SCREEN_RUNNING) {
            program_press(logic, pad, effects);
            return;
        }
        if (pad == PAD_X) {
            if (logic->library_tab == LIBRARY_TAB_FAVORITES) {
                /* In Favorites, X is a one-press removal of the selected
                 * favorite (no confirmation overlay / no separate dialog). */
                if (logic->program_count > 0)
                    add_effect(effects, LOGIC_EFFECT_SET_FAVORITE, 0, 0);
            } else if (logic->library_tab == LIBRARY_TAB_HISTORY) {
                /* In History, X asks before clearing the persisted list. */
                logic->overlay = OVERLAY_CONFIRM_CLEAR_HISTORY;
            } else {
                add_effect(effects, LOGIC_EFFECT_REFRESH_PROGRAMS, 0, 0);
            }
            return;
        }
        if (pad == PAD_Y) {
            logic->overlay = OVERLAY_PROGRAM_MENU;
            logic->program_menu_focus = 0;
            return;
        }
        if (pad == PAD_L2 || pad == PAD_R2) {
            logic->library_tab = wrap_index(logic->library_tab + (pad == PAD_R2 ? 1 : -1), LIBRARY_TAB_COUNT);
            logic->program_focus = 0;
            add_effect(effects, LOGIC_EFFECT_SET_LIBRARY_TAB, logic->library_tab, 0);
            return;
        }
        if ((pad == PAD_L1 || pad == PAD_R1) && logic->program_count > 0) {
            add_effect(effects, LOGIC_EFFECT_LIBRARY_PAGE, pad == PAD_R1 ? 1 : -1, 0);
            return;
        }
        if (logic->program_count > 0) {
            if (pad == PAD_DPAD_UP) logic->program_focus = wrap_index(logic->program_focus - 1, logic->program_count);
            else if (pad == PAD_DPAD_DOWN) logic->program_focus = wrap_index(logic->program_focus + 1, logic->program_count);
            else if (pad == PAD_A) add_effect(effects, LOGIC_EFFECT_LOAD_PROGRAM, logic->program_focus, 0);
        }
        return;
    }

    if (!was_down) return;
    logic->pad_down[pad] = false;
    if (logic->overlay == OVERLAY_NONE && logic->screen == APP_SCREEN_RUNNING && pad < MAP_SOURCE_COUNT) {
        program_release(logic, pad, effects);
    }
}
