#ifndef EASYMRP_LOGIC_H
#define EASYMRP_LOGIC_H

#include "settings.h"

#define LOGIC_MAX_EFFECTS 64
#define LIBRARY_TAB_COUNT 3

typedef enum LibraryTab {
    LIBRARY_TAB_ALL = 0,
    LIBRARY_TAB_FAVORITES,
    LIBRARY_TAB_HISTORY
} LibraryTab;

/* Auto-repeat while a D-pad direction is held on the library screen. */
#define LIBRARY_REPEAT_DELAY_MS 400u
#define LIBRARY_REPEAT_RAMP_MS 3000u
#define LIBRARY_REPEAT_SLOW_MS 160u
#define LIBRARY_REPEAT_FAST_MS 40u

typedef enum AppScreen {
    APP_SCREEN_LIBRARY = 0,
    APP_SCREEN_RUNNING = 1
} AppScreen;

typedef enum OverlayKind {
    OVERLAY_NONE = 0,
    OVERLAY_ROOT_MENU,
    OVERLAY_DISPLAY_SETTINGS,
    OVERLAY_MAPPING_LIST,
    OVERLAY_MAPPING_PICKER,
    OVERLAY_CONFIRM_EXIT_GAME,
    OVERLAY_CONFIRM_EXIT_APP,
    OVERLAY_CONFIRM_HOME,
    OVERLAY_PROGRAM_MENU,
    OVERLAY_PROGRAM_SORT,
    OVERLAY_CONFIRM_DELETE_PROGRAM,
    OVERLAY_CONFIRM_CLEAR_HISTORY
} OverlayKind;

typedef enum LogicEffectKind {
    LOGIC_EFFECT_LOAD_PROGRAM = 1,
    LOGIC_EFFECT_EXIT_GAME,
    LOGIC_EFFECT_EXIT_APP,
    LOGIC_EFFECT_SAVE_SETTINGS,
    LOGIC_EFFECT_MRP_EVENT,
    LOGIC_EFFECT_REFRESH_PROGRAMS,
    LOGIC_EFFECT_SET_FAVORITE,       /* value: 1 add, 0 remove */
    LOGIC_EFFECT_SET_PROGRAM_SORT,   /* value: ProgramSortMode */
    LOGIC_EFFECT_DELETE_PROGRAM,     /* value: program index */
    LOGIC_EFFECT_SET_LIBRARY_TAB,    /* value: LibraryTab */
    LOGIC_EFFECT_LIBRARY_PAGE,       /* value: -1 previous page, +1 next page */
    LOGIC_EFFECT_CLEAR_HISTORY
} LogicEffectKind;

typedef struct LogicEffect {
    LogicEffectKind kind;
    int value;      /* LOAD_PROGRAM: index; MRP_EVENT: MR_KEY_* code */
    int pressed;    /* MRP_EVENT: 1 press, 0 release */
} LogicEffect;

typedef struct LogicEffects {
    int count;
    LogicEffect items[LOGIC_MAX_EFFECTS];
} LogicEffects;

/* A pure state machine.  SDL input, rendering, the VFS and the ARM runtime are
 * all outside this file, so every required menu rule can be unit-tested. */
typedef struct AppLogic {
    Settings *settings;
    int screen;                 /* AppScreen */
    int overlay;                /* OverlayKind */
    int root_focus;             /* 0 display, 1 mapping, 2 exit */
    int display_focus;          /* 0 position, 1 mode, 2 orientation */
    int mapping_focus;          /* source index */
    int picker_focus;           /* target choice, including MRP_TARGET_NONE */
    int program_count;
    int program_focus;
    int program_menu_focus;
    int program_sort_focus;
    int root_item_count;        /* 3 */
    int library_tab;            /* LibraryTab */
    bool pad_down[PAD_COUNT];
    bool mapped_source_down[MAP_SOURCE_COUNT];
    unsigned int source_order[MAP_SOURCE_COUNT];
    unsigned int next_source_order;
    int target_refs[MRP_TARGET_COUNT];
    unsigned int target_order[MRP_TARGET_COUNT];
} AppLogic;

void logic_init(AppLogic *logic, Settings *settings, int program_count, bool running);
void logic_set_library(AppLogic *logic, int program_count);
void logic_set_running(AppLogic *logic);
void logic_update_program_count(AppLogic *logic, int program_count);
void logic_move_program_focus(AppLogic *logic, int delta);
void logic_handle_button(AppLogic *logic, int pad, bool pressed, LogicEffects *effects);
int logic_mapping_visible_first(const AppLogic *logic, int visible_rows);
int logic_picker_visible_first(const AppLogic *logic, int visible_rows);
int logic_mapping_count(void);
int logic_picker_count(void);
unsigned int logic_library_repeat_interval_ms(unsigned int held_ms);
/* Applies Gizlet OS's GIZLET_SWAP_AB convention before any menu or MRP rule
 * sees the physical input.  Only A and B trade places; all other controls are
 * unchanged.  Pass the result to logic_handle_button(). */
int logic_effective_pad(int pad, bool swap_ab);
/* SDL labels south as A and east as B.  After the Gizlet OS update the
 * Gizlet button baseline follows the same A/B labels, so they pass through
 * unchanged (GIZLET_SWAP_AB is still applied once afterwards). */
int logic_sdl_ab_to_pad(bool sdl_button_a);

#endif
