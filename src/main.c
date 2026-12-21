/*
 * EasyMrp — a handheld-first front end for the vmrp Mythroad/MRP emulator.
 *
 * The ARM interpreter and MRP bridge in this directory remain a separate
 * engine: this file only loads it, forwards mapped keypad events, shows its
 * 240x320 RGB565 frames, and owns all emulator controls (SELECT, START and
 * the settings menus).  EASYMRP_PREVIEW builds the same UI without the ARM
 * runtime; that build is only for desktop capture and is never packaged.
 */
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <direct.h>
#include <io.h>
#ifndef _A_REPARSE_POINT
#define _A_REPARSE_POINT 0x0400
#endif
#define mkdir_one(path) _mkdir(path)
#define getcwd_one(buffer, size) _getcwd((buffer), (int)(size))
#define fullpath_one(buffer, size, path) _fullpath((buffer), (path), (size))
#define strcasecmp_one _stricmp
#else
#include <dirent.h>
#include <limits.h>
#include <unistd.h>
#define mkdir_one(path) mkdir((path), 0777)
#define getcwd_one(buffer, size) getcwd((buffer), (size))
#define fullpath_one(buffer, size, path) realpath((path), (buffer))
#define strcasecmp_one strcasecmp
#endif

#define SDL_MAIN_HANDLED
#include <SDL2/SDL.h>

#include "settings.h"
#include "layout.h"
#include "logic.h"
#include "program_data.h"
#include "mrp_meta.h"
#include "text_edit.h"
#include "header/graphics_engine.h"

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#ifndef EASYMRP_PREVIEW
#include "audio.h"
#include "resource_pack.h"
#include "header/vmrp.h"
#include "header/bridge.h"
#include "header/fileLib.h"
#include "header/memory.h"
#include "header/network.h"
#endif

#define EASYMRP_VERSION "0.2.4"
#define MRP_FB_WIDTH 240
#define MRP_FB_HEIGHT 320
#define MRP_FB_BYTES (MRP_FB_WIDTH * MRP_FB_HEIGHT * 2)
/* SDL streaming texture is allocated once at the maximum supported panel
 * size.  The Rust graphics driver updates/copies only the active source
 * rectangle (MRP resolutions up to 1020x1020). */
#define MRP_TEXTURE_MAX_WIDTH 1024
#define MRP_TEXTURE_MAX_HEIGHT 1024
#define MAX_PROGRAMS 128
#define MAX_PATH_LEN 1024

/* v0.2.1 path logic: the library scans these three real folders under the
 * app-save mythroad root.  MRP files found in the legacy user folders are
 * safely linked (symlinked, or copied only when the OS cannot link) into the
 * mapped destination folder on startup. */
#define MRP_ALIAS_COUNT 3
static const char *const kMrpLinkSources[MRP_ALIAS_COUNT] = {
    "/home/EasyMrp",
    "/media/tf1/EasyMrp",
    "/media/tf2/EasyMrp",
};
static const char *const kMrpDirFolders[MRP_ALIAS_COUNT] = {
    "app176220",
    "app240320",
    "app240400",
};
/* Compatibility symlinks created by earlier EasyMrp builds.  v0.2.1 removes
 * only these EasyMrp-owned links at startup; they are never used as lookup
 * paths or recreated.  Real directories at the same paths are left alone. */
static const char *const kOldMrpAliases[MRP_ALIAS_COUNT] = {
    "/home/mythroad",
    "/media/tf1/mythroad",
    "/media/tf2/mythroad",
};

/* ------------------------------------------------------------------------- */
/* Small data types                                                          */
/* ------------------------------------------------------------------------- */

typedef struct Program {
    char path[MAX_PATH_LEN];
    char rel_path[MAX_PATH_LEN];
    char name[256];
    char file_name[256];
    char folder[256];
    long size;
    int screen_width;
    int screen_height;
    bool linked;
} Program;

typedef struct ProgramList {
    Program items[MAX_PROGRAMS];
    int count;
} ProgramList;

typedef struct TextTexture {
    char *key;
    SDL_Texture *texture;
    int width;
    int height;
    struct TextTexture *next;
} TextTexture;

typedef struct Ui {
    SDL_Renderer *renderer;
    int width;
    int height;
    float scale;
    float vw;
    float vh;
    bool english;
    unsigned char *font_data;
    size_t font_size;
    stbtt_fontinfo font;
    bool font_ready;
    TextTexture *texts;
    int text_count;
    SDL_Texture *app_icon;
} Ui;

typedef struct App {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *mrp_texture;
    SDL_GameController *controller;
    int window_width;
    int window_height;
    bool running;
    bool dirty;
    bool full_runtime;
#ifdef EASYMRP_PREVIEW
    bool capture_mode;
#endif
    bool english;
    bool swap_ab;

    Ui ui;
    Settings settings;
    AppLogic logic;
    ProgramList all_programs;     /* canonical sorted library */
    ProgramList programs;
    char favorites[16384];
    char history[16384];          /* newest first, newline separated rel paths */
    int library_scroll;           /* first visible row in the current tab */
    int library_visible_rows;
    bool library_repeat_active;
    int library_repeat_pad;
    Uint64 library_repeat_start_ms;
    Uint64 library_repeat_next_ms;
    int pending_load_index;       /* -1 when no deferred start is queued */
    bool starting_program;        /* loading modal is currently on screen */
    char starting_program_name[256];
    Uint64 starting_program_started_ms;
    SDL_Thread *start_thread;     /* release: blocking emulator_start on its own thread */
    SDL_atomic_t start_done;
    bool starting_program_ok;
    int starting_program_index;
    char starting_program_error[256];
    bool internal_switch_loading; /* dsm_gm is opening another MRP in-VM */
    char internal_switch_name[256];
    Uint64 internal_switch_started_ms;
    Uint64 internal_switch_until_ms; /* minimum 1 s processing notice */
    /* Emulator <-> runtime decoupling.  The MRP guest is driven by its own
     * worker thread; the SDL/main thread only owns the emulator UI (input,
     * menus, rendering) and never blocks on a guest call.  vm_mutex guards
     * vm_paused and the key queue. */
    SDL_Thread *vm_thread;
    SDL_mutex *vm_mutex;
    SDL_cond *vm_cond;
    bool vm_thread_active;
    bool vm_thread_stop;
    bool vm_paused;      /* UI-owned: an emulator overlay/menu is open */
    char app_dir[MAX_PATH_LEN];
    char save_dir[MAX_PATH_LEN];
    char settings_path[MAX_PATH_LEN];
    char ext_path[MAX_PATH_LEN];
    char resource_pack_path[MAX_PATH_LEN];
    char data_root[MAX_PATH_LEN];
    char runtime_root[MAX_PATH_LEN]; /* <save_dir>/mythroad: bundled resources + library */
    char default_data_root[MAX_PATH_LEN];
    char mrp_root[MAX_PATH_LEN];
    char forced_root[MAX_PATH_LEN];
#ifdef EASYMRP_PREVIEW
    char capture_dir[MAX_PATH_LEN];
    char scenario[64];
    bool fresh_settings;
#endif
    char font_override[MAX_PATH_LEN];

    int active_program;
    bool program_started;
    /* A transient SDL focus loss (launcher notification/compositor event)
     * must not turn a still-physically-held key into a release.  Defer the
     * release-all until focus has actually stayed away for a short grace
     * period; FOCUS_GAINED cancels the pending release. */
    Uint64 focus_release_deadline_ms;
    /* ASCII-only hidden hardlink/copy used only when an MRP path contains
     * non-ASCII characters.  The original user file is never removed. */
    char launch_alias[MAX_PATH_LEN];
    uint16_t framebuffer[MRP_FB_WIDTH * MRP_FB_HEIGHT];
    int mrp_screen_width; /* active guest panel resolution (layout/presentation) */
    int mrp_screen_height;
    bool frame_dirty;
    /* MRP timer runs directly from the main event loop (no SDL timer
     * callback thread / no cross-thread SDL_PushEvent queue). */
    bool mrp_timer_active;
    Uint32 mrp_timer_interval;
    Uint64 mrp_timer_due_ms;
    unsigned int mrp_timer_arm_generation;

    char toast[512];
    Uint32 toast_until;
    /* MRP mr_editCreate/mr_editGetText text-entry overlay.  The guest calls
     * the callbacks on the VM thread, so requests/results share a mutex with
     * the main thread instead of touching SDL from the guest thread. */
    TextEdit edit;
    bool edit_active;
    bool edit_pad_down[PAD_COUNT];
    uint32_t edit_handle;
    char edit_title[256];
    char edit_ime_preedit[128];
    SDL_mutex *edit_mutex;
    uint32_t edit_next_handle;
    bool edit_request_pending;
    uint32_t edit_request_handle;
    uint32_t edit_request_title[64];
    int edit_request_title_length;
    uint32_t edit_request_initial[TEXT_EDIT_MAX_CODEPOINTS];
    int edit_request_initial_length;
    int edit_request_kind;
    int edit_request_max_length;
    bool edit_result_ready;
    uint32_t edit_result_handle;
    uint32_t edit_result_text[TEXT_EDIT_MAX_CODEPOINTS];
    int edit_result_length;
    char *edit_guest_result;

    /* Hysteresis state for physical analogue controls. */
    bool left_up, left_down, left_left, left_right;
    bool right_up, right_down, right_left, right_right;
    bool trigger_left, trigger_right;
    Sint16 left_axis_x, left_axis_y, right_axis_x, right_axis_y;
    int left_sector, right_sector; /* 0=right, 1=down-right ...; -1=idle */
} App;

static App *g_app = NULL;

static bool program_is_favorite(const App *app, const Program *program);
static void app_load_favorites(App *app);
static void app_load_history(App *app);
static void app_record_history(App *app, const char *relative);
static void app_remove_history_relative(App *app, const char *relative);
static void app_clear_history(App *app);
static void app_rebuild_library_view(App *app, const char *keep_relative);
static void app_library_sync_scroll(App *app);
static void app_library_page(App *app, int direction);
static void app_library_reset_repeat(App *app);
static int app_find_program_by_rel(const App *app, const char *relative);
static int app_library_count_for_tab(const App *app, int tab);
static void app_prepare_mythroad_layout(App *app);
static void draw_scrollbar(Ui *ui, float x, float y, float height, int first, int visible, int count);
static void app_sort_programs(App *app);
static void app_refresh_programs(App *app);
static void app_resort_programs(App *app);
static void app_toggle_favorite(App *app, bool add);
static bool app_delete_program(App *app, int index);
static void app_finish_game_exit(App *app);
static void app_execute_effects(App *app, LogicEffects *effects);
static void app_update_jump_loading(App *app);
static void app_finalize_program_start(App *app);
static void app_join_start_thread(App *app);
static void render_scene(App *app);
static void app_clear_stick_state(App *app, bool right_stick);
static void app_wake_ui(void);
static void app_start_vm_thread(App *app);
static void app_stop_vm_thread(App *app);
static void app_vm_set_paused(App *app, bool paused);
static bool app_vm_post_key(App *app, int key, bool pressed);
static bool app_vm_post_event(App *app, int code, int p0, int p1);
static void app_text_edit_poll(App *app);
static void app_text_edit_handle_pad(App *app, int pad, bool pressed);
static void app_text_edit_finish(App *app, bool submitted);

#ifndef EASYMRP_PREVIEW
/* Called from the bridge before a running program opens a file.  EasyMrp
 * shows its processing spinner ONLY for the slim netpay plugin jump.  Other
 * .mrp opens are ordinary guest I/O (file probing, exit bookkeeping, real
 * replacements) and must not paint a false jump page.  The notice is visible
 * for one second and never blocks input. */
static void app_notice_program_open(const char *filename) {
    App *app = g_app;
    if (!app || !filename || !*filename || !app->program_started ||
        app->starting_program || app->internal_switch_loading) return;
    if (g_mrp_exit_requested) return;
    if (app->logic.screen != APP_SCREEN_RUNNING || app->logic.overlay != OVERLAY_NONE) return;
    const char *base = filename;
    for (const char *p = filename; *p; ++p) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    if (strcasecmp_one(base, "netpay.mrp") != 0) return;
    size_t length = strlen(base);
    if (length < 5 || strcasecmp_one(base + length - 4, ".mrp") != 0) return;
    snprintf(app->internal_switch_name, sizeof(app->internal_switch_name), "%s", base);
    Uint64 now = SDL_GetTicks64();
    app->internal_switch_loading = true;
    app->internal_switch_started_ms = now;
    app->internal_switch_until_ms = now + 1000u;
    app->dirty = true;
    if (app->vm_thread_active) {
        /* This callback runs on the VM thread: never touch SDL rendering
         * here.  Ask the UI thread to paint the notice. */
        app_wake_ui();
    } else {
        render_scene(app);
    }
}

/* A DNS worker only queues a result; this SDL user event wakes the main
 * thread from WaitEvent so network_poll() can safely run the guest callback
 * on the main thread.  The event itself carries no payload. */
static void app_network_wakeup(void) {
    if (!g_app) return;
    SDL_Event event;
    SDL_zero(event);
    event.type = SDL_USEREVENT;
    event.user.code = 0x4E4554; /* "NET" */
    SDL_PushEvent(&event);
}
#endif

/* ------------------------------------------------------------------------- */
/* Colors and drawing primitives (logical 640x480-ish coordinate space)      */
/* ------------------------------------------------------------------------- */

static SDL_Color color_rgba(int r, int g, int b, int a) {
    SDL_Color c = {(Uint8)r, (Uint8)g, (Uint8)b, (Uint8)a};
    return c;
}

typedef struct Palette {
    SDL_Color bg_top, bg_bottom, panel, panel_hi, panel_low, stroke;
    SDL_Color text, muted, faint, accent, accent_soft, mint, blue, rose, dark;
} Palette;

static const Palette PAL = {
    {8, 17, 31, 255}, {16, 32, 52, 255},
    {15, 27, 44, 255}, {27, 43, 67, 255}, {12, 23, 39, 255}, {47, 67, 95, 255},
    {243, 240, 231, 255}, {161, 178, 200, 255}, {103, 126, 156, 255},
    {255, 184, 77, 255}, {255, 206, 128, 255}, {83, 216, 179, 255},
    {95, 168, 255, 255}, {255, 118, 132, 255}, {10, 19, 33, 255}
};

static SDL_Color color_alpha(SDL_Color c, int alpha) {
    c.a = (Uint8)alpha;
    return c;
}

static SDL_Color color_lerp(SDL_Color a, SDL_Color b, float t) {
    SDL_Color c;
    c.r = (Uint8)(a.r + (b.r - a.r) * t);
    c.g = (Uint8)(a.g + (b.g - a.g) * t);
    c.b = (Uint8)(a.b + (b.b - a.b) * t);
    c.a = (Uint8)(a.a + (b.a - a.a) * t);
    return c;
}

static void set_draw_color(Ui *ui, SDL_Color c) {
    SDL_SetRenderDrawColor(ui->renderer, c.r, c.g, c.b, c.a);
}

static void fill_px(Ui *ui, int x, int y, int w, int h, SDL_Color c) {
    if (w <= 0 || h <= 0) return;
    SDL_Rect rect = {x, y, w, h};
    set_draw_color(ui, c);
    SDL_RenderFillRect(ui->renderer, &rect);
}

static void ui_rect(Ui *ui, float x, float y, float w, float h, SDL_Color c) {
    int ix = (int)lroundf(x * ui->scale);
    int iy = (int)lroundf(y * ui->scale);
    int iw = (int)lroundf(w * ui->scale);
    int ih = (int)lroundf(h * ui->scale);
    if (iw < 1) iw = 1;
    if (ih < 1) ih = 1;
    fill_px(ui, ix, iy, iw, ih, c);
}

static void ui_line(Ui *ui, float x1, float y1, float x2, float y2, SDL_Color c, float thickness) {
    float dx = x2 - x1, dy = y2 - y1;
    float length = fmaxf(fabsf(dx), fabsf(dy));
    if (length < 0.01f) return;
    int px = (int)lroundf(thickness * ui->scale);
    if (px < 1) px = 1;
    if (fabsf(dx) >= fabsf(dy)) {
        float x0 = fminf(x1, x2), y0 = y1 - thickness * 0.5f;
        ui_rect(ui, x0, y0, fabsf(dx) + 0.6f, thickness, c);
    } else {
        float y0 = fminf(y1, y2), x0 = x1 - thickness * 0.5f;
        ui_rect(ui, x0, y0, thickness, fabsf(dy) + 0.6f, c);
    }
    (void)px;
}

static void ui_circle(Ui *ui, float cx, float cy, float radius, SDL_Color c) {
    float s = ui->scale;
    int r = (int)lroundf(radius * s);
    int ox = (int)lroundf(cx * s), oy = (int)lroundf(cy * s);
    if (r <= 0) return;
    set_draw_color(ui, c);
    for (int dy = -r; dy <= r; ++dy) {
        int half = (int)sqrtf((float)(r * r - dy * dy));
        SDL_Rect row = {ox - half, oy + dy, half * 2 + 1, 1};
        SDL_RenderFillRect(ui->renderer, &row);
    }
}

static void ui_round_rect(Ui *ui, float x, float y, float w, float h, float radius, SDL_Color c) {
    float s = ui->scale;
    int ix = (int)lroundf(x * s), iy = (int)lroundf(y * s);
    int iw = (int)lroundf(w * s), ih = (int)lroundf(h * s);
    int r = (int)lroundf(radius * s);
    if (iw <= 0 || ih <= 0) return;
    if (r > iw / 2) r = iw / 2;
    if (r > ih / 2) r = ih / 2;
    if (r < 1) { fill_px(ui, ix, iy, iw, ih, c); return; }
    set_draw_color(ui, c);
    for (int row = 0; row < ih; ++row) {
        int inset = 0;
        if (row < r) {
            float dy = (float)(r - row) - 0.5f;
            inset = r - (int)floorf(sqrtf(fmaxf(0.0f, (float)(r * r) - dy * dy)));
        } else if (row >= ih - r) {
            float dy = (float)(row - (ih - r)) + 0.5f;
            inset = r - (int)floorf(sqrtf(fmaxf(0.0f, (float)(r * r) - dy * dy)));
        }
        if (inset < 0) inset = 0;
        if (inset > iw / 2) inset = iw / 2;
        SDL_Rect line = {ix + inset, iy + row, iw - inset * 2, 1};
        if (line.w > 0) SDL_RenderFillRect(ui->renderer, &line);
    }
}

static void ui_round_outline(Ui *ui, float x, float y, float w, float h, float radius,
                             SDL_Color border, SDL_Color fill) {
    ui_round_rect(ui, x, y, w, h, radius, border);
    ui_round_rect(ui, x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f, fmaxf(1.0f, radius - 1.0f), fill);
}

/* ------------------------------------------------------------------------- */
/* Font: stb_truetype with a cached glyph-atlas texture per text run         */
/* ------------------------------------------------------------------------- */

static unsigned int utf8_next(const char **cursor) {
    const unsigned char *p = (const unsigned char *)*cursor;
    unsigned int cp;
    if (p[0] < 0x80) { cp = p[0]; *cursor += 1; }
    else if ((p[0] & 0xE0) == 0xC0 && p[1]) { cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F); *cursor += 2; }
    else if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) {
        cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); *cursor += 3;
    } else if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
        cp = ((p[0] & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F); *cursor += 4;
    } else { cp = '?'; *cursor += 1; }
    return cp;
}

static bool file_exists(const char *path) {
    struct stat st;
    return path && *path && stat(path, &st) == 0;
}

static bool directory_exists(const char *path) {
    struct stat st;
    return path && *path && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool load_font_data(Ui *ui, const char *path) {
    if (!file_exists(path)) return false;
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if (size <= 0 || size > 64 * 1024 * 1024) { fclose(file); return false; }
    unsigned char *data = (unsigned char *)malloc((size_t)size);
    if (!data) { fclose(file); return false; }
    if (fread(data, 1, (size_t)size, file) != (size_t)size) { free(data); fclose(file); return false; }
    fclose(file);
    int offset = stbtt_GetFontOffsetForIndex(data, 0);
    if (offset < 0 || !stbtt_InitFont(&ui->font, data, offset)) { free(data); return false; }
    ui->font_data = data;
    ui->font_size = (size_t)size;
    ui->font_ready = true;
    return true;
}

static bool ui_load_font(Ui *ui, const App *app) {
    char path[MAX_PATH_LEN];
    const char *font_dir = getenv("GIZLET_FONT_DIR");
    if (font_dir && *font_dir) {
        snprintf(path, sizeof(path), "%s/GizletSans-Regular.ttf", font_dir);
        if (load_font_data(ui, path)) return true;
    }
    if (app->font_override[0] && load_font_data(ui, app->font_override)) return true;
    const char *font_env = getenv("EASYMRP_FONT");
    if (font_env && *font_env && load_font_data(ui, font_env)) return true;
    snprintf(path, sizeof(path), "%s/assets/fonts/EasyMrpSans.ttf", app->app_dir);
    if (load_font_data(ui, path)) return true;
    snprintf(path, sizeof(path), "assets/fonts/EasyMrpSans.ttf");
    if (load_font_data(ui, path)) return true;
    const char *runtime = getenv("GIZLET_RUNTIME_1");
    if (runtime && *runtime) {
        snprintf(path, sizeof(path), "%s/share/fonts/GizletSans-Regular.ttf", runtime);
        if (load_font_data(ui, path)) return true;
    }
    return false;
}

static bool ui_load_app_icon(Ui *ui, const App *app) {
    char path[MAX_PATH_LEN];
    FILE *file = NULL;
    const char *candidates[2] = {"assets/app-icon.rgba", NULL};
    snprintf(path, sizeof(path), "%s/assets/app-icon.rgba", app->app_dir);
    file = fopen(path, "rb");
    if (!file) file = fopen(candidates[0], "rb");
    if (!file) return false;
    const int w = 96, h = 96;
    unsigned char *pixels = (unsigned char *)malloc((size_t)w * h * 4);
    if (!pixels) { fclose(file); return false; }
    bool ok = fread(pixels, 1, (size_t)w * h * 4, file) == (size_t)w * h * 4;
    fclose(file);
    if (ok) {
        ui->app_icon = SDL_CreateTexture(ui->renderer, SDL_PIXELFORMAT_ABGR8888,
                                         SDL_TEXTUREACCESS_STATIC, w, h);
        if (ui->app_icon) {
            ok = SDL_UpdateTexture(ui->app_icon, NULL, pixels, w * 4) == 0;
            SDL_SetTextureBlendMode(ui->app_icon, SDL_BLENDMODE_BLEND);
        } else ok = false;
    }
    free(pixels);
    return ok;
}

static void ui_clear_text_cache(Ui *ui) {
    TextTexture *entry = ui->texts;
    while (entry) {
        TextTexture *next = entry->next;
        free(entry->key);
        if (entry->texture) SDL_DestroyTexture(entry->texture);
        free(entry);
        entry = next;
    }
    ui->texts = NULL;
    ui->text_count = 0;
}

static TextTexture *text_get(Ui *ui, const char *text, int pixel_size, SDL_Color color) {
    if (!ui->font_ready || !text) return NULL;
    if (pixel_size < 6) pixel_size = 6;
    if (pixel_size > 220) pixel_size = 220;
    char key[640];
    snprintf(key, sizeof(key), "%d:%u:%u:%u:%u:%s", pixel_size, color.r, color.g, color.b, color.a, text);
    for (TextTexture *entry = ui->texts; entry; entry = entry->next) {
        if (strcmp(entry->key, key) == 0) return entry;
    }
    if (ui->text_count >= 500) ui_clear_text_cache(ui);

    float scale = stbtt_ScaleForPixelHeight(&ui->font, (float)pixel_size);
    int ascent, descent, line_gap;
    stbtt_GetFontVMetrics(&ui->font, &ascent, &descent, &line_gap);
    (void)line_gap;
    const int pad = 2;
    int baseline = (int)ceilf(ascent * scale);
    int height = baseline + (int)ceilf(-descent * scale) + pad * 2;
    if (height < pixel_size) height = pixel_size;
    float pen = 0.0f;
    {
        const char *p = text;
        while (*p) {
            unsigned int cp = utf8_next(&p);
            int advance = 0, lsb = 0;
            stbtt_GetCodepointHMetrics(&ui->font, (int)cp, &advance, &lsb);
            pen += advance * scale;
            const char *peek = p;
            if (*peek) {
                unsigned int next = utf8_next(&peek);
                pen += stbtt_GetCodepointKernAdvance(&ui->font, (int)cp, (int)next) * scale;
            }
        }
    }
    int width = (int)ceilf(pen) + pad * 2 + 1;
    if (width < 2) width = 2;

    unsigned char *pixels = (unsigned char *)calloc((size_t)width * (size_t)height, 4);
    if (!pixels) return NULL;
    pen = (float)pad;
    const char *p = text;
    while (*p) {
        unsigned int cp = utf8_next(&p);
        int advance = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&ui->font, (int)cp, &advance, &lsb);
        int bw = 0, bh = 0, bx = 0, by = 0;
        unsigned char *bitmap = stbtt_GetCodepointBitmap(&ui->font, 0, scale, (int)cp, &bw, &bh, &bx, &by);
        int gx = (int)lroundf(pen) + bx;
        int gy = pad + baseline + by;
        if (bitmap) {
            for (int row = 0; row < bh; ++row) {
                int yy = gy + row;
                if (yy < 0 || yy >= height) continue;
                for (int col = 0; col < bw; ++col) {
                    int xx = gx + col;
                    if (xx < 0 || xx >= width) continue;
                    float coverage = bitmap[row * bw + col] * (color.a / 255.0f);
                    if (coverage <= 0.0f) continue;
                    int a = (int)(coverage + 0.5f);
                    unsigned char *dst = pixels + ((size_t)yy * width + xx) * 4;
                    if (a > dst[3]) {
                        dst[0] = color.r; dst[1] = color.g; dst[2] = color.b; dst[3] = (unsigned char)a;
                    }
                }
            }
            stbtt_FreeBitmap(bitmap, NULL);
        }
        pen += advance * scale;
        const char *peek = p;
        if (*peek) {
            unsigned int next = utf8_next(&peek);
            pen += stbtt_GetCodepointKernAdvance(&ui->font, (int)cp, (int)next) * scale;
        }
    }

    SDL_Texture *texture = SDL_CreateTexture(ui->renderer, SDL_PIXELFORMAT_ABGR8888,
                                             SDL_TEXTUREACCESS_STATIC, width, height);
    if (!texture) { free(pixels); return NULL; }
    SDL_UpdateTexture(texture, NULL, pixels, width * 4);
    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    free(pixels);

    TextTexture *entry = (TextTexture *)calloc(1, sizeof(*entry));
    if (!entry) { SDL_DestroyTexture(texture); return NULL; }
    entry->key = (char *)malloc(strlen(key) + 1);
    if (!entry->key) { free(entry); SDL_DestroyTexture(texture); return NULL; }
    strcpy(entry->key, key);
    entry->texture = texture;
    entry->width = width;
    entry->height = height;
    entry->next = ui->texts;
    ui->texts = entry;
    ui->text_count++;
    return entry;
}

static float ui_text(Ui *ui, float x, float y, float size, SDL_Color color, const char *text) {
    if (!text || !*text) return 0.0f;
    if (size < 24.0f) size = 24.0f;
    int px = (int)lroundf(size * ui->scale);
    TextTexture *entry = text_get(ui, text, px, color);
    if (!entry) return 0.0f;
    SDL_Rect dst = {(int)lroundf(x * ui->scale), (int)lroundf(y * ui->scale), entry->width, entry->height};
    SDL_RenderCopy(ui->renderer, entry->texture, NULL, &dst);
    return (float)entry->width / ui->scale;
}

static float ui_text_width(Ui *ui, float size, const char *text) {
    if (!text || !*text || !ui->font_ready) return 0.0f;
    if (size < 24.0f) size = 24.0f;
    int px = (int)lroundf(size * ui->scale);
    TextTexture *entry = text_get(ui, text, px, color_rgba(255, 255, 255, 255));
    return entry ? (float)entry->width / ui->scale : 0.0f;
}

static float ui_text_bold(Ui *ui, float x, float y, float size, SDL_Color color, const char *text) {
    float width = ui_text(ui, x, y, size, color, text);
    ui_text(ui, x + 0.7f, y, size, color, text);
    return width;
}

static void ui_text_shadow(Ui *ui, float x, float y, float size, SDL_Color color, const char *text) {
    ui_text(ui, x, y + 1.2f, size, color_rgba(0, 0, 0, 160), text);
    ui_text(ui, x, y, size, color, text);
}

static void ui_text_right(Ui *ui, float right_x, float y, float size, SDL_Color color, const char *text) {
    ui_text(ui, right_x - ui_text_width(ui, size, text), y, size, color, text);
}

static void ui_text_center(Ui *ui, float center_x, float y, float size, SDL_Color color, const char *text) {
    ui_text(ui, center_x - ui_text_width(ui, size, text) * 0.5f, y, size, color, text);
}

static float ui_text_bold_center(Ui *ui, float center_x, float y, float size, SDL_Color color, const char *text) {
    float width = ui_text_width(ui, size, text);
    float x = center_x - width * 0.5f;
    ui_text_bold(ui, x, y, size, color, text);
    return width;
}

static void ui_text_ellipsis(Ui *ui, float x, float y, float size, SDL_Color color, const char *text, float max_width) {
    if (ui_text_width(ui, size, text) <= max_width) {
        ui_text(ui, x, y, size, color, text);
        return;
    }
    const char *ellipsis = "…";
    char buffer[512];
    size_t length = strlen(text);
    if (length >= sizeof(buffer)) length = sizeof(buffer) - 1;
    while (length > 0) {
        while (length > 0 && ((unsigned char)text[length] & 0xC0) == 0x80) --length;
        if (length == 0) break;
        --length;
        memcpy(buffer, text, length);
        strcpy(buffer + length, ellipsis);
        if (ui_text_width(ui, size, buffer) <= max_width) break;
    }
    if (length == 0) {
        strcpy(buffer, ellipsis);
    }
    ui_text(ui, x, y, size, color, buffer);
}

/* Word/character wrap without external layout dependencies. */
static float ui_wrapped(Ui *ui, float x, float y, float max_width, float size,
                        SDL_Color color, const char *text, float line_height, bool centered, float center_x) {
    char line[512];
    size_t used = 0;
    float top = y;
    const char *p = text;
    while (true) {
        if (*p == '\0' || *p == '\n') {
            line[used] = '\0';
            if (used > 0) {
                if (centered) ui_text_center(ui, center_x, top, size, color, line);
                else ui_text(ui, x, top, size, color, line);
            }
            top += line_height;
            used = 0;
            if (*p == '\0') break;
            ++p;
            continue;
        }
        const char *start = p;
        unsigned int cp = utf8_next(&p);
        (void)cp;
        size_t bytes = (size_t)(p - start);
        if (used + bytes >= sizeof(line)) {
            line[used] = '\0';
            if (centered) ui_text_center(ui, center_x, top, size, color, line);
            else ui_text(ui, x, top, size, color, line);
            top += line_height;
            used = 0;
        }
        memcpy(line + used, start, bytes);
        used += bytes;
        line[used] = '\0';
        if (ui_text_width(ui, size, line) > max_width && used > bytes) {
            used -= bytes;
            line[used] = '\0';
            if (centered) ui_text_center(ui, center_x, top, size, color, line);
            else ui_text(ui, x, top, size, color, line);
            top += line_height;
            used = 0;
            memcpy(line, start, bytes);
            used = bytes;
            line[used] = '\0';
        }
    }
    return top;
}

/* ------------------------------------------------------------------------- */
/* Paths and program discovery                                               */
/* ------------------------------------------------------------------------- */

static void trim_trailing_slashes(char *path) {
    size_t n = strlen(path);
    while (n > 1 && (path[n - 1] == '/' || path[n - 1] == '\\')) path[--n] = '\0';
}

static void join_path(char *out, size_t out_size, const char *a, const char *b) {
    if (!b || !*b) { snprintf(out, out_size, "%s", a); return; }
    snprintf(out, out_size, "%s/%s", a, b);
}

static bool ensure_dir(const char *path) {
    if (file_exists(path)) return true;
    if (mkdir_one(path) == 0) return true;
    return false;
}

static bool ensure_dir_recursive(const char *path) {
    char work[MAX_PATH_LEN];
    snprintf(work, sizeof(work), "%s", path);
    trim_trailing_slashes(work);
    if (!work[0]) return false;
    for (char *p = work + 1; *p; ++p) {
        if (*p == '/' || *p == '\\') {
            char saved = *p;
            *p = '\0';
            if (work[0] && !(strlen(work) == 2 && work[1] == ':')) {
                if (!file_exists(work)) mkdir_one(work);
            }
            *p = saved;
        }
    }
    if (!file_exists(work)) mkdir_one(work);
    return file_exists(work);
}

static int has_mrp_extension(const char *name) {
    size_t n = strlen(name);
    return n > 4 && strcasecmp_one(name + n - 4, ".mrp") == 0;
}

static void program_display_name(const char *filename, char *out, size_t out_size) {
    snprintf(out, out_size, "%s", filename);
    size_t n = strlen(out);
    if (n > 4) out[n - 4] = '\0';
}

static int compare_programs(const void *left, const void *right) {
    const Program *a = (const Program *)left;
    const Program *b = (const Program *)right;
    int by_name = strcasecmp_one(a->name, b->name);
    if (by_name != 0) return by_name;
    return strcasecmp_one(a->path, b->path);
}

static void scan_programs_directory(const char *root, const char *relative, ProgramList *list) {
    char directory[MAX_PATH_LEN];
    if (relative && *relative) join_path(directory, sizeof(directory), root, relative);
    else snprintf(directory, sizeof(directory), "%s", root);
#ifdef _WIN32
    char pattern[MAX_PATH_LEN];
    snprintf(pattern, sizeof(pattern), "%s/*", directory);
    struct _finddata_t data;
    intptr_t handle = _findfirst(pattern, &data);
    if (handle == -1) return;
    while (list->count < MAX_PROGRAMS) {
        char utf8_name[MAX_PATH_LEN];
        int wide_length = MultiByteToWideChar(CP_ACP, 0, data.name, -1, NULL, 0);
        if (wide_length > 0) {
            wchar_t wide_name[MAX_PATH_LEN];
            if (MultiByteToWideChar(CP_ACP, 0, data.name, -1, wide_name, MAX_PATH_LEN) > 0) {
                WideCharToMultiByte(CP_UTF8, 0, wide_name, -1, utf8_name, sizeof(utf8_name), NULL, NULL);
            } else {
                snprintf(utf8_name, sizeof(utf8_name), "%s", data.name);
            }
        } else {
            snprintf(utf8_name, sizeof(utf8_name), "%s", data.name);
        }
        const char *name = utf8_name;
        if (data.attrib & _A_REPARSE_POINT) {
            if (_findnext(handle, &data) != 0) break;
            continue;
        }
        bool is_dir = (data.attrib & _A_SUBDIR) != 0;
        bool is_file = !is_dir;
        bool is_link = false;
        long file_size = data.size;
#else
    DIR *dir = opendir(directory);
    if (!dir) return;
    while (list->count < MAX_PROGRAMS) {
        struct dirent *entry = readdir(dir);
        if (!entry) break;
        const char *name = entry->d_name;
        bool is_dir = false, is_file = false, is_link = false;
        long file_size = 0;
#endif
        if (name[0] == '.') {
#ifdef _WIN32
            if (_findnext(handle, &data) != 0) break;
#endif
            continue;
        }
        char child_rel[MAX_PATH_LEN];
        if (relative && *relative) snprintf(child_rel, sizeof(child_rel), "%s/%s", relative, name);
        else snprintf(child_rel, sizeof(child_rel), "%s", name);
        char child_full[MAX_PATH_LEN];
        join_path(child_full, sizeof(child_full), root, child_rel);
#ifndef _WIN32
        struct stat st;
        if (lstat(child_full, &st) == 0) {
            if (S_ISLNK(st.st_mode)) {
                /* Only symlinks to regular files are programs.  A link to a
                 * directory or a broken link is never followed here. */
                struct stat target_st;
                if (stat(child_full, &target_st) == 0 && S_ISREG(target_st.st_mode)) {
                    is_file = true;
                    is_link = true;
                    file_size = (long)target_st.st_size;
                }
            } else {
                is_dir = S_ISDIR(st.st_mode);
                is_file = S_ISREG(st.st_mode);
                file_size = (long)st.st_size;
            }
        }
#endif
        if (is_file && !is_dir && has_mrp_extension(name)) {
            Program *program = &list->items[list->count++];
            memset(program, 0, sizeof(*program));
            snprintf(program->path, sizeof(program->path), "%s", child_full);
            snprintf(program->rel_path, sizeof(program->rel_path), "%s", child_rel);
            program_display_name(name, program->name, sizeof(program->name));
            snprintf(program->file_name, sizeof(program->file_name), "%s", name);
            MrpMeta meta;
            if (mrp_read_meta(child_full, &meta) && meta.appname[0])
                snprintf(program->name, sizeof(program->name), "%s", meta.appname);
            if (relative && *relative) snprintf(program->folder, sizeof(program->folder), "%s", relative);
            program->size = file_size;
            program->linked = is_link;
            mrp_detect_screen_size(child_full, child_rel, file_size,
                                   &program->screen_width, &program->screen_height);
        }
#ifdef _WIN32
        if (_findnext(handle, &data) != 0) break;
#endif
    }
#ifdef _WIN32
    _findclose(handle);
#else
    closedir(dir);
#endif
}

static void scan_programs_from_root(const char *root, ProgramList *list) {
    memset(list, 0, sizeof(*list));
    /* Original Mythroad address mapping: the three legacy directory names
     * are just the three per-resolution program folders under save/mythroad.
     * Do not scan the save root or any other folder for user programs. */
    for (int i = 0; i < MRP_ALIAS_COUNT; ++i) {
        scan_programs_directory(root, kMrpDirFolders[i], list);
    }
    qsort(list->items, (size_t)list->count, sizeof(Program), compare_programs);
}

/* ------------------------------------------------------------------------- */
/* UI pieces                                                                 */
/* ------------------------------------------------------------------------- */

static void ui_begin_frame(Ui *ui, int width, int height) {
    ui->width = width;
    ui->height = height;
    float sx = width / 640.0f;
    float sy = height / 480.0f;
    ui->scale = fminf(sx, sy);
    if (ui->scale < 0.25f) ui->scale = 0.25f;
    ui->vw = width / ui->scale;
    ui->vh = height / ui->scale;
}

static float content_left(const Ui *ui) {
    return fmaxf(24.0f, (ui->vw - 640.0f) * 0.5f + 24.0f);
}
static float content_right(const Ui *ui) {
    return ui->vw - content_left(ui);
}

static void render_background(Ui *ui) {
    SDL_SetRenderDrawBlendMode(ui->renderer, SDL_BLENDMODE_BLEND);
    int bands = 32;
    for (int i = 0; i < bands; ++i) {
        float t = (float)i / (float)(bands - 1);
        SDL_Color c = color_lerp(PAL.bg_top, PAL.bg_bottom, t);
        SDL_Rect row = {0, (int)((long long)ui->height * i / bands), ui->width,
                        (int)((long long)ui->height * (i + 1) / bands) - (int)((long long)ui->height * i / bands) + 1};
        set_draw_color(ui, c);
        SDL_RenderFillRect(ui->renderer, &row);
    }
    ui_circle(ui, ui->vw - 70.0f, 46.0f, 185.0f, color_rgba(255, 184, 77, 10));
    ui_circle(ui, ui->vw - 70.0f, 46.0f, 110.0f, color_rgba(255, 184, 77, 7));
    ui_circle(ui, 42.0f, ui->vh - 24.0f, 210.0f, color_rgba(83, 216, 179, 7));
    for (float dy = 18.0f; dy < ui->vh; dy += 26.0f) {
        for (float dx = 18.0f; dx < ui->vw; dx += 26.0f) {
            ui_rect(ui, dx, dy, 1.6f, 1.6f, color_rgba(132, 164, 204, 17));
        }
    }
}

static void draw_logo(Ui *ui, float x, float y, float size) {
    if (ui->app_icon) {
        SDL_FRect dst = {x * ui->scale, y * ui->scale, size * ui->scale, size * ui->scale};
        SDL_RenderCopyF(ui->renderer, ui->app_icon, NULL, &dst);
    } else {
        /* Asset-missing fallback uses the same single-tile design, never the
         * retired gamepad/blue-bubble logo. */
        ui_round_rect(ui, x, y, size, size, size * 0.21f, color_rgba(245, 158, 57, 255));
        ui_round_rect(ui, x + size * 0.24f, y + size * 0.22f, size * 0.52f, size * 0.44f,
                      size * 0.16f, color_rgba(18, 37, 61, 255));
        ui_text_center(ui, x + size * 0.5f, y + size * 0.26f, size * 0.42f,
                       color_rgba(250, 252, 255, 255), "m");
    }
}

static void draw_keycap(Ui *ui, float x, float y, const char *key, float size, bool strong) {
    SDL_Color bg = strong ? PAL.accent : color_rgba(32, 50, 76, 255);
    SDL_Color fg = strong ? PAL.dark : color_rgba(255, 223, 170, 255);
    float tw = ui_text_width(ui, size, key);
    float w = tw + 8.0f;
    float h = size + 8.0f;
    ui_round_rect(ui, x, y, w, h, 5.0f, bg);
    ui_text(ui, x + 4.0f, y + 2.2f, size, fg, key);
}

typedef struct Hint {
    const char *key;
    const char *label;
} Hint;

static float hints_width(Ui *ui, const Hint *hints, int count, float size) {
    float width = 0.0f;
    for (int i = 0; i < count; ++i) {
        width += ui_text_width(ui, size, hints[i].key) + 8.0f + 4.0f;
        width += ui_text_width(ui, size, hints[i].label);
        if (i + 1 < count) width += 4.0f;
    }
    return width;
}

static void draw_hints(Ui *ui, float x, float y, const Hint *hints, int count, float size) {
    for (int i = 0; i < count; ++i) {
        float tw = ui_text_width(ui, size, hints[i].key);
        ui_round_rect(ui, x, y, tw + 8.0f, size + 8.0f, 5.0f, color_rgba(35, 54, 82, 255));
        ui_text(ui, x + 4.0f, y + 2.2f, size, color_rgba(255, 223, 170, 255), hints[i].key);
        x += tw + 8.0f + 4.0f;
        ui_text(ui, x, y + 3.0f, size, color_rgba(196, 212, 232, 255), hints[i].label);
        x += ui_text_width(ui, size, hints[i].label) + 4.0f;
    }
}

static void draw_hints_centered(Ui *ui, float center_x, float y, const Hint *hints, int count, float size) {
    float width = hints_width(ui, hints, count, size);
    draw_hints(ui, center_x - width * 0.5f, y, hints, count, size);
}

static const char *text_zh_or_en(bool english, const char *zh, const char *en) {
    return english ? en : zh;
}

static void draw_header(Ui *ui, bool english) {
    float left = content_left(ui);
    float right = content_right(ui);
    draw_logo(ui, left, 12.0f, 44.0f);
    ui_text_bold(ui, left + 54.0f, 11.0f, 32.0f, PAL.text, "EasyMrp");
    char badge[32];
    snprintf(badge, sizeof(badge), "v%s", EASYMRP_VERSION);
    float bw = ui_text_width(ui, 24.0f, badge) + 24.0f;
    ui_round_outline(ui, right - bw, 15.0f, bw, 36.0f, 14.0f, color_rgba(66, 88, 120, 255),
                     color_rgba(20, 35, 55, 235));
    ui_text_center(ui, right - bw * 0.5f, 17.0f, 24.0f, PAL.accent_soft, badge);
    (void)english;
}

static void format_size(long bytes, char *out, size_t out_size, bool english) {
    if (bytes < 1024) snprintf(out, out_size, "%ld B", bytes);
    else if (bytes < 1024 * 1024) snprintf(out, out_size, "%.1f KB", bytes / 1024.0);
    else snprintf(out, out_size, "%.1f MB", bytes / (1024.0 * 1024.0));
    (void)english;
}

static void draw_cartridge(Ui *ui, float cx, float y, float scale, bool english) {
    float w = 72.0f * scale, h = 88.0f * scale;
    float x = cx - w * 0.5f;
    ui_round_rect(ui, x + 5.0f, y + 7.0f, w, h, 12.0f * scale, color_rgba(0, 0, 0, 70));
    ui_round_rect(ui, x, y, w, h, 12.0f * scale, color_rgba(37, 62, 96, 255));
    ui_round_rect(ui, x + 3.0f * scale, y + 3.0f * scale, w - 6.0f * scale, h - 6.0f * scale,
                  (9.0f * scale), color_rgba(29, 51, 82, 255));
    ui_round_rect(ui, x + 8.0f * scale, y + 23.0f * scale, w - 16.0f * scale, 35.0f * scale,
                  4.0f * scale, color_rgba(255, 184, 77, 255));
    ui_text_center(ui, cx, y + 26.0f * scale, 24.0f, PAL.dark, "MRP");
    ui_round_rect(ui, x + 19.0f * scale, y + 64.0f * scale, w - 38.0f * scale, 4.0f * scale,
                  2.0f * scale, color_rgba(111, 148, 191, 255));
    ui_round_rect(ui, x + 24.0f * scale, y + 74.0f * scale, 8.0f * scale, 4.0f * scale,
                  1.5f * scale, PAL.mint);
    ui_round_rect(ui, x + 36.0f * scale, y + 74.0f * scale, 8.0f * scale, 4.0f * scale,
                  1.5f * scale, color_rgba(111, 148, 191, 255));
    (void)english;
}

static void render_library(Ui *ui, App *app) {
    bool en = app->english;
    render_background(ui);
    draw_header(ui, en);

    float left = content_left(ui), right = content_right(ui);
    float cw = right - left;
    float tab_y = 60.0f, tab_h = 44.0f, tab_gap = 6.0f;

    int active_tab = app->logic.library_tab;
    if (active_tab < 0 || active_tab >= LIBRARY_TAB_COUNT) active_tab = 0;
    char tab_labels[LIBRARY_TAB_COUNT][80];
    snprintf(tab_labels[0], sizeof(tab_labels[0]), "%s %d",
             text_zh_or_en(en, "全部", "All"), app_library_count_for_tab(app, LIBRARY_TAB_ALL));
    snprintf(tab_labels[1], sizeof(tab_labels[1]), "%s %d",
             text_zh_or_en(en, "收藏页", "Favorites"), app_library_count_for_tab(app, LIBRARY_TAB_FAVORITES));
    snprintf(tab_labels[2], sizeof(tab_labels[2]), "%s %d",
             text_zh_or_en(en, "历史", "History"), app_library_count_for_tab(app, LIBRARY_TAB_HISTORY));

    float l2w = ui_text_width(ui, 24.0f, "L2") + 8.0f;
    float r2w = ui_text_width(ui, 24.0f, "R2") + 8.0f;
    draw_keycap(ui, left, tab_y + 6.0f, "L2", 24.0f, false);
    draw_keycap(ui, right - r2w, tab_y + 6.0f, "R2", 24.0f, false);
    float area_left = left + l2w + 6.0f;
    float area_right = right - r2w - 6.0f;
    float tab_w = (area_right - area_left - 2.0f * tab_gap) / (float)LIBRARY_TAB_COUNT;
    for (int i = 0; i < LIBRARY_TAB_COUNT; ++i) {
        float tx = area_left + i * (tab_w + tab_gap);
        bool selected = i == active_tab;
        SDL_Color bg = selected ? PAL.accent : color_rgba(19, 34, 54, 235);
        SDL_Color border = selected ? PAL.accent : color_rgba(45, 68, 98, 220);
        ui_round_outline(ui, tx, tab_y, tab_w, tab_h, 10.0f, border, bg);
        ui_text_bold_center(ui, tx + tab_w * 0.5f, tab_y + 5.0f, 26.0f,
                            selected ? PAL.dark : color_rgba(208, 220, 236, 255), tab_labels[i]);
    }
    ui_rect(ui, left, 110.0f, cw, 1.0f, color_rgba(66, 93, 128, 80));

    float footer_y = 438.0f;
    float list_y = 118.0f;
    float list_bottom = footer_y - 8.0f;
    const float row_h = 72.0f, gap = 4.0f;
    int total = app->programs.count;
    int capacity = (int)((list_bottom - list_y + gap) / (row_h + gap));
    if (capacity < 1) capacity = 1;
    if (capacity > MAX_PROGRAMS) capacity = MAX_PROGRAMS;
    app->library_visible_rows = capacity;
    app_library_sync_scroll(app);
    int first = app->library_scroll;
    int visible = total < capacity ? total : capacity;

    if (total == 0) {
        ui_round_outline(ui, left, list_y, cw, list_bottom - list_y, 18.0f,
                         color_rgba(48, 72, 103, 255), color_rgba(12, 24, 41, 225));
        float cx = ui->vw * 0.5f;
        draw_cartridge(ui, cx, list_y + 18.0f, 1.0f, en);
        const char *title;
        const char *guide;
        if (active_tab == LIBRARY_TAB_FAVORITES) {
            title = text_zh_or_en(en, "还没有收藏的程序", "No favorites yet");
            guide = text_zh_or_en(en,
                "按 Y 选择「添加收藏」，即可在这里看到。",
                "Press Y → Add to favorites to see it here.");
        } else if (active_tab == LIBRARY_TAB_HISTORY) {
            title = text_zh_or_en(en, "还没有运行记录", "No history yet");
            guide = text_zh_or_en(en,
                "运行过的 MRP 会按最近启动的顺序显示在这里。",
                "Programs you run will appear here, newest first.");
        } else {
            title = text_zh_or_en(en, "还没有可运行的 MRP 程序", "No MRP programs yet");
            guide = text_zh_or_en(en,
                "将 .mrp 文件放入 save/mythroad 的三个 app 文件夹，然后返回这里即可运行。",
                "Copy .mrp files into the three app folders under save/mythroad, then come back here to run them.");
        }
        ui_text_bold_center(ui, cx, list_y + 118.0f, 28.0f, PAL.text, title);
        ui_wrapped(ui, 0.0f, list_y + 160.0f, cw - 80.0f, 24.0f, PAL.muted, guide, 33.0f, true, cx);
    } else {
        const AppLogic *logic = &app->logic;
        for (int row = 0; row < visible; ++row) {
            int index = first + row;
            const Program *p = &app->programs.items[index];
            bool selected = index == logic->program_focus;
            float ry = list_y + row * (row_h + gap);
            SDL_Color bg = selected ? color_rgba(52, 45, 38, 250) : color_rgba(19, 34, 54, 235);
            SDL_Color border = selected ? color_rgba(255, 184, 77, 190) : color_rgba(45, 68, 98, 220);
            ui_round_outline(ui, left, ry, cw, row_h, 12.0f, border, bg);
            if (selected) ui_round_rect(ui, left, ry + 10.0f, 4.0f, row_h - 20.0f, 2.0f, PAL.accent);

            char number[16];
            snprintf(number, sizeof(number), "%d", index + 1);
            ui_text_right(ui, left + 56.0f, ry + 21.0f, 24.0f,
                          selected ? PAL.accent_soft : PAL.faint, number);
            ui_rect(ui, left + 64.0f, ry + 16.0f, 1.0f, row_h - 32.0f, color_rgba(66, 93, 128, 110));

            float text_x = left + 74.0f;
            float text_w = right - 18.0f - text_x;
            char shown_name[384];
            if (program_is_favorite(app, p)) {
                snprintf(shown_name, sizeof(shown_name), "%s%s",
                         en ? "[Favorite] " : "[收藏] ", p->name);
            } else {
                snprintf(shown_name, sizeof(shown_name), "%s", p->name);
            }
            ui_text_ellipsis(ui, text_x, ry + 4.0f, 26.0f,
                             selected ? PAL.text : color_rgba(208, 220, 236, 255),
                             shown_name, text_w);
            ui_text_ellipsis(ui, text_x, ry + 36.0f, 24.0f, PAL.muted,
                             p->file_name[0] ? p->file_name : p->rel_path, text_w);
        }
        draw_scrollbar(ui, right - 8.0f, list_y + 4.0f, list_bottom - list_y - 8.0f,
                       first, capacity, total);
    }

    ui_rect(ui, left, footer_y, cw, 1.0f, color_rgba(66, 93, 128, 80));
    const char *x_action = active_tab == LIBRARY_TAB_FAVORITES
        ? text_zh_or_en(en, "取消收藏", "Unfavorite")
        : active_tab == LIBRARY_TAB_HISTORY
            ? text_zh_or_en(en, "清除历史", "Clear history")
            : text_zh_or_en(en, "刷新", "Refresh");
    Hint hints[] = {
        {text_zh_or_en(en, "十字键", "D-pad"), text_zh_or_en(en, "选择", "Select")},
        {"A", text_zh_or_en(en, "运行", "Run")},
        {"X", x_action},
        {"Y", text_zh_or_en(en, "程序菜单", "Program menu")},
        {"SELECT", text_zh_or_en(en, "菜单", "Menu")},
    };
    draw_hints_centered(ui, ui->vw * 0.5f, footer_y + 2.0f, hints, 5, 24.0f);
}

/* ------------------------------------------------------------------------- */
/* Menu overlay                                                              */
/* ------------------------------------------------------------------------- */

static void overlay_panel(Ui *ui, float x, float y, float w, float h, float radius) {
    ui_round_rect(ui, x + 3.0f, y + 7.0f, w, h, radius, color_rgba(0, 0, 0, 105));
    ui_round_outline(ui, x, y, w, h, radius, color_rgba(73, 100, 137, 255),
                     color_rgba(14, 27, 45, 253));
}

static void overlay_tag(Ui *ui, float x, float y, const char *text) {
    float w = ui_text_width(ui, 24.0f, text) + 22.0f;
    ui_round_rect(ui, x, y, w, 36.0f, 8.0f, color_rgba(255, 184, 77, 24));
    ui_text(ui, x + 11.0f, y + 2.0f, 24.0f, PAL.accent_soft, text);
}

static void render_overlay_root(Ui *ui, App *app) {
    bool en = app->english;
    const AppLogic *logic = &app->logic;
    float w = fminf(584.0f, ui->vw - 24.0f);
    float h = fminf(384.0f, ui->vh - 20.0f);
    float x = (ui->vw - w) * 0.5f, y = (ui->vh - h) * 0.5f;
    overlay_panel(ui, x, y, w, h, 20.0f);
    ui_round_rect(ui, x + 24.0f, y + 14.0f, 34.0f, 4.0f, 2.0f, PAL.accent);
    ui_text_bold(ui, x + 24.0f, y + 24.0f, 32.0f, PAL.text,
                 text_zh_or_en(en, "程序菜单", "Program menu"));
    ui_text_right(ui, x + w - 24.0f, y + 20.0f, 24.0f, PAL.faint, "MENU");
    ui_text(ui, x + 25.0f, y + 62.0f, 24.0f, PAL.muted,
            text_zh_or_en(en, "显示、按键与退出选项", "Display, key mapping and exit"));

    const char *labels_en[] = {"Display settings", "Key mapping", "Exit"};
    const char *labels_zh[] = {"显示设置", "按键映射", "退出"};
    const char *subs_en[] = {"Position · scaling · orientation", "What each pad input sends to MRP", "Leave the running program"};
    const char *subs_zh[] = {"位置 · 缩放方式 · 旋转方向", "设置实体按键发送给 MRP 的按键", "停止当前程序或退出模拟器"};
    const char *nums[] = {"01", "02", "03"};
    float rx = x + 20.0f, rw = w - 40.0f;
    float rows_y = y + 98.0f, row_h = 68.0f, gap = 6.0f;
    for (int i = 0; i < 3; ++i) {
        float ry = rows_y + i * (row_h + gap);
        bool selected = logic->root_focus == i;
        SDL_Color bg = selected ? color_rgba(52, 45, 38, 250) : color_rgba(19, 34, 54, 235);
        SDL_Color border = selected ? color_rgba(255, 184, 77, 190) : color_rgba(45, 68, 98, 220);
        ui_round_outline(ui, rx, ry, rw, row_h, 12.0f, border, bg);
        if (selected) ui_round_rect(ui, rx, ry + 12.0f, 4.0f, row_h - 24.0f, 2.0f, PAL.accent);
        ui_text(ui, rx + 16.0f, ry + 10.0f, 24.0f, selected ? PAL.accent : PAL.faint, nums[i]);
        ui_text_bold(ui, rx + 64.0f, ry + 3.0f, 28.0f, PAL.text, en ? labels_en[i] : labels_zh[i]);
        ui_text_ellipsis(ui, rx + 64.0f, ry + 36.0f, 24.0f, PAL.muted,
                         en ? subs_en[i] : subs_zh[i], rw - 64.0f - 42.0f);
        ui_text_right(ui, rx + rw - 18.0f, ry + 18.0f, 28.0f, selected ? PAL.accent : PAL.faint, ">");
    }
    Hint hints[] = {
        {"十字键", text_zh_or_en(en, "选择", "Select")},
        {"A", text_zh_or_en(en, "确认", "Confirm")},
        {"B", text_zh_or_en(en, "返回", "Back")},
    };
    draw_hints_centered(ui, x + w * 0.5f, y + h - 42.0f, hints, 3, 24.0f);
}

static void render_overlay_display(Ui *ui, App *app) {
    bool en = app->english;
    const AppLogic *logic = &app->logic;
    float w = fminf(604.0f, ui->vw - 20.0f);
    float h = fminf(466.0f, ui->vh - 12.0f);
    float x = (ui->vw - w) * 0.5f, y = (ui->vh - h) * 0.5f;
    overlay_panel(ui, x, y, w, h, 20.0f);
    ui_round_rect(ui, x + 24.0f, y + 12.0f, 30.0f, 4.0f, 2.0f, PAL.accent);
    ui_text_bold(ui, x + 24.0f, y + 24.0f, 32.0f, PAL.text,
                 text_zh_or_en(en, "显示设置", "Display settings"));
    overlay_tag(ui, x + w - 132.0f, y + 16.0f, "DISPLAY");
    ui_text(ui, x + 25.0f, y + 64.0f, 24.0f, PAL.muted,
            text_zh_or_en(en, "更改立即生效并自动保存", "Changes apply immediately and are saved"));

    float rows_y = y + 100.0f, row_h = 58.0f, gap = 4.0f, rx = x + 20.0f, rw = w - 40.0f;
    for (int field = 0; field < DISPLAY_FIELD_COUNT; ++field) {
        float ry = rows_y + field * (row_h + gap);
        bool selected = logic->display_focus == field;
        SDL_Color bg = selected ? color_rgba(47, 43, 40, 250) : color_rgba(18, 33, 53, 235);
        SDL_Color border = selected ? color_rgba(255, 184, 77, 190) : color_rgba(44, 67, 97, 220);
        ui_round_outline(ui, rx, ry, rw, row_h, 12.0f, border, bg);
        if (selected) ui_round_rect(ui, rx, ry + 12.0f, 4.0f, row_h - 24.0f, 2.0f, PAL.accent);
        ui_text_bold(ui, rx + 16.0f, ry + 12.0f, 26.0f, PAL.text,
                     settings_field_label(field, en));
        const char *value = field == 0 ? settings_position_label(app->settings.position, en) :
                            field == 1 ? settings_mode_label(app->settings.mode, en) :
                            field == 2 ? settings_orientation_label(app->settings.orientation, en) :
                                         settings_frame_rate_label(app->settings.frame_rate, en);
        float vw = ui_text_width(ui, 24.0f, value);
        float group_x = rx + rw - 18.0f - (vw + 48.0f);
        ui_text(ui, group_x, ry + 11.0f, 26.0f, selected ? PAL.accent : PAL.faint, "<");
        ui_text(ui, group_x + 20.0f, ry + 13.0f, 24.0f, selected ? PAL.accent_soft : PAL.muted, value);
        ui_text(ui, group_x + 26.0f + vw, ry + 11.0f, 26.0f, selected ? PAL.accent : PAL.faint, ">");
    }

    MrpViewport view = layout_viewport(app->window_width, app->window_height, &app->settings);
    char summary[256];
    if (view.requested_integer > 0 && view.clipped_integer) {
        snprintf(summary, sizeof(summary),
                 en ? "Requested %d×; %d× is the largest fit. Output %d × %d."
                    : "所选 %d× 超出屏幕，当前按 %d× 显示；输出 %d × %d。",
                 view.requested_integer, view.actual_integer, view.rotated_width, view.rotated_height);
    } else {
        snprintf(summary, sizeof(summary),
                 en ? "Current output: %d × %d · %s" : "当前输出：%d × %d · %s",
                 view.rotated_width, view.rotated_height,
                 settings_mode_label(app->settings.mode, en));
    }
    ui_text_ellipsis(ui, x + 24.0f, rows_y + 250.0f, 24.0f, PAL.mint, summary, w - 48.0f);
    Hint hints[] = {
        {"十字键", text_zh_or_en(en, "选择", "Select")},
        {"左右 / A", text_zh_or_en(en, "更改", "Change")},
        {"B", text_zh_or_en(en, "返回", "Back")},
    };
    draw_hints_centered(ui, x + w * 0.5f, y + h - 42.0f, hints, 3, 24.0f);
}

static void draw_scrollbar(Ui *ui, float x, float y, float height, int first, int visible, int count) {
    if (count <= 0) return;
    const float width = 5.0f;
    ui_round_rect(ui, x, y, width, height, width * 0.5f, color_rgba(43, 64, 93, 255));
    if (count <= visible || visible <= 0) {
        ui_round_rect(ui, x, y, width, height, width * 0.5f, PAL.accent);
        return;
    }
    float thumb_h = height * ((float)visible / (float)count);
    if (thumb_h < 18.0f) thumb_h = 18.0f;
    float thumb_y = y + (height - thumb_h) * ((float)first / (float)(count - visible));
    ui_round_rect(ui, x, thumb_y, width, thumb_h, width * 0.5f, PAL.accent);
}

static int default_mapping_value(int source) {
    Settings d;
    settings_defaults(&d);
    return d.mapping[source];
}

static void render_overlay_mapping(Ui *ui, App *app) {
    bool en = app->english;
    const AppLogic *logic = &app->logic;
    float w = fminf(604.0f, ui->vw - 20.0f);
    float h = fminf(466.0f, ui->vh - 12.0f);
    float x = (ui->vw - w) * 0.5f, y = (ui->vh - h) * 0.5f;
    overlay_panel(ui, x, y, w, h, 18.0f);
    ui_round_rect(ui, x + 24.0f, y + 12.0f, 28.0f, 4.0f, 2.0f, PAL.accent);
    ui_text_bold(ui, x + 24.0f, y + 23.0f, 32.0f, PAL.text,
                 text_zh_or_en(en, "按键映射", "Key mapping"));
    char progress[80];
    snprintf(progress, sizeof(progress), "%d / %d", logic->mapping_focus + 1, MAP_SOURCE_COUNT);
    ui_text_right(ui, x + w - 24.0f, y + 24.0f, 24.0f, PAL.accent, progress);
    ui_text(ui, x + 25.0f, y + 62.0f, 24.0f, PAL.muted,
            text_zh_or_en(en, "只影响 MRP；模拟器菜单按键固定", "MRP only · emulator menus stay fixed"));

    const int visible = 8;
    const float row_h = 36.0f, gap = 2.0f;
    float list_y = y + 94.0f;
    int first = logic_mapping_visible_first(logic, visible);
    for (int row = 0; row < visible; ++row) {
        int index = first + row;
        if (index >= MAP_SOURCE_COUNT) break;
        float ry = list_y + row * (row_h + gap);
        bool selected = index == logic->mapping_focus;
        SDL_Color bg = selected ? color_rgba(49, 44, 39, 250) : color_rgba(18, 33, 53, 220);
        SDL_Color border = selected ? color_rgba(255, 184, 77, 170) : color_rgba(41, 62, 90, 160);
        ui_round_outline(ui, x + 16.0f, ry, w - 40.0f, row_h, 8.0f, border, bg);
        if (selected) ui_round_rect(ui, x + 16.0f, ry + 7.0f, 3.0f, row_h - 14.0f, 1.5f, PAL.accent);
        ui_text(ui, x + 32.0f, ry + 2.0f, 24.0f,
                selected ? PAL.text : color_rgba(208, 220, 236, 255),
                settings_source_label(index, en));
        int target = settings_selected_mapping(&app->settings, index);
        SDL_Color target_color = target == MRP_TARGET_NONE ? PAL.faint : (selected ? PAL.accent : PAL.accent_soft);
        ui_text_right(ui, x + w - 30.0f, ry + 2.0f, 24.0f, target_color,
                      settings_target_label(target, en));
    }
    draw_scrollbar(ui, x + w - 22.0f, list_y + 2.0f, visible * (row_h + gap) - gap - 4.0f,
                   first, visible, MAP_SOURCE_COUNT);
    Hint hints[] = {
        {"十字键", text_zh_or_en(en, "选择", "Select")},
        {"A", text_zh_or_en(en, "修改", "Edit")},
        {"X", text_zh_or_en(en, "恢复默认", "Reset")},
        {"B", text_zh_or_en(en, "返回", "Back")},
    };
    draw_hints_centered(ui, x + w * 0.5f, y + h - 42.0f, hints, 4, 24.0f);
}

static void render_overlay_picker(Ui *ui, App *app) {
    bool en = app->english;
    const AppLogic *logic = &app->logic;
    float w = fminf(604.0f, ui->vw - 20.0f);
    float h = fminf(466.0f, ui->vh - 12.0f);
    float x = (ui->vw - w) * 0.5f, y = (ui->vh - h) * 0.5f;
    overlay_panel(ui, x, y, w, h, 18.0f);
    ui_round_rect(ui, x + 24.0f, y + 12.0f, 28.0f, 4.0f, 2.0f, PAL.accent);
    ui_text_bold(ui, x + 24.0f, y + 23.0f, 32.0f, PAL.text,
                 text_zh_or_en(en, "选择目标按键", "Choose target key"));
    char subtitle[256];
    snprintf(subtitle, sizeof(subtitle), "%s  →  %s",
             settings_source_label(logic->mapping_focus, en),
             settings_target_label(settings_selected_mapping(&app->settings, logic->mapping_focus), en));
    ui_text_ellipsis(ui, x + 25.0f, y + 64.0f, 24.0f, PAL.muted, subtitle, w - 50.0f);

    const int visible = 8;
    const float row_h = 36.0f, gap = 2.0f;
    float list_y = y + 102.0f;
    int first = logic_picker_visible_first(logic, visible);
    int assigned = settings_selected_mapping(&app->settings, logic->mapping_focus);
    for (int row = 0; row < visible; ++row) {
        int index = first + row;
        if (index >= MRP_TARGET_CHOICE_COUNT) break;
        float ry = list_y + row * (row_h + gap);
        bool selected = index == logic->picker_focus;
        SDL_Color bg = selected ? color_rgba(49, 44, 39, 250) : color_rgba(18, 33, 53, 220);
        SDL_Color border = selected ? color_rgba(255, 184, 77, 170) : color_rgba(41, 62, 90, 160);
        ui_round_outline(ui, x + 16.0f, ry, w - 40.0f, row_h, 8.0f, border, bg);
        if (selected) ui_round_rect(ui, x + 16.0f, ry + 7.0f, 3.0f, row_h - 14.0f, 1.5f, PAL.accent);
        SDL_Color label_color = index == MRP_TARGET_NONE ? PAL.faint : (selected ? PAL.text : color_rgba(208, 220, 236, 255));
        ui_text(ui, x + 32.0f, ry + 2.0f, 24.0f, label_color, settings_target_label(index, en));
        if (assigned == index) {
            const char *current = text_zh_or_en(en, "当前", "current");
            float tw = ui_text_width(ui, 24.0f, current) + 18.0f;
            ui_round_rect(ui, x + w - 30.0f - tw, ry + 2.0f, tw, 32.0f, 6.0f,
                          color_rgba(83, 216, 179, 26));
            ui_text(ui, x + w - 30.0f - tw + 9.0f, ry + 3.0f, 24.0f, PAL.mint, current);
        }
    }
    draw_scrollbar(ui, x + w - 22.0f, list_y + 2.0f, visible * (row_h + gap) - gap - 4.0f,
                   first, visible, MRP_TARGET_CHOICE_COUNT);
    Hint hints[] = {
        {"十字键", text_zh_or_en(en, "选择", "Select")},
        {"A", text_zh_or_en(en, "确定", "Apply")},
        {"B", text_zh_or_en(en, "返回", "Back")},
    };
    draw_hints_centered(ui, x + w * 0.5f, y + h - 42.0f, hints, 3, 24.0f);
}

static void render_overlay_confirm(Ui *ui, App *app) {
    bool en = app->english;
    const AppLogic *logic = &app->logic;
    float w = fminf(584.0f, ui->vw - 24.0f);
    float h = 320.0f;
    float x = (ui->vw - w) * 0.5f, y = (ui->vh - h) * 0.5f;
    overlay_panel(ui, x, y, w, h, 20.0f);
    const char *tag, *title, *body;
    SDL_Color tag_color = PAL.accent;
    Hint hints[2];
    if (logic->overlay == OVERLAY_CONFIRM_CLEAR_HISTORY) {
        tag = "HISTORY";
        tag_color = PAL.mint;
        title = text_zh_or_en(en, "清除全部历史记录？", "Clear all history?");
        body = text_zh_or_en(en, "只清空历史记录列表，不会删除任何 MRP 文件。",
                             "This clears the history list only. No MRP files are deleted.");
        hints[0].key = "A"; hints[0].label = text_zh_or_en(en, "确认清除", "Clear");
        hints[1].key = "B"; hints[1].label = text_zh_or_en(en, "取消", "Cancel");
    } else if (logic->overlay == OVERLAY_CONFIRM_HOME) {
        tag = "START";
        title = text_zh_or_en(en, "返回主页？", "Return home?");
        body = text_zh_or_en(en, "退出当前 MRP 程序并返回程序库；未保存的进度可能丢失。",
                             "Exit the current MRP program and return to the library. Unsaved progress may be lost.");
        hints[0].key = "A"; hints[0].label = text_zh_or_en(en, "同意并退出", "Agree & exit");
        hints[1].key = "B"; hints[1].label = text_zh_or_en(en, "继续运行", "Keep playing");
    } else if (logic->overlay == OVERLAY_CONFIRM_EXIT_GAME) {
        tag = "MRP";
        tag_color = PAL.rose;
        title = text_zh_or_en(en, "退出当前程序？", "Exit this program?");
        body = text_zh_or_en(en, "将停止当前 MRP 并返回程序库。未保存的进度可能丢失。",
                             "The current MRP stops and you return to the library. Unsaved progress may be lost.");
        hints[0].key = "A"; hints[0].label = text_zh_or_en(en, "退出", "Exit");
        hints[1].key = "B"; hints[1].label = text_zh_or_en(en, "取消", "Cancel");
    } else {
        tag = "EXIT";
        tag_color = PAL.rose;
        title = text_zh_or_en(en, "退出 EasyMrp？", "Exit EasyMrp?");
        body = text_zh_or_en(en, "将结束模拟器并返回 Gizlet 启动器。",
                             "This closes the emulator and returns to the Gizlet Launcher.");
        hints[0].key = "A"; hints[0].label = text_zh_or_en(en, "退出", "Exit");
        hints[1].key = "B"; hints[1].label = text_zh_or_en(en, "取消", "Cancel");
    }
    float tw = ui_text_width(ui, 24.0f, tag) + 24.0f;
    ui_round_rect(ui, x + 24.0f, y + 16.0f, tw, 38.0f, 10.0f, color_alpha(tag_color, 34));
    ui_text_bold(ui, x + 36.0f, y + 20.0f, 24.0f, tag_color, tag);
    ui_text_bold(ui, x + 24.0f, y + 64.0f, 32.0f, PAL.text, title);
    ui_wrapped(ui, x + 24.0f, y + 114.0f, w - 48.0f, 24.0f, PAL.muted, body, 34.0f, false, 0.0f);
    draw_hints_centered(ui, x + w * 0.5f, y + h - 44.0f, hints, 2, 24.0f);
}

static void render_overlay_program_menu(Ui *ui, App *app) {
    bool en = app->english;
    const AppLogic *logic = &app->logic;
    float w = fminf(584.0f, ui->vw - 24.0f);
    float h = fminf(458.0f, ui->vh - 14.0f);
    float x = (ui->vw - w) * 0.5f, y = (ui->vh - h) * 0.5f;
    overlay_panel(ui, x, y, w, h, 18.0f);
    ui_round_rect(ui, x + 24.0f, y + 12.0f, 30.0f, 4.0f, 2.0f, PAL.accent);
    ui_text_bold(ui, x + 24.0f, y + 24.0f, 32.0f, PAL.text,
                 text_zh_or_en(en, "程序菜单", "Program menu"));
    ui_text_right(ui, x + w - 24.0f, y + 24.0f, 24.0f, PAL.faint, "Y");

    char subtitle[384];
    if (logic->program_focus >= 0 && logic->program_focus < app->programs.count) {
        snprintf(subtitle, sizeof(subtitle), "%s%s%s",
                 program_is_favorite(app, &app->programs.items[logic->program_focus])
                     ? text_zh_or_en(en, "[收藏] ", "[Favorite] ") : "",
                 app->programs.items[logic->program_focus].name, "");
    } else {
        snprintf(subtitle, sizeof(subtitle), "%s",
                 text_zh_or_en(en, "没有可选的 MRP 程序", "No MRP program selected"));
    }
    ui_text_ellipsis(ui, x + 25.0f, y + 62.0f, 24.0f, PAL.muted, subtitle, w - 50.0f);

    const char *labels_en[] = {"Add to favorites", "Remove from favorites", "Sort order", "Delete MRP", "Back"};
    const char *labels_zh[] = {"添加收藏", "取消收藏", "排列方式", "删除 MRP", "返回"};
    bool has_program = logic->program_count > 0;
    float rx = x + 16.0f, rw = w - 32.0f;
    float rows_y = y + 98.0f, row_h = 58.0f, gap = 6.0f;
    for (int i = 0; i < 5; ++i) {
        bool disabled = !has_program && (i == 0 || i == 1 || i == 3);
        bool selected = logic->program_menu_focus == i;
        float ry = rows_y + i * (row_h + gap);
        SDL_Color bg = selected ? color_rgba(52, 45, 38, 248) : color_rgba(19, 34, 54, 236);
        SDL_Color border = selected ? color_rgba(255, 184, 77, 190) : color_rgba(45, 68, 98, 220);
        ui_round_outline(ui, rx, ry, rw, row_h, 10.0f, border, bg);
        if (selected) ui_round_rect(ui, rx, ry + 12.0f, 3.0f, row_h - 24.0f, 1.5f, PAL.accent);
        ui_text_bold(ui, rx + 20.0f, ry + 11.0f, 28.0f,
                     disabled ? PAL.faint : (selected ? PAL.accent_soft : PAL.text),
                     en ? labels_en[i] : labels_zh[i]);
        ui_text_right(ui, rx + rw - 18.0f, ry + 11.0f, 28.0f,
                      selected && !disabled ? PAL.accent : PAL.faint, ">");
    }
    Hint hints[] = {
        {"十字键", text_zh_or_en(en, "选择", "Select")},
        {"A", text_zh_or_en(en, "确认", "Confirm")},
        {"B", text_zh_or_en(en, "返回", "Back")},
    };
    draw_hints_centered(ui, x + w * 0.5f, y + h - 42.0f, hints, 3, 24.0f);
}

static void render_overlay_program_sort(Ui *ui, App *app) {
    bool en = app->english;
    const AppLogic *logic = &app->logic;
    float w = fminf(584.0f, ui->vw - 24.0f);
    float h = fminf(410.0f, ui->vh - 16.0f);
    float x = (ui->vw - w) * 0.5f, y = (ui->vh - h) * 0.5f;
    overlay_panel(ui, x, y, w, h, 18.0f);
    ui_text_bold(ui, x + 24.0f, y + 16.0f, 32.0f, PAL.text,
                 text_zh_or_en(en, "排列方式", "Sort order"));
    ui_text(ui, x + 25.0f, y + 58.0f, 24.0f, PAL.muted,
            text_zh_or_en(en, "选择 MRP 列表的排列顺序", "Choose how the MRP list is ordered"));
    const char *labels_en[] = {"Name ↑", "Name ↓", "Size ↑", "Size ↓"};
    const char *labels_zh[] = {"按名称↑", "按名称↓", "按大小↑", "按大小↓"};
    float rx = x + 16.0f, rw = w - 32.0f;
    float rows_y = y + 104.0f, row_h = 54.0f, gap = 6.0f;
    for (int i = 0; i < PROGRAM_SORT_COUNT; ++i) {
        bool selected = logic->program_sort_focus == i;
        float ry = rows_y + i * (row_h + gap);
        SDL_Color bg = selected ? color_rgba(52, 45, 38, 248) : color_rgba(19, 34, 54, 236);
        SDL_Color border = selected ? color_rgba(255, 184, 77, 190) : color_rgba(45, 68, 98, 220);
        ui_round_outline(ui, rx, ry, rw, row_h, 10.0f, border, bg);
        if (selected) ui_round_rect(ui, rx, ry + 11.0f, 3.0f, row_h - 22.0f, 1.5f, PAL.accent);
        ui_text_bold(ui, rx + 20.0f, ry + 10.0f, 28.0f,
                     selected ? PAL.accent_soft : PAL.text, en ? labels_en[i] : labels_zh[i]);
        if (app->settings.sort_mode == i) {
            ui_text_right(ui, rx + rw - 18.0f, ry + 11.0f, 24.0f, PAL.mint,
                          en ? "current" : "当前");
        }
    }
    Hint hints[] = {
        {"十字键", text_zh_or_en(en, "选择", "Select")},
        {"A", text_zh_or_en(en, "确认", "Confirm")},
        {"B", text_zh_or_en(en, "返回", "Back")},
    };
    draw_hints_centered(ui, x + w * 0.5f, y + h - 42.0f, hints, 3, 24.0f);
}

static void render_overlay_delete_program(Ui *ui, App *app) {
    bool en = app->english;
    const AppLogic *logic = &app->logic;
    float w = fminf(584.0f, ui->vw - 24.0f);
    float h = 300.0f;
    float x = (ui->vw - w) * 0.5f, y = (ui->vh - h) * 0.5f;
    overlay_panel(ui, x, y, w, h, 18.0f);
    ui_text_bold(ui, x + 24.0f, y + 20.0f, 32.0f, PAL.text,
                 text_zh_or_en(en, "删除 MRP 文件？", "Delete MRP file?"));
    if (logic->program_focus >= 0 && logic->program_focus < app->programs.count) {
        const Program *p = &app->programs.items[logic->program_focus];
        ui_text_ellipsis(ui, x + 25.0f, y + 66.0f, 26.0f, PAL.accent_soft, p->name, w - 50.0f);
        ui_text_ellipsis(ui, x + 25.0f, y + 98.0f, 24.0f, PAL.muted, p->file_name, w - 50.0f);
    }
    ui_text(ui, x + 25.0f, y + 138.0f, 24.0f, PAL.muted,
            text_zh_or_en(en, "此操作会删除该文件，无法撤销。", "This deletes the file permanently."));
    Hint hints[] = {
        {"A", text_zh_or_en(en, "确认删除", "Delete")},
        {"B", text_zh_or_en(en, "取消", "Cancel")},
    };
    draw_hints_centered(ui, x + w * 0.5f, y + h - 48.0f, hints, 2, 24.0f);
}

static void render_overlay(Ui *ui, App *app) {
    fill_px(ui, 0, 0, ui->width, ui->height, color_rgba(4, 9, 17, 164));
    switch (app->logic.overlay) {
        case OVERLAY_ROOT_MENU: render_overlay_root(ui, app); break;
        case OVERLAY_DISPLAY_SETTINGS: render_overlay_display(ui, app); break;
        case OVERLAY_MAPPING_LIST: render_overlay_mapping(ui, app); break;
        case OVERLAY_MAPPING_PICKER: render_overlay_picker(ui, app); break;
        case OVERLAY_CONFIRM_EXIT_GAME:
        case OVERLAY_CONFIRM_EXIT_APP:
        case OVERLAY_CONFIRM_HOME: render_overlay_confirm(ui, app); break;
        case OVERLAY_CONFIRM_CLEAR_HISTORY: render_overlay_confirm(ui, app); break;
        case OVERLAY_PROGRAM_MENU: render_overlay_program_menu(ui, app); break;
        case OVERLAY_PROGRAM_SORT: render_overlay_program_sort(ui, app); break;
        case OVERLAY_CONFIRM_DELETE_PROGRAM: render_overlay_delete_program(ui, app); break;
        default: break;
    }
}

/* ------------------------------------------------------------------------- */
/* Application state and effects                                             */
/* ------------------------------------------------------------------------- */

static void discover_programs(App *app);

static void app_set_toast(App *app, const char *message, Uint32 duration_ms) {
    snprintf(app->toast, sizeof(app->toast), "%s", message ? message : "");
    app->toast_until = SDL_GetTicks() + duration_ms;
    app->dirty = true;
}

static void render_toast(Ui *ui, App *app) {
    /* SDL_TICKS_PASSED(A, B) means A is at or after B.  The toast is expired
     * only when the current tick has reached toast_until. */
    if (!app->toast[0] || SDL_TICKS_PASSED(SDL_GetTicks(), app->toast_until)) return;
    float tw = ui_text_width(ui, 24.0f, app->toast) + 36.0f;
    if (tw > ui->vw - 32.0f) tw = ui->vw - 32.0f;
    float x = (ui->vw - tw) * 0.5f;
    float y = ui->vh - 52.0f;
    ui_round_outline(ui, x, y, tw, 44.0f, 12.0f, color_rgba(255, 184, 77, 150), color_rgba(12, 25, 42, 248));
    ui_text_ellipsis(ui, x + 18.0f, y + 5.0f, 24.0f, PAL.accent_soft, app->toast, tw - 36.0f);
}

/* ------------------------------------------------------------------------- */
/* Emulator callbacks and integration                                        */
/* ------------------------------------------------------------------------- */

#ifndef EASYMRP_PREVIEW

static void app_open_mrp_dispatch_window(App *app) {
    (void)app;
    easy_graphics_open_dispatch_window();
}
static void app_close_mrp_dispatch_window(App *app) {
    (void)app;
    easy_graphics_close_dispatch_window();
}

/* The real MRP graphics driver lives in rust/core/src/graphics.rs.  This C
 * entry point only forwards the guest framebuffer pointer and refreshes UI
 * dirty flags; Rust owns pacing, the RGB565 frame and SDL present. */
void guiDrawBitmap(uint16_t *bmp, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)x; (void)y; (void)w; (void)h;
    if (!g_app || !bmp) return;
    easy_graphics_draw_bitmap(bmp);
    g_app->frame_dirty = true;
    g_app->dirty = true;
    if (g_app->vm_thread_active) app_wake_ui();
}

int32_t timerStart(uint16_t t) {
    if (!g_app) return -1;
    if (t < 1) t = 1;
    /* Let the main loop call timer() exactly when it is due.  SDL_AddTimer +
     * a pushed event was prone to late/coalesced ticks, accumulated timer
     * events starving input, and a full redraw after every wakeup. */
    g_app->mrp_timer_interval = t;
    Uint64 period = settings_mrp_period_ms(g_app->settings.frame_rate, (unsigned int)t);
    g_app->mrp_timer_due_ms = SDL_GetTicks64() + period;
    g_app->mrp_timer_active = true;
    ++g_app->mrp_timer_arm_generation;
    return 0;
}

int32_t timerStop() {
    if (!g_app) return -1;
    g_app->mrp_timer_active = false;
    g_app->mrp_timer_due_ms = 0;
    ++g_app->mrp_timer_arm_generation;
    return 0;
}

int32_t editCreate(const char *title, const char *text, int32_t type, int32_t max_size) {
    App *app = g_app;
    if (!app || !text || max_size <= 0 || !app->edit_mutex) return -1;
    if (type < TEXT_EDIT_ANY || type > TEXT_EDIT_ALPHA) type = TEXT_EDIT_ANY;
    uint32_t title_text[64];
    uint32_t initial[TEXT_EDIT_MAX_CODEPOINTS];
    int title_length = title ? text_edit_decode_ucs2be((const uint8_t *)title, 128,
                                                        title_text, 64) : 0;
    int initial_length = text_edit_decode_ucs2be((const uint8_t *)text,
                                                 TEXT_EDIT_MAX_CODEPOINTS * 2,
                                                 initial, TEXT_EDIT_MAX_CODEPOINTS);
    SDL_LockMutex(app->edit_mutex);
    if (app->edit_guest_result) {
        my_freeExt(app->edit_guest_result);
        app->edit_guest_result = NULL;
    }
    uint32_t handle = ++app->edit_next_handle;
    if (!handle) handle = app->edit_next_handle = 1;
    app->edit_request_handle = handle;
    app->edit_request_title_length = title_length;
    memcpy(app->edit_request_title, title_text, sizeof(title_text));
    app->edit_request_initial_length = initial_length;
    memcpy(app->edit_request_initial, initial, sizeof(initial));
    app->edit_request_kind = type;
    app->edit_request_max_length = max_size;
    app->edit_request_pending = true;
    app->edit_result_ready = false;
    app->edit_result_handle = 0;
    SDL_UnlockMutex(app->edit_mutex);
    if (app->vm_mutex) {
        SDL_LockMutex(app->vm_mutex);
        app->vm_paused = true;
        SDL_CondSignal(app->vm_cond);
        SDL_UnlockMutex(app->vm_mutex);
    }
    app_wake_ui();
    return (int32_t)handle;
}

int32_t editRelease(int32_t edit) {
    App *app = g_app;
    if (!app || !app->edit_mutex) return -1;
    SDL_LockMutex(app->edit_mutex);
    bool matches = app->edit_result_ready && app->edit_result_handle == (uint32_t)edit;
    if (matches) app->edit_result_ready = false;
    if (app->edit_guest_result && matches) {
        my_freeExt(app->edit_guest_result);
        app->edit_guest_result = NULL;
    }
    SDL_UnlockMutex(app->edit_mutex);
    return 0;
}

char *editGetText(int32_t edit) {
    App *app = g_app;
    if (!app || !app->edit_mutex) return NULL;
    SDL_LockMutex(app->edit_mutex);
    if (!app->edit_result_ready || app->edit_result_handle != (uint32_t)edit) {
        SDL_UnlockMutex(app->edit_mutex);
        return NULL;
    }
    if (!app->edit_guest_result) {
        size_t bytes = ((size_t)app->edit_result_length + 1u) * 2u;
        uint8_t *guest = (uint8_t *)my_mallocExt((uint32_t)bytes);
        if (guest) {
            text_edit_encode_ucs2be(app->edit_result_text, app->edit_result_length,
                                    guest, bytes);
            app->edit_guest_result = (char *)guest;
        }
    }
    char *result = app->edit_guest_result;
    SDL_UnlockMutex(app->edit_mutex);
    return result;
}

#endif

/* ------------------------------------------------------------------------- */
/* SDL/platform glue for the emulator                                        */
/* ------------------------------------------------------------------------- */

static void release_all_physical(App *app) {
    if (!app) return;
    for (int pad = 0; pad < PAD_COUNT; ++pad) {
        LogicEffects fx;
        logic_handle_button(&app->logic, pad, false, &fx);
        /* A focus loss can arrive while an MRP key is held. Forward the
         * releases instead of only clearing host state, otherwise the guest
         * keeps the old direction stuck down. */
        if (fx.count > 0) app_execute_effects(app, &fx);
    }
    app->left_up = app->left_down = app->left_left = app->left_right = false;
    app->right_up = app->right_down = app->right_left = app->right_right = false;
    app->left_axis_x = app->left_axis_y = 0;
    app->right_axis_x = app->right_axis_y = 0;
    app->left_sector = app->right_sector = -1;
    app->trigger_left = app->trigger_right = false;
    memset(app->edit_pad_down, 0, sizeof(app->edit_pad_down));
    app->dirty = true;
}

static void emulator_stop(App *app) {
    if (!app) return;
    app_stop_vm_thread(app);
    if (app->launch_alias[0]) {
        remove(app->launch_alias);
        app->launch_alias[0] = '\0';
    }
#ifndef EASYMRP_PREVIEW
    app->mrp_timer_active = false;
    app->mrp_timer_due_ms = 0;
    if (app->program_started) {
        freeVmrp();
        bridge_reset();
    }
#endif
    program_data_commit();
    app->program_started = false;
    app->active_program = -1;
    app->internal_switch_loading = false;
    app->internal_switch_until_ms = 0;
    app_clear_stick_state(app, false);
    app_clear_stick_state(app, true);
    if (app->edit_active) SDL_StopTextInput();
    app->edit_active = false;
    app->edit_request_pending = false;
    app->edit_result_ready = false;
    app->edit_guest_result = NULL;
    memset(app->edit_pad_down, 0, sizeof(app->edit_pad_down));
    app->focus_release_deadline_ms = 0;
}

#ifndef EASYMRP_PREVIEW
static void send_mrp_key(App *app, int key, bool pressed) {
    if (!app->program_started) return;
    if (app->vm_thread_active) {
        /* The guest is driven by the VM thread: hand the key over and let
         * the UI thread return to the SDL event loop immediately. */
        app_vm_post_key(app, key, pressed);
        return;
    }
    app_open_mrp_dispatch_window(app);
    event(pressed ? MR_KEY_PRESS : MR_KEY_RELEASE, key, 0);
    app_close_mrp_dispatch_window(app);
}
#else
static void send_mrp_key(App *app, int key, bool pressed) {
    (void)app; (void)key; (void)pressed;
}
#endif

/* Legacy MRP guests (and Windows' ANSI file API in the smoke harness) can
 * fail when a program filename contains non-ASCII characters even though the
 * content itself is valid.  For such a program only, create a hidden
 * ASCII-named link/copy inside the configured directory, launch that alias,
 * and remove our alias when the program stops.  The user's original .mrp is
 * never removed, renamed or modified. */
static bool mrp_path_needs_alias(const char *path) {
    if (!path) return false;
    for (const unsigned char *p = (const unsigned char *)path; *p; ++p) {
        if (*p >= 0x80) return true;
    }
    return false;
}

static bool create_launch_alias(const Program *program, char *out, size_t out_size) {
    const char *alias = ".easymrp_launch.mrp";
    remove(alias); /* stale hidden alias from a killed previous process */
#ifdef _WIN32
    wchar_t source_wide[MAX_PATH_LEN];
    wchar_t alias_wide[64];
    if (!MultiByteToWideChar(CP_UTF8, 0, program->path, -1, source_wide, MAX_PATH_LEN)) return false;
    for (wchar_t *p = source_wide; *p; ++p) {
        if (*p == L'/') *p = L'\\';
    }
    MultiByteToWideChar(CP_UTF8, 0, alias, -1, alias_wide, 64);
    if (CreateHardLinkW(alias_wide, source_wide, NULL)) {
        snprintf(out, out_size, "%s", alias);
        return true;
    }
    FILE *source = _wfopen(source_wide, L"rb");
#else
    if (!program->linked && link(program->path, alias) == 0) {
        snprintf(out, out_size, "%s", alias);
        return true;
    }
    FILE *source = fopen(program->path, "rb");
#endif
    if (!source) return false;
    FILE *target = fopen(alias, "wb");
    if (!target) {
        fclose(source);
        return false;
    }
    bool ok = true;
    char buffer[65536];
    size_t got;
    while ((got = fread(buffer, 1, sizeof(buffer), source)) > 0) {
        if (fwrite(buffer, 1, got, target) != got) { ok = false; break; }
    }
    if (ferror(source)) ok = false;
    if (fclose(target) != 0) ok = false;
    fclose(source);
    if (!ok) {
        remove(alias);
        return false;
    }
    snprintf(out, out_size, "%s", alias);
    return true;
}

static bool emulator_start(App *app, const Program *program, char *error, size_t error_size) {
    if (error) error[0] = '\0';
    emulator_stop(app);
    /* Clear the previous program's frame before the guest starts drawing.
     * The guest usually paints its first list/menu frame during startVmrp();
     * clearing after a successful start would overwrite that frame and leave
     * the screen black until the player presses a key to trigger a redraw. */
    memset(app->framebuffer, 0, sizeof(app->framebuffer));
    int panel_w = program->screen_width >= 64 ? program->screen_width : MRP_FB_WIDTH;
    int panel_h = program->screen_height >= 64 ? program->screen_height : MRP_FB_HEIGHT;
    app->mrp_screen_width = panel_w;
    app->mrp_screen_height = panel_h;
#ifndef EASYMRP_PREVIEW
    easy_graphics_set_resolution((unsigned int)panel_w, (unsigned int)panel_h);
    easy_graphics_clear();
#endif
    app->frame_dirty = true;
#ifndef EASYMRP_PREVIEW
    if (!file_exists(app->ext_path)) {
        if (error) snprintf(error, error_size, "缺少 runtime/cfunction.ext");
        SDL_Log("EasyMrp: cfunction.ext not found at %s", app->ext_path);
        return false;
    }
    {
        ResourcePackStatus pack;
        if (!resource_pack_prepare(app->resource_pack_path, app->runtime_root, &pack)) {
            if (error) snprintf(error, error_size, "资源包修复失败：%s", pack.detail);
            SDL_Log("EasyMrp: resource pack failed: %s (%s)", pack.detail, app->resource_pack_path);
            return false;
        }
    }
    /* vmrp.c reads the extension path from this variable.  It must be set
     * before changing to the Mythroad working directory, because the
     * packaged file lives beside the executable. */
    setenv("EASYMRP_EXT_PATH", app->ext_path, 1);
    if (chdir(app->data_root) != 0) {
        if (error) snprintf(error, error_size, "无法进入 MRP 目录：%s", app->data_root);
        return false;
    }
    /* Snapshot after resource self-repair. MRP-created files/dirs stay in
     * place; the manifest only remembers new paths for deletion cleanup. */
    program_data_begin(app->data_root, app->save_dir, program->rel_path);
    /* CWD is the chosen data directory itself.  The file bridge translates
     * the guest's leading virtual "mythroad/" prefix to ".", so any custom
     * directory name works without a symlink or self-referential folder. */
    char launch_name[MAX_PATH_LEN];
    snprintf(launch_name, sizeof(launch_name), "%s", program->rel_path);
    app->launch_alias[0] = '\0';
    if (program->linked || mrp_path_needs_alias(program->rel_path)) {
        if (create_launch_alias(program, launch_name, sizeof(launch_name))) {
            snprintf(app->launch_alias, sizeof(app->launch_alias), "%s", launch_name);
        } else {
            SDL_Log("EasyMrp: could not create launch alias for %s; trying original name", program->path);
        }
    }
    g_vmrp_error_jmp_armed = 1;
    if (setjmp(g_vmrp_error_jmp) != 0) {
        g_vmrp_error_jmp_armed = 0;
        freeVmrp();
        bridge_reset();
        app->mrp_timer_active = false;
        if (app->launch_alias[0]) {
            remove(app->launch_alias);
            app->launch_alias[0] = '\0';
        }
        if (error) snprintf(error, error_size, "模拟器核心打开失败");
        SDL_Log("EasyMrp: VM raised a fatal error while starting %s", program->path);
        return false;
    }
#ifndef EASYMRP_PREVIEW
    vmrp_set_screen_size((unsigned int)panel_w, (unsigned int)panel_h);
#endif
    int result = startVmrp(launch_name, "start.mr", NULL);
    g_vmrp_error_jmp_armed = 0;
    if (result == MR_SUCCESS && !g_mrp_exit_requested) {
        app->program_started = true;
        app->frame_dirty = true;
        (void)send_mrp_key;
        return true;
    }
    if (result != MR_SUCCESS) {
        if (error) snprintf(error, error_size, "MRP 核心初始化失败：%s",
                            g_vmrp_last_error[0] ? g_vmrp_last_error : "未知原因");
        SDL_Log("EasyMrp: startVmrp failed for %s (result=%d, stage=%s)",
                program->path, result, g_vmrp_last_error);
    } else {
        if (error) snprintf(error, error_size, "程序启动后立即退出（可能不兼容）");
        SDL_Log("EasyMrp: MRP requested exit during startup: %s", program->path);
    }
    freeVmrp();
    bridge_reset();
    app->mrp_timer_active = false;
    if (app->launch_alias[0]) {
        remove(app->launch_alias);
        app->launch_alias[0] = '\0';
    }
    return false;
#else
    (void)app; (void)program;
    if (error) snprintf(error, error_size, "此桌面预览不包含 ARM 模拟核心");
    return false;
#endif
}

static void app_execute_effects(App *app, LogicEffects *effects);

static void app_load_program(App *app, int index) {
    if (index < 0 || index >= app->all_programs.count) return;
    app_clear_stick_state(app, false);
    app_clear_stick_state(app, true);
    const Program *program = &app->all_programs.items[index];
    char error[256];
    if (emulator_start(app, program, error, sizeof(error))) {
        app->active_program = index;
        app->library_repeat_active = false;
        app_record_history(app, program->rel_path);
        app_rebuild_library_view(app, program->rel_path);
        logic_set_running(&app->logic);
        app->dirty = true;
        app_start_vm_thread(app);
    } else {
        program_data_cancel();
        char message[512];
        snprintf(message, sizeof(message), "%s %s：%s",
                 app->english ? "Could not start" : "无法启动", program->name,
                 error[0] ? error : (app->english ? "unknown error" : "未知错误"));
        app_set_toast(app, message, 6000);
        SDL_Log("EasyMrp: load program failed: %s", message);
    }
}

#ifndef EASYMRP_PREVIEW
/* Release starts run the blocking guest/core initialization on a helper
 * thread so the main UI thread can keep animating the spinner.  The UI owns
 * all SDL rendering; the worker only calls emulator_start() and writes the
 * result fields below before waking the main thread. */
static int SDLCALL app_start_program_worker(void *arg) {
    App *app = (App *)arg;
    int index = app->starting_program_index;
    if (index >= 0 && index < app->all_programs.count) {
        app->starting_program_ok = emulator_start(
            app, &app->all_programs.items[index],
            app->starting_program_error, sizeof(app->starting_program_error));
    } else {
        app->starting_program_ok = false;
        snprintf(app->starting_program_error, sizeof(app->starting_program_error),
                 "无效的程序索引");
    }
    SDL_AtomicSet(&app->start_done, 1);
    app_wake_ui();
    return 0;
}

static void app_begin_program_start(App *app, int index) {
    if (!app || index < 0 || index >= app->all_programs.count) return;
    app->starting_program_index = index;
    snprintf(app->starting_program_name, sizeof(app->starting_program_name), "%s",
             app->all_programs.items[index].name);
    app->starting_program_error[0] = '\0';
    app->starting_program_ok = false;
    app->starting_program = true;
    app_library_reset_repeat(app);
    app->starting_program_started_ms = SDL_GetTicks64();
    SDL_AtomicSet(&app->start_done, 0);
    app->dirty = true;
    app->start_thread = SDL_CreateThread(app_start_program_worker, "easy-mrp-start", app);
    if (!app->start_thread) {
        app->starting_program = false;
        app_set_toast(app, app->english ? "Could not start loader thread" : "无法创建启动线程", 4000);
    }
}

static void app_finalize_program_start(App *app) {
    if (!app || !app->start_thread || SDL_AtomicGet(&app->start_done) == 0) return;
    SDL_WaitThread(app->start_thread, NULL);
    app->start_thread = NULL;
    bool ok = app->starting_program_ok;
    app->starting_program = false;
    if (ok) {
        int index = app->starting_program_index;
        const Program *program = &app->all_programs.items[index];
        app->active_program = index;
        app->library_repeat_active = false;
        app_record_history(app, program->rel_path);
        app_rebuild_library_view(app, program->rel_path);
        logic_set_running(&app->logic);
        app_start_vm_thread(app);
    } else {
        program_data_cancel();
        char message[512];
        snprintf(message, sizeof(message), "%s %s：%s",
                 app->english ? "Could not start" : "无法启动",
                 app->starting_program_name,
                 app->starting_program_error[0]
                     ? app->starting_program_error
                     : (app->english ? "unknown error" : "未知错误"));
        app_set_toast(app, message, 6000);
        SDL_Log("EasyMrp: load program failed: %s", message);
    }
    app->dirty = true;
}

/* Window-close / final teardown while a start worker is still running.  The
 * result is intentionally not installed into the UI; emulator_stop() will
 * free any runtime the worker managed to create. */
static void app_join_start_thread(App *app) {
    if (!app || !app->start_thread) return;
    SDL_WaitThread(app->start_thread, NULL);
    app->start_thread = NULL;
    app->starting_program = false;
}
#endif

/* ------------------------------------------------------------------------- */
/* MRP directory browser                                                     */
/* ------------------------------------------------------------------------- */

static void app_finish_game_exit(App *app) {
    if (!app || !app->program_started) return;
    /* Join the VM worker thread before touching any runtime state. */
    app_stop_vm_thread(app);
    /* Present the library before tearing the VM down.  freeVmrp() destroys
     * the JIT cache/guest allocation and used to leave the last game frame
     * frozen on screen for the whole teardown. */
    logic_set_library(&app->logic, app->programs.count);
    app->starting_program = false;
    app->internal_switch_loading = false;
    app->dirty = true;
    render_scene(app);
    app->dirty = false;
    emulator_stop(app);
    app->dirty = true;
}

static void app_execute_effects(App *app, LogicEffects *effects) {
    for (int i = 0; i < effects->count; ++i) {
        LogicEffect *effect = &effects->items[i];
        switch (effect->kind) {
            case LOGIC_EFFECT_MRP_EVENT:
                send_mrp_key(app, effect->value, effect->pressed != 0);
                break;
            case LOGIC_EFFECT_SAVE_SETTINGS:
                settings_save(&app->settings, app->settings_path);
                break;
            case LOGIC_EFFECT_LOAD_PROGRAM:
                if (effect->value < 0 || effect->value >= app->programs.count) break;
                {
                    const char *rel = app->programs.items[effect->value].rel_path;
                    int canonical = app_find_program_by_rel(app, rel);
                    if (canonical < 0) break;
#ifdef EASYMRP_PREVIEW
                    if (app->capture_mode) {
                        app_load_program(app, canonical);
                        return;
                    }
#endif
                    /* Draw the loading modal first, then do the blocking start
                     * on the next main-loop iteration. */
                    snprintf(app->starting_program_name, sizeof(app->starting_program_name), "%s",
                             app->programs.items[effect->value].name);
                    app->pending_load_index = canonical;
                    return;
                }
            case LOGIC_EFFECT_EXIT_GAME:
                app_finish_game_exit(app);
                break;
            case LOGIC_EFFECT_EXIT_APP:
                app->running = false;
                break;
            case LOGIC_EFFECT_REFRESH_PROGRAMS:
                app_refresh_programs(app);
                app_set_toast(app, app->english ? "List refreshed" : "程序列表已刷新", 1800);
                break;
            case LOGIC_EFFECT_SET_FAVORITE:
                app_toggle_favorite(app, effect->value != 0);
                break;
            case LOGIC_EFFECT_SET_PROGRAM_SORT:
                app_resort_programs(app);
                break;
            case LOGIC_EFFECT_DELETE_PROGRAM:
                app_delete_program(app, effect->value);
                break;
            case LOGIC_EFFECT_SET_LIBRARY_TAB:
                app->library_repeat_active = false;
                app->logic.library_tab = effect->value;
                app->logic.program_focus = 0;
                app->library_scroll = 0;
                app_rebuild_library_view(app, NULL);
                break;
            case LOGIC_EFFECT_LIBRARY_PAGE:
                app_library_reset_repeat(app);
                app_library_page(app, effect->value);
                break;
            case LOGIC_EFFECT_CLEAR_HISTORY:
                app_clear_history(app);
                break;
            default:
                break;
        }
    }
    app->dirty = true;
}

/* Dismiss the time-only netpay processing spinner.  Input is deliberately
 * never blocked or released by this notice: buttons keep working normally
 * while it is visible. */
static void app_update_jump_loading(App *app) {
    if (!app->internal_switch_loading) return;
    Uint64 now = SDL_GetTicks64();
    if (now >= app->internal_switch_until_ms) {
        app->internal_switch_loading = false;
        app->internal_switch_until_ms = 0;
        app->dirty = true;
    }
}

static void app_handle_pad(App *app, int pad, bool pressed) {
    pad = logic_effective_pad(pad, app->swap_ab);
    if (app->edit_active) {
        app_text_edit_handle_pad(app, pad, pressed);
        return;
    }
    /* The startup spinner is modal: until the worker reports success/failure,
     * keep controller input away from both the library and the guest.  Still
     * consume the release of the library A press that launched the loader so
     * it cannot remain stuck down when gameplay begins. */
    if (app->starting_program) {
        if (!pressed && app->logic.pad_down[pad]) {
            LogicEffects release_effects;
            logic_handle_button(&app->logic, pad, false, &release_effects);
        }
        return;
    }
    LogicEffects effects;
    logic_handle_button(&app->logic, pad, pressed, &effects);
    app_execute_effects(app, &effects);
    if (app->logic.screen == APP_SCREEN_LIBRARY) app_library_sync_scroll(app);
    if (!pressed) {
        if (app->library_repeat_active && app->library_repeat_pad == pad)
            app_library_reset_repeat(app);
    } else if ((pad == PAD_DPAD_UP || pad == PAD_DPAD_DOWN) &&
               app->logic.screen == APP_SCREEN_LIBRARY &&
               app->logic.overlay == OVERLAY_NONE && app->logic.program_count > 0) {
        Uint64 now = SDL_GetTicks64();
        app->library_repeat_active = true;
        app->library_repeat_pad = pad;
        app->library_repeat_start_ms = now;
        app->library_repeat_next_ms = now + LIBRARY_REPEAT_DELAY_MS;
    }
    if (app->logic.screen != APP_SCREEN_LIBRARY || app->logic.overlay != OVERLAY_NONE)
        app_library_reset_repeat(app);
    /* The emulator menu belongs to the UI thread.  Opening/closing an overlay
     * arms or releases the VM pause immediately (absolute wake: the cond
     * signal wakes the VM thread even if it is waiting for a timer). */
    app_vm_set_paused(app, app->logic.overlay != OVERLAY_NONE || app->edit_active);
    app->dirty = true;
}

/* Called from the main loop without waiting for another hardware event.
 * Repeats the held D-pad direction in the library, accelerating from the
 * slower interval to the fastest value by three seconds after the press. */
static void app_library_repeat_tick(App *app) {
    if (!app->library_repeat_active) return;
    int pad = app->library_repeat_pad;
    if (app->logic.screen != APP_SCREEN_LIBRARY || app->logic.overlay != OVERLAY_NONE ||
        app->logic.program_count <= 0 || pad < 0 || pad >= PAD_COUNT ||
        !app->logic.pad_down[pad]) {
        app_library_reset_repeat(app);
        return;
    }
    Uint64 now = SDL_GetTicks64();
    if (now < app->library_repeat_next_ms) return;
    int direction = pad == PAD_DPAD_DOWN ? 1 : -1;
    logic_move_program_focus(&app->logic, direction);
    app_library_sync_scroll(app);
    app->dirty = true;
    Uint64 held = now - app->library_repeat_start_ms;
    unsigned int held_ms = held > 0xffffffffULL ? 0xffffffffu : (unsigned int)held;
    unsigned int interval = logic_library_repeat_interval_ms(held_ms);
    app->library_repeat_next_ms = now + interval;
}

/* ------------------------------------------------------------------------- */
/* Program list loading and settings                                         */
/* ------------------------------------------------------------------------- */

static void discover_programs(App *app) {
    ProgramList list;
    memset(&list, 0, sizeof(list));
    const char *root = NULL;
    if (app->forced_root[0]) {
        root = app->forced_root;
    } else {
        const char *env_root = getenv("EASYMRP_MRP_DIR");
        root = (env_root && *env_root) ? env_root : app->data_root;
    }
    snprintf(app->mrp_root, sizeof(app->mrp_root), "%s", root);
    scan_programs_from_root(root, &list);
    app->all_programs = list;
}

static void app_favorites_path(const App *app, char *out, size_t out_size) {
    join_path(out, out_size, app->save_dir, "favorites.txt");
}

static void app_load_favorites(App *app) {
    app->favorites[0] = '\0';
    char path[MAX_PATH_LEN];
    app_favorites_path(app, path, sizeof(path));
    FILE *file = fopen(path, "rb");
    if (!file) return;
    size_t got = fread(app->favorites, 1, sizeof(app->favorites) - 1, file);
    app->favorites[got] = '\0';
    fclose(file);
}

static bool app_write_favorites(const App *app) {
    char path[MAX_PATH_LEN];
    app_favorites_path(app, path, sizeof(path));
    FILE *file = fopen(path, "wb");
    if (!file) return false;
    size_t length = strlen(app->favorites);
    bool ok = fwrite(app->favorites, 1, length, file) == length;
    if (fclose(file) != 0) ok = false;
    return ok;
}

static bool favorite_line_is(const char *line, size_t length, const char *relative) {
    while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r' ||
                          line[length - 1] == ' ' || line[length - 1] == '\t')) {
        --length;
    }
    while (length > 0 && (*line == ' ' || *line == '\t')) {
        ++line;
        --length;
    }
    return length == strlen(relative) && strncmp(line, relative, length) == 0;
}

static void app_history_path(const App *app, char *out, size_t out_size) {
    join_path(out, out_size, app->save_dir, "history.txt");
}

static bool app_write_history(const App *app) {
    char path[MAX_PATH_LEN];
    app_history_path(app, path, sizeof(path));
    FILE *file = fopen(path, "wb");
    if (!file) return false;
    size_t length = strlen(app->history);
    bool ok = fwrite(app->history, 1, length, file) == length;
    if (fclose(file) != 0) ok = false;
    return ok;
}

static void app_load_history(App *app) {
    app->history[0] = '\0';
    char path[MAX_PATH_LEN];
    app_history_path(app, path, sizeof(path));
    FILE *file = fopen(path, "rb");
    if (!file) return;
    size_t got = fread(app->history, 1, sizeof(app->history) - 1, file);
    app->history[got] = '\0';
    fclose(file);
}

static void app_clear_history(App *app) {
    app->history[0] = '\0';
    bool written = app_write_history(app);
    app->logic.program_focus = 0;
    app->library_scroll = 0;
    app_rebuild_library_view(app, NULL);
    app_set_toast(app, written
        ? (app->english ? "History cleared" : "历史记录已清除")
        : (app->english ? "Could not save history" : "清除历史记录失败"),
        written ? 2000 : 3000);
    app->dirty = true;
}

/* Move a successfully started program to the front of the persisted history.
 * The file stores relative paths (one per line), newest first. */
static void app_record_history(App *app, const char *relative) {
    if (!app || !relative || !*relative) return;
    char next[sizeof(app->history)];
    next[0] = '\0';
    size_t used = 0;
    size_t rel_len = strlen(relative);
    if (rel_len + 1 < sizeof(next)) {
        memcpy(next, relative, rel_len);
        used = rel_len;
        next[used++] = '\n';
        next[used] = '\0';
    }
    const char *p = app->history;
    while (*p && used + 2 < sizeof(next)) {
        const char *newline = strchr(p, '\n');
        size_t length = newline ? (size_t)(newline - p) : strlen(p);
        if (!favorite_line_is(p, length, relative)) {
            size_t clean = length;
            while (clean > 0 && (p[clean - 1] == '\r' || p[clean - 1] == ' ' || p[clean - 1] == '\t')) --clean;
            if (clean > 0 && used + clean + 1 < sizeof(next)) {
                memcpy(next + used, p, clean);
                used += clean;
                next[used++] = '\n';
                next[used] = '\0';
            }
        }
        if (!newline) break;
        p = newline + 1;
    }
    snprintf(app->history, sizeof(app->history), "%s", next);
    (void)app_write_history(app);
}

static void app_remove_history_relative(App *app, const char *relative) {
    char next[sizeof(app->history)];
    next[0] = '\0';
    size_t used = 0;
    const char *p = app->history;
    while (*p) {
        const char *newline = strchr(p, '\n');
        size_t length = newline ? (size_t)(newline - p) : strlen(p);
        if (!favorite_line_is(p, length, relative)) {
            size_t clean = length;
            while (clean > 0 && (p[clean - 1] == '\r' || p[clean - 1] == ' ' || p[clean - 1] == '\t')) --clean;
            if (clean > 0 && used + clean + 1 < sizeof(next)) {
                memcpy(next + used, p, clean);
                used += clean;
                next[used++] = '\n';
                next[used] = '\0';
            }
        }
        if (!newline) break;
        p = newline + 1;
    }
    snprintf(app->history, sizeof(app->history), "%s", next);
}

static bool program_is_favorite(const App *app, const Program *program) {
    if (!app || !program) return false;
    const char *p = app->favorites;
    while (*p) {
        const char *newline = strchr(p, '\n');
        size_t length = newline ? (size_t)(newline - p) : strlen(p);
        if (favorite_line_is(p, length, program->rel_path)) return true;
        if (!newline) break;
        p = newline + 1;
    }
    return false;
}

static void app_library_sync_scroll(App *app) {
    int count = app->programs.count;
    int rows = app->library_visible_rows;
    if (rows < 1) rows = 1;
    int first = app->library_scroll;
    if (first < 0) first = 0;
    int max_first = count > rows ? count - rows : 0;
    if (first > max_first) first = max_first;
    int focus = app->logic.program_focus;
    if (focus < 0) focus = 0;
    if (focus >= count && count > 0) focus = count - 1;
    if (count > 0) {
        if (focus < first) first = focus;
        else if (focus >= first + rows) first = focus - rows + 1;
    } else {
        first = 0;
    }
    if (first > max_first) first = max_first;
    if (first < 0) first = 0;
    app->library_scroll = first;
}

static void app_library_reset_repeat(App *app) {
    app->library_repeat_active = false;
    app->library_repeat_pad = -1;
    app->library_repeat_start_ms = 0;
    app->library_repeat_next_ms = 0;
}

static void app_library_page(App *app, int direction) {
    int count = app->programs.count;
    if (count <= 0) return;
    int rows = app->library_visible_rows;
    if (rows < 1) rows = 4;
    int first = app->library_scroll;
    int max_first = count > rows ? count - rows : 0;
    int new_first = first + (direction > 0 ? rows : -rows);
    if (new_first < 0) new_first = 0;
    if (new_first > max_first) new_first = max_first;
    if (new_first == first) return; /* already on the first/last page */
    first = new_first;
    app->logic.program_focus = first;
    app->library_scroll = first;
    app_library_sync_scroll(app);
    app->dirty = true;
}

/* Projects the canonical sorted library into the active tab.  The caller can
 * preserve the selected program by relative path. */
static void app_rebuild_library_view(App *app, const char *keep_relative) {
    ProgramList *all = &app->all_programs;
    ProgramList *view = &app->programs;
    int old_focus = app->logic.program_focus;
    int tab = app->logic.library_tab;
    if (tab < 0 || tab >= LIBRARY_TAB_COUNT) {
        tab = LIBRARY_TAB_ALL;
        app->logic.library_tab = tab;
    }
    view->count = 0;
    if (tab == LIBRARY_TAB_ALL) {
        view->count = all->count;
        if (all->count > 0) memcpy(view->items, all->items, (size_t)all->count * sizeof(Program));
    } else if (tab == LIBRARY_TAB_FAVORITES) {
        for (int i = 0; i < all->count && view->count < MAX_PROGRAMS; ++i) {
            if (program_is_favorite(app, &all->items[i])) view->items[view->count++] = all->items[i];
        }
    } else {
        const char *p = app->history;
        while (*p && view->count < MAX_PROGRAMS) {
            const char *newline = strchr(p, '\n');
            size_t length = newline ? (size_t)(newline - p) : strlen(p);
            for (int i = 0; i < all->count; ++i) {
                if (!favorite_line_is(p, length, all->items[i].rel_path)) continue;
                bool duplicate = false;
                for (int j = 0; j < view->count; ++j)
                    if (strcmp(view->items[j].rel_path, all->items[i].rel_path) == 0) duplicate = true;
                if (!duplicate) view->items[view->count++] = all->items[i];
                break;
            }
            if (!newline) break;
            p = newline + 1;
        }
    }
    int focus = old_focus;
    if (keep_relative && *keep_relative) {
        for (int i = 0; i < view->count; ++i) {
            if (strcmp(view->items[i].rel_path, keep_relative) == 0) { focus = i; break; }
        }
    }
    if (focus >= view->count) focus = view->count - 1;
    if (focus < 0) focus = 0;
    logic_update_program_count(&app->logic, view->count);
    app->logic.program_focus = focus;
    app_library_sync_scroll(app);
}

static int app_library_count_for_tab(const App *app, int tab) {
    if (tab == LIBRARY_TAB_ALL) return app->all_programs.count;
    if (tab == LIBRARY_TAB_FAVORITES) {
        int count = 0;
        for (int i = 0; i < app->all_programs.count; ++i)
            if (program_is_favorite(app, &app->all_programs.items[i])) ++count;
        return count;
    }
    int count = 0;
    const char *p = app->history;
    while (*p) {
        const char *newline = strchr(p, '\n');
        size_t length = newline ? (size_t)(newline - p) : strlen(p);
        for (int i = 0; i < app->all_programs.count; ++i) {
            if (favorite_line_is(p, length, app->all_programs.items[i].rel_path)) {
                ++count;
                break;
            }
        }
        if (!newline) break;
        p = newline + 1;
    }
    return count;
}

static void app_remove_favorite_relative(App *app, const char *relative) {
    char next[sizeof(app->favorites)];
    next[0] = '\0';
    size_t used = 0;
    const char *p = app->favorites;
    while (*p) {
        const char *newline = strchr(p, '\n');
        size_t length = newline ? (size_t)(newline - p) : strlen(p);
        if (!favorite_line_is(p, length, relative)) {
            size_t clean = length;
            while (clean > 0 && (p[clean - 1] == '\r' || p[clean - 1] == ' ' || p[clean - 1] == '\t')) --clean;
            if (clean > 0 && used + clean + 1 < sizeof(next)) {
                memcpy(next + used, p, clean);
                used += clean;
                next[used++] = '\n';
                next[used] = '\0';
            }
        }
        if (!newline) break;
        p = newline + 1;
    }
    snprintf(app->favorites, sizeof(app->favorites), "%s", next);
}

static void app_toggle_favorite(App *app, bool add) {
    if (!app || app->logic.program_focus < 0 || app->logic.program_focus >= app->programs.count) return;
    const Program *program = &app->programs.items[app->logic.program_focus];
    char rel_path[MAX_PATH_LEN], display_name[256];
    snprintf(rel_path, sizeof(rel_path), "%s", program->rel_path);
    snprintf(display_name, sizeof(display_name), "%s", program->name);
    bool present = program_is_favorite(app, program);
    char message[512];
    if (add && present) {
        snprintf(message, sizeof(message), app->english ? "\"%s\" is already a favorite" : "“%s”已在收藏中", program->name);
        app_set_toast(app, message, 2000);
        return;
    }
    if (!add && !present) {
        snprintf(message, sizeof(message), app->english ? "\"%s\" is not a favorite" : "“%s”尚未收藏", program->name);
        app_set_toast(app, message, 2000);
        return;
    }
    if (add) {
        size_t used = strlen(app->favorites);
        size_t need = strlen(program->rel_path) + 1;
        if (used + need + 1 >= sizeof(app->favorites)) {
            app_set_toast(app, app->english ? "Favorites list is full" : "收藏列表已满", 2500);
            return;
        }
        if (used > 0 && app->favorites[used - 1] != '\n') app->favorites[used++] = '\n';
        memcpy(app->favorites + used, program->rel_path, strlen(program->rel_path));
        used += strlen(program->rel_path);
        app->favorites[used++] = '\n';
        app->favorites[used] = '\0';
    } else {
        app_remove_favorite_relative(app, program->rel_path);
    }
    if (!app_write_favorites(app)) {
        app_set_toast(app, app->english ? "Could not save favorites" : "保存收藏失败", 3000);
        app_rebuild_library_view(app, rel_path);
        return;
    }
    snprintf(message, sizeof(message), add
             ? (app->english ? "Added to favorites: %s" : "已添加收藏：%s")
             : (app->english ? "Removed from favorites: %s" : "已取消收藏：%s"), display_name);
    app_set_toast(app, message, 2000);
    app_rebuild_library_view(app, rel_path);
    app->dirty = true;
}

static int program_compare(const Program *a, const Program *b, int mode) {
    int cmp = 0;
    if (mode == PROGRAM_SORT_SIZE_ASC || mode == PROGRAM_SORT_SIZE_DESC) {
        cmp = (a->size > b->size) - (a->size < b->size);
        if (mode == PROGRAM_SORT_SIZE_DESC) cmp = -cmp;
        if (cmp == 0) cmp = strcasecmp_one(a->name, b->name);
    } else {
        cmp = strcasecmp_one(a->name, b->name);
        if (mode == PROGRAM_SORT_NAME_DESC) cmp = -cmp;
    }
    if (cmp == 0) cmp = strcmp(a->rel_path, b->rel_path);
    return cmp;
}

static void app_sort_programs(App *app) {
    int mode = settings_valid_sort_mode(app->settings.sort_mode)
                   ? app->settings.sort_mode : PROGRAM_SORT_NAME_ASC;
    ProgramList *all = &app->all_programs;
    for (int i = 1; i < all->count; ++i) {
        Program key = all->items[i];
        int j = i - 1;
        while (j >= 0 && program_compare(&all->items[j], &key, mode) > 0) {
            all->items[j + 1] = all->items[j];
            --j;
        }
        all->items[j + 1] = key;
    }
}

static int app_find_program_by_rel(const App *app, const char *relative) {
    if (!relative || !*relative) return -1;
    for (int i = 0; i < app->all_programs.count; ++i) {
        if (strcmp(app->all_programs.items[i].rel_path, relative) == 0) return i;
    }
    return -1;
}

static void app_resort_programs(App *app) {
    char keep[MAX_PATH_LEN];
    keep[0] = '\0';
    int old_focus = app->logic.program_focus;
    if (old_focus >= 0 && old_focus < app->programs.count) {
        snprintf(keep, sizeof(keep), "%s", app->programs.items[old_focus].rel_path);
    }
    app_sort_programs(app);
    app_rebuild_library_view(app, keep);
    app->dirty = true;
}

static void app_refresh_programs(App *app) {
    char keep[MAX_PATH_LEN];
    keep[0] = '\0';
    int old_focus = app->logic.program_focus;
    if (old_focus >= 0 && old_focus < app->programs.count) {
        snprintf(keep, sizeof(keep), "%s", app->programs.items[old_focus].rel_path);
    }
    /* X refresh must re-run the startup linking pass as well as rescanning
     * the three app folders.  Otherwise a game copied into /home/EasyMrp,
     * /media/tf1/EasyMrp or /media/tf2/EasyMrp while EasyMrp is already open
     * has not been linked into its app folder yet and refresh looks dead. */
    app_prepare_mythroad_layout(app);
    discover_programs(app);
    app_sort_programs(app);
    app_rebuild_library_view(app, keep);
    app->dirty = true;
}

/* index is an index into the current filtered view (app->programs). */
static bool app_delete_program(App *app, int index) {
    if (!app || index < 0 || index >= app->programs.count) return false;
    char path[MAX_PATH_LEN], relative[MAX_PATH_LEN], name[256], message[512];
    snprintf(path, sizeof(path), "%s", app->programs.items[index].path);
    snprintf(relative, sizeof(relative), "%s", app->programs.items[index].rel_path);
    snprintf(name, sizeof(name), "%s", app->programs.items[index].name);
    if (remove(path) != 0) {
        snprintf(message, sizeof(message), app->english ? "Could not delete %s" : "删除 %s 失败", name);
        app_set_toast(app, message, 3000);
        return false;
    }
    program_data_delete_for(app->data_root, app->save_dir, relative);
    app_remove_favorite_relative(app, relative);
    app_remove_history_relative(app, relative);
    (void)app_write_favorites(app);
    (void)app_write_history(app);
    app->logic.program_focus = index;
    discover_programs(app);
    app_sort_programs(app);
    app_rebuild_library_view(app, NULL);
    snprintf(message, sizeof(message), app->english ? "Deleted %s" : "已删除 %s", name);
    app_set_toast(app, message, 2500);
    app->dirty = true;
    return true;
}

#ifndef _WIN32
static bool app_copy_file_bytes(const char *from, const char *to) {
    FILE *src = fopen(from, "rb");
    if (!src) return false;
    FILE *dst = fopen(to, "wb");
    if (!dst) { fclose(src); return false; }
    bool ok = true;
    char buffer[65536];
    size_t got;
    while ((got = fread(buffer, 1, sizeof(buffer), src)) > 0) {
        if (fwrite(buffer, 1, got, dst) != got) { ok = false; break; }
    }
    if (ferror(src)) ok = false;
    if (fclose(dst) != 0) ok = false;
    fclose(src);
    if (!ok) remove(to);
    return ok;
}

/* Link every regular .mrp directly inside one legacy EasyMrp folder into its
 * mapped application folder under save/mythroad.  Only a link is created:
 * the source stays untouched and is never followed if it is itself a link.
 * Existing destination files are never overwritten.  symlink is preferred;
 * hard link and finally a private copy are safe fallbacks for filesystems
 * that cannot link (e.g. the read-only exFAT TF cards). */
static void app_link_mrps_from_source(const char *source_dir, const char *dest_dir) {
    ensure_dir_recursive(dest_dir);
    DIR *source = opendir(source_dir);
    if (!source) return;
    struct dirent *entry;
    while ((entry = readdir(source)) != NULL) {
        const char *name = entry->d_name;
        if (name[0] == '.' || !has_mrp_extension(name)) continue;
        char srcpath[MAX_PATH_LEN], dstpath[MAX_PATH_LEN];
        join_path(srcpath, sizeof(srcpath), source_dir, name);
        struct stat src_st;
        if (lstat(srcpath, &src_st) != 0 || !S_ISREG(src_st.st_mode)) continue;
        join_path(dstpath, sizeof(dstpath), dest_dir, name);
        struct stat dst_st;
        if (lstat(dstpath, &dst_st) == 0) {
            if (S_ISLNK(dst_st.st_mode)) {
                char target[MAX_PATH_LEN];
                ssize_t n = readlink(dstpath, target, sizeof(target) - 1);
                if (n > 0) {
                    target[n] = '\0';
                    if (strcmp(target, srcpath) == 0) continue; /* already linked */
                }
            }
            continue; /* never overwrite a user file or foreign link */
        }
        if (symlink(srcpath, dstpath) == 0) continue;
        if (link(srcpath, dstpath) == 0) continue;
        char temporary[MAX_PATH_LEN + 32];
        snprintf(temporary, sizeof(temporary), "%s.easymrp-link.tmp", dstpath);
        if (!app_copy_file_bytes(srcpath, temporary) || rename(temporary, dstpath) != 0)
            remove(temporary);
    }
    closedir(source);
}

static bool app_path_is_under(const char *path, const char *directory) {
    size_t length = strlen(directory);
    while (length > 1 && directory[length - 1] == '/') --length;
    if (length == 0 || strncmp(path, directory, length) != 0) return false;
    return path[length] == '\0' || path[length] == '/';
}

/* Delete a legacy address alias only when it is a symlink and resolves inside
 * this app's own mythroad runtime.  This deliberately never removes a real
 * folder (for example a user-owned /media/tf1/mythroad directory) or a link
 * pointing anywhere else. */
static void app_remove_owned_old_alias(const char *alias, const char *runtime_root) {
    struct stat st;
    if (lstat(alias, &st) != 0 || !S_ISLNK(st.st_mode)) return;
    char target[MAX_PATH_LEN];
    ssize_t n = readlink(alias, target, sizeof(target) - 1);
    if (n <= 0) return;
    target[n] = '\0';
    char resolved[MAX_PATH_LEN];
    if (realpath(alias, resolved) != NULL) snprintf(target, sizeof(target), "%s", resolved);
    char root_real[MAX_PATH_LEN];
    const char *root = runtime_root;
    if (realpath(runtime_root, root_real) != NULL) root = root_real;
    if (app_path_is_under(target, root) || app_path_is_under(target, runtime_root))
        (void)unlink(alias);
}

/* v0.2.1 startup path logic.  The bundled resource archive is extracted to
 * runtime_root later by resource_pack_prepare(); this function only creates
 * the three empty app folders and fills them with safe links to user MRPs:
 *   /home/EasyMrp       -> <save>/mythroad/app176220
 *   /media/tf1/EasyMrp  -> <save>/mythroad/app240320
 *   /media/tf2/EasyMrp  -> <save>/mythroad/app240400
 * It deliberately does not move or copy existing MRP files; the user updates
 * files manually.  EasyMrp-owned old compatibility symlinks (/home/mythroad,
 * /media/tf1/mythroad, /media/tf2/mythroad) are deleted so only the new
 * /home/EasyMrp, /media/tf{1,2}/EasyMrp sources and three app folders remain
 * in use. */
static void app_prepare_mythroad_layout(App *app) {
    const char *env_app = getenv("GIZLET_APP_DIR");
    if (!env_app || !*env_app || !app->runtime_root[0]) return;
    ensure_dir_recursive(app->runtime_root);
    for (int i = 0; i < MRP_ALIAS_COUNT; ++i)
        app_remove_owned_old_alias(kOldMrpAliases[i], app->runtime_root);
    for (int i = 0; i < MRP_ALIAS_COUNT; ++i) {
        char folder[MAX_PATH_LEN];
        join_path(folder, sizeof(folder), app->runtime_root, kMrpDirFolders[i]);
        ensure_dir_recursive(folder);
        app_link_mrps_from_source(kMrpLinkSources[i], folder);
    }
}
#else
static void app_prepare_mythroad_layout(App *app) { (void)app; }
#endif

static void app_initialize_paths(App *app, const char *save_dir_arg, const char *data_dir_arg) {
    char cwd[MAX_PATH_LEN];
    if (!getcwd_one(cwd, sizeof(cwd))) strcpy(cwd, ".");
    const char *env_app = getenv("GIZLET_APP_DIR");
    if (env_app && *env_app) snprintf(app->app_dir, sizeof(app->app_dir), "%s", env_app);
    else snprintf(app->app_dir, sizeof(app->app_dir), "%s", cwd);
    trim_trailing_slashes(app->app_dir);

    const char *env_save = getenv("GIZLET_SAVE_DIR");
    if (env_save && *env_save) snprintf(app->save_dir, sizeof(app->save_dir), "%s", env_save);
    else if (save_dir_arg && *save_dir_arg) snprintf(app->save_dir, sizeof(app->save_dir), "%s", save_dir_arg);
    else join_path(app->save_dir, sizeof(app->save_dir), cwd, "save");
    trim_trailing_slashes(app->save_dir);
    if (!file_exists(app->save_dir)) ensure_dir_recursive(app->save_dir);
    join_path(app->settings_path, sizeof(app->settings_path), app->save_dir, "settings.ini");
    join_path(app->ext_path, sizeof(app->ext_path), app->app_dir, "runtime/cfunction.ext");
    if (!file_exists(app->ext_path)) {
        join_path(app->ext_path, sizeof(app->ext_path), cwd, "runtime/cfunction.ext");
    }
    join_path(app->resource_pack_path, sizeof(app->resource_pack_path), app->app_dir, "runtime/mythroad.zip");
    if (!file_exists(app->resource_pack_path)) {
        join_path(app->resource_pack_path, sizeof(app->resource_pack_path), cwd, "runtime/mythroad.zip");
    }
    settings_defaults(&app->settings);
#ifdef EASYMRP_PREVIEW
    if (!app->fresh_settings)
#endif
    settings_load(&app->settings, app->settings_path);

    /* Bundled resources live in the app's writable save area.  The library
     * scans the three mapped subfolders there (see kMrpDirFolders), which are
     * populated by safe links from the legacy EasyMrp folders at startup. */
    join_path(app->runtime_root, sizeof(app->runtime_root), app->save_dir, "mythroad");
    trim_trailing_slashes(app->runtime_root);
    snprintf(app->default_data_root, sizeof(app->default_data_root), "%s", app->runtime_root);

    const char *env_data = getenv("EASYMRP_DATA_DIR");
    if (data_dir_arg && *data_dir_arg) {
        /* Explicit developer/preview override (capture scripts, tests). */
        snprintf(app->data_root, sizeof(app->data_root), "%s", data_dir_arg);
    } else if (env_data && *env_data) {
        snprintf(app->data_root, sizeof(app->data_root), "%s", env_data);
    } else {
        snprintf(app->data_root, sizeof(app->data_root), "%s", app->runtime_root);
        /* The old directory-setting value is obsolete; no UI sets it now. */
        app->settings.data_dir[0] = '\0';
#ifndef _WIN32
        if (env_app && *env_app) app_prepare_mythroad_layout(app);
#endif
    }
    trim_trailing_slashes(app->data_root);
    if (app->full_runtime) {
        if (ensure_dir_recursive(app->data_root)) {
            char resolved[MAX_PATH_LEN];
            if (fullpath_one(resolved, sizeof(resolved), app->data_root)) {
                snprintf(app->data_root, sizeof(app->data_root), "%s", resolved);
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* SDL input handling                                                        */
/* ------------------------------------------------------------------------- */

enum {
    STICK_BIT_UP = 1u << 0,
    STICK_BIT_DOWN = 1u << 1,
    STICK_BIT_LEFT = 1u << 2,
    STICK_BIT_RIGHT = 1u << 3
};

/* Eight 45-degree sectors around the stick.  A cardinal sector is one button;
 * a diagonal sector is the two adjacent buttons held together:
 *   0 R, 1 R+D, 2 D, 3 D+L, 4 L, 5 L+U, 6 U, 7 U+R. */
static int stick_sector_mask(int sector) {
    static const int masks[8] = {
        STICK_BIT_RIGHT,
        STICK_BIT_RIGHT | STICK_BIT_DOWN,
        STICK_BIT_DOWN,
        STICK_BIT_DOWN | STICK_BIT_LEFT,
        STICK_BIT_LEFT,
        STICK_BIT_LEFT | STICK_BIT_UP,
        STICK_BIT_UP,
        STICK_BIT_UP | STICK_BIT_RIGHT,
    };
    sector %= 8;
    if (sector < 0) sector += 8;
    return masks[sector];
}

static int stick_pad_for_bit(bool right_stick, int bit) {
    if (bit == STICK_BIT_UP) return right_stick ? PAD_RSTICK_UP : PAD_LSTICK_UP;
    if (bit == STICK_BIT_DOWN) return right_stick ? PAD_RSTICK_DOWN : PAD_LSTICK_DOWN;
    if (bit == STICK_BIT_LEFT) return right_stick ? PAD_RSTICK_LEFT : PAD_LSTICK_LEFT;
    if (bit == STICK_BIT_RIGHT) return right_stick ? PAD_RSTICK_RIGHT : PAD_LSTICK_RIGHT;
    return -1;
}

static bool *stick_flag_for_bit(App *app, bool right_stick, int bit) {
    if (right_stick) {
        if (bit == STICK_BIT_UP) return &app->right_up;
        if (bit == STICK_BIT_DOWN) return &app->right_down;
        if (bit == STICK_BIT_LEFT) return &app->right_left;
        if (bit == STICK_BIT_RIGHT) return &app->right_right;
    } else {
        if (bit == STICK_BIT_UP) return &app->left_up;
        if (bit == STICK_BIT_DOWN) return &app->left_down;
        if (bit == STICK_BIT_LEFT) return &app->left_left;
        if (bit == STICK_BIT_RIGHT) return &app->left_right;
    }
    return NULL;
}

static void app_clear_stick_state(App *app, bool right_stick) {
    bool **flags = right_stick
        ? (bool *[]){&app->right_up, &app->right_down, &app->right_left, &app->right_right}
        : (bool *[]){&app->left_up, &app->left_down, &app->left_left, &app->left_right};
    for (int i = 0; i < 4; ++i) {
        if (!*flags[i]) continue;
        *flags[i] = false;
        int pad = stick_pad_for_bit(right_stick, 1 << i);
        /* pad_down is preserved across library/running transitions, so a
         * synthetic stick direction must get its matching release when its
         * logical stick state is cleared on mode change or stop. */
        if (pad >= 0) app_handle_pad(app, pad, false);
    }
    if (right_stick) app->right_sector = -1;
    else app->left_sector = -1;
}

/*
 * Analog sticks are quantized into four virtual buttons.  Each button owns a
 * 45-degree cardinal sector; each 45-degree sector between two adjacent
 * cardinal buttons presses both buttons.  Hysteresis around sector boundaries
 * keeps stick jitter from generating press/release storms.
 *
 * At a diagonal, the direction that was not already held when entering the
 * diagonal is pressed last, so the existing new-press priority sees it as the
 * newer direction.  When both are new (entering a diagonal straight from the
 * dead zone), the more aligned direction is pressed first and the less aligned
 * ("not yet reached") direction last.  Releases are LIFO (newest first) so the
 * single-key fallback in src/logic.c restores the right older key.
 */
static void app_process_stick(App *app, bool right_stick, Sint16 x, Sint16 y) {
    bool *up = right_stick ? &app->right_up : &app->left_up;
    bool *down = right_stick ? &app->right_down : &app->left_down;
    bool *left = right_stick ? &app->right_left : &app->left_left;
    bool *right = right_stick ? &app->right_right : &app->left_right;
    int *sector = right_stick ? &app->right_sector : &app->left_sector;

    int old_mask = 0;
    if (*up) old_mask |= STICK_BIT_UP;
    if (*down) old_mask |= STICK_BIT_DOWN;
    if (*left) old_mask |= STICK_BIT_LEFT;
    if (*right) old_mask |= STICK_BIT_RIGHT;

    const long long enter_sq = 12000LL * 12000LL;
    const long long release_sq = 7500LL * 7500LL;
    long long radius_sq = (long long)x * (long long)x + (long long)y * (long long)y;

    if (*sector < 0) {
        if (radius_sq < enter_sq) return;
    } else if (radius_sq <= release_sq) {
        int remaining = old_mask;
        while (remaining) {
            int pick = 0;
            int order = -1;
            for (int bit = STICK_BIT_UP; bit <= STICK_BIT_RIGHT; bit <<= 1) {
                if (!(remaining & bit)) continue;
                int pad = stick_pad_for_bit(right_stick, bit);
                int source_order = (pad >= 0 && pad < MAP_SOURCE_COUNT) ? (int)app->logic.source_order[pad] : 0;
                if (order < 0 || source_order > order) {
                    order = source_order;
                    pick = bit;
                }
            }
            remaining &= ~pick;
            bool *flag = stick_flag_for_bit(app, right_stick, pick);
            if (flag) *flag = false;
            int pad = stick_pad_for_bit(right_stick, pick);
            if (pad >= 0) app_handle_pad(app, pad, false);
        }
        *sector = -1;
        return;
    }

    float angle = atan2f((float)y, (float)x) * 57.29577951308232f;
    if (angle < 0.0f) angle += 360.0f;
    int candidate = (int)floorf((angle + 22.5f) / 45.0f) % 8;
    if (candidate < 0) candidate += 8;

    int next = *sector;
    if (*sector >= 0) {
        float center = (float)(*sector) * 45.0f;
        float delta = angle - center;
        if (delta > 180.0f) delta -= 360.0f;
        if (delta < -180.0f) delta += 360.0f;
        const float hysteresis = 6.0f;
        next = (fabsf(delta) <= 22.5f + hysteresis) ? *sector : candidate;
    } else {
        next = candidate;
    }

    int desired = stick_sector_mask(next);
    int removed = old_mask & ~desired;
    while (removed) {
        int pick = 0;
        int order = -1;
        for (int bit = STICK_BIT_UP; bit <= STICK_BIT_RIGHT; bit <<= 1) {
            if (!(removed & bit)) continue;
            int pad = stick_pad_for_bit(right_stick, bit);
            int source_order = (pad >= 0 && pad < MAP_SOURCE_COUNT) ? (int)app->logic.source_order[pad] : 0;
            if (order < 0 || source_order > order) {
                order = source_order;
                pick = bit;
            }
        }
        removed &= ~pick;
        bool *flag = stick_flag_for_bit(app, right_stick, pick);
        if (flag) *flag = false;
        int pad = stick_pad_for_bit(right_stick, pick);
        if (pad >= 0) app_handle_pad(app, pad, false);
    }

    int added = desired & ~old_mask;
    if (added) {
        /* Score each new direction by alignment with the stick vector.  A
         * larger score is the direction already reached; the smaller score
         * is the not-yet-reached button and must be pressed last. */
        int bits[4];
        long long scores[4];
        int count = 0;
        static const int order_bits[4] = {
            STICK_BIT_RIGHT, STICK_BIT_DOWN, STICK_BIT_LEFT, STICK_BIT_UP
        };
        for (int i = 0; i < 4; ++i) {
            int bit = order_bits[i];
            if (!(added & bit)) continue;
            long long score = 0;
            if (bit == STICK_BIT_UP) score = -(long long)y;
            else if (bit == STICK_BIT_DOWN) score = (long long)y;
            else if (bit == STICK_BIT_LEFT) score = -(long long)x;
            else if (bit == STICK_BIT_RIGHT) score = (long long)x;
            bits[count] = bit;
            scores[count] = score;
            ++count;
        }
        for (int i = 1; i < count; ++i) {
            int bit = bits[i];
            long long score = scores[i];
            int j = i - 1;
            while (j >= 0 && scores[j] < score) {
                bits[j + 1] = bits[j];
                scores[j + 1] = scores[j];
                --j;
            }
            bits[j + 1] = bit;
            scores[j + 1] = score;
        }
        for (int i = 0; i < count; ++i) {
            bool *flag = stick_flag_for_bit(app, right_stick, bits[i]);
            if (flag) *flag = true;
            int pad = stick_pad_for_bit(right_stick, bits[i]);
            if (pad >= 0) app_handle_pad(app, pad, true);
        }
    }
    *sector = next;
}

static void app_process_controller_axis(App *app, Uint8 axis, Sint16 value) {
    if (axis == SDL_CONTROLLER_AXIS_LEFTX) {
        app->left_axis_x = value;
        if (app->logic.screen == APP_SCREEN_RUNNING && app->program_started)
            app_process_stick(app, false, app->left_axis_x, app->left_axis_y);
        else app_clear_stick_state(app, false);
        return;
    }
    if (axis == SDL_CONTROLLER_AXIS_LEFTY) {
        app->left_axis_y = value;
        if (app->logic.screen == APP_SCREEN_RUNNING && app->program_started)
            app_process_stick(app, false, app->left_axis_x, app->left_axis_y);
        else app_clear_stick_state(app, false);
        return;
    }
    if (axis == SDL_CONTROLLER_AXIS_RIGHTX) {
        app->right_axis_x = value;
        if (app->logic.screen == APP_SCREEN_RUNNING && app->program_started)
            app_process_stick(app, true, app->right_axis_x, app->right_axis_y);
        else app_clear_stick_state(app, true);
        return;
    }
    if (axis == SDL_CONTROLLER_AXIS_RIGHTY) {
        app->right_axis_y = value;
        if (app->logic.screen == APP_SCREEN_RUNNING && app->program_started)
            app_process_stick(app, true, app->right_axis_x, app->right_axis_y);
        else app_clear_stick_state(app, true);
        return;
    }
    if (axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) {
        bool was = app->trigger_left;
        if (value > 13000) app->trigger_left = true;
        else if (value < 7000) app->trigger_left = false;
        if (was != app->trigger_left) app_handle_pad(app, PAD_L2, app->trigger_left);
    } else if (axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
        bool was = app->trigger_right;
        if (value > 13000) app->trigger_right = true;
        else if (value < 7000) app->trigger_right = false;
        if (was != app->trigger_right) app_handle_pad(app, PAD_R2, app->trigger_right);
    }
}

static int controller_button_to_pad(Uint8 button) {
    switch (button) {
        /* Gizlet OS update: the controller A/B labels now follow SDL's
         * standard south=A / east=B.  Keep those labels as-is here;
         * GIZLET_SWAP_AB is still applied once afterwards in
         * app_handle_pad(). */
        case SDL_CONTROLLER_BUTTON_A: return logic_sdl_ab_to_pad(true);
        case SDL_CONTROLLER_BUTTON_B: return logic_sdl_ab_to_pad(false);
        case SDL_CONTROLLER_BUTTON_X: return PAD_X;
        case SDL_CONTROLLER_BUTTON_Y: return PAD_Y;
        case SDL_CONTROLLER_BUTTON_BACK: return PAD_SELECT;
        case SDL_CONTROLLER_BUTTON_START: return PAD_START;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return PAD_L1;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return PAD_R1;
        case SDL_CONTROLLER_BUTTON_LEFTSTICK: return PAD_L3;
        case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return PAD_R3;
        case SDL_CONTROLLER_BUTTON_DPAD_UP: return PAD_DPAD_UP;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return PAD_DPAD_DOWN;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return PAD_DPAD_LEFT;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return PAD_DPAD_RIGHT;
        default: return -1;
    }
}

static int keyboard_to_pad(SDL_Keycode key) {
    switch (key) {
        case SDLK_UP: return PAD_DPAD_UP;
        case SDLK_DOWN: return PAD_DPAD_DOWN;
        case SDLK_LEFT: return PAD_DPAD_LEFT;
        case SDLK_RIGHT: return PAD_DPAD_RIGHT;
        case SDLK_z: return PAD_A;
        case SDLK_x: return PAD_B;
        case SDLK_c: return PAD_Y;
        case SDLK_v: return PAD_X;
        case SDLK_RETURN: case SDLK_KP_ENTER: return PAD_START;
        case SDLK_BACKSPACE: case SDLK_TAB: return PAD_SELECT;
        case SDLK_ESCAPE: return PAD_B;
        case SDLK_q: return PAD_L1;
        case SDLK_e: return PAD_R1;
        case SDLK_f: return PAD_L2;
        case SDLK_r: return PAD_R2;
        case SDLK_SPACE: return PAD_L3;
        case SDLK_i: return PAD_LSTICK_UP;
        case SDLK_k: return PAD_LSTICK_DOWN;
        case SDLK_j: return PAD_LSTICK_LEFT;
        case SDLK_l: return PAD_LSTICK_RIGHT;
        case SDLK_u: return PAD_RSTICK_LEFT;
        case SDLK_o: return PAD_RSTICK_RIGHT;
        case SDLK_g: return PAD_R3;
        default: return -1;
    }
}

static void app_handle_event(App *app, SDL_Event *event) {
    switch (event->type) {
        case SDL_QUIT:
            app->running = false;
            break;
        case SDL_WINDOWEVENT:
            if (event->window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                event->window.event == SDL_WINDOWEVENT_RESIZED ||
                event->window.event == SDL_WINDOWEVENT_EXPOSED ||
                event->window.event == SDL_WINDOWEVENT_SHOWN ||
                event->window.event == SDL_WINDOWEVENT_RESTORED ||
                event->window.event == SDL_WINDOWEVENT_MAXIMIZED ||
                event->window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                if (event->window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                    app->focus_release_deadline_ms = 0;
                }
                app->dirty = true;
            } else if (event->window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                if (app->focus_release_deadline_ms == 0) {
                    app->focus_release_deadline_ms = SDL_GetTicks64() + 250;
                }
            }
            break;
        case SDL_RENDER_TARGETS_RESET:
        case SDL_RENDER_DEVICE_RESET:
            app->dirty = true;
            break;
        case SDL_KEYDOWN: {
            if (event->key.repeat) break;
            SDL_Keycode key = event->key.keysym.sym;
            if (key == SDLK_F11) {
                Uint32 flags = SDL_GetWindowFlags(app->window);
                SDL_SetWindowFullscreen(app->window, (flags & SDL_WINDOW_FULLSCREEN_DESKTOP) ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                app->dirty = true;
                break;
            }
            if (app->edit_active) {
                if (key == SDLK_BACKSPACE) {
                    text_edit_backspace(&app->edit);
                    app->dirty = true;
                    break;
                }
                if (key == SDLK_ESCAPE) {
                    app_text_edit_finish(app, false);
                    break;
                }
                /* Printable keys are committed through SDL_TEXTINPUT (which
                 * also carries desktop IME text); only navigation/confirm
                 * keys act as controller shortcuts in the editor. */
                int pad = keyboard_to_pad(key);
                if (pad == PAD_DPAD_UP || pad == PAD_DPAD_DOWN || pad == PAD_DPAD_LEFT ||
                    pad == PAD_DPAD_RIGHT || pad == PAD_START)
                    app_handle_pad(app, pad, true);
                break;
            }
            int pad = keyboard_to_pad(key);
            if (pad >= 0) app_handle_pad(app, pad, true);
            break;
        }
        case SDL_KEYUP: {
            int pad = keyboard_to_pad(event->key.keysym.sym);
            if (pad >= 0) app_handle_pad(app, pad, false);
            break;
        }
        case SDL_TEXTEDITING:
            if (app->edit_active) {
                snprintf(app->edit_ime_preedit, sizeof(app->edit_ime_preedit), "%s", event->edit.text);
                app->dirty = true;
            }
            break;
        case SDL_TEXTINPUT:
            if (app->edit_active) {
                (void)text_edit_external_utf8(&app->edit, event->text.text);
                app->edit_ime_preedit[0] = '\0';
                app->dirty = true;
            }
            break;
        case SDL_CONTROLLERDEVICEADDED: {
            if (!app->controller) {
                app->controller = SDL_GameControllerOpen(event->cdevice.which);
                if (!app->controller) {
                    app_set_toast(app, "无法打开手柄", 3000);
                } else {
                }
            }
            break;
        }
        case SDL_CONTROLLERDEVICEREMOVED: {
            if (app->controller) {
                SDL_Joystick *joy = SDL_GameControllerGetJoystick(app->controller);
                SDL_JoystickID id = SDL_JoystickInstanceID(joy);
                if (id == event->cdevice.which) {
                    release_all_physical(app);
                    SDL_GameControllerClose(app->controller);
                    app->controller = NULL;
                }
            }
            break;
        }
        case SDL_CONTROLLERBUTTONDOWN:
        case SDL_CONTROLLERBUTTONUP: {
            int pad = controller_button_to_pad(event->cbutton.button);
            if (pad >= 0) app_handle_pad(app, pad, event->type == SDL_CONTROLLERBUTTONDOWN);
            break;
        }
        case SDL_CONTROLLERAXISMOTION:
            app_process_controller_axis(app, event->caxis.axis, event->caxis.value);
            break;
        case SDL_USEREVENT:
            /* VM-thread repaint request / network wake: repaint on the UI
             * thread (which is the only thread allowed to touch SDL render). */
            app->dirty = true;
            break;
        default:
            break;
    }
}

/* ------------------------------------------------------------------------- */
/* Emulator <-> runtime decoupling                                           */
/* ------------------------------------------------------------------------- */

#ifndef EASYMRP_PREVIEW

/* Wake the UI thread from SDL_WaitEvent / request a repaint.  Safe to call
 * from any thread (SDL_PushEvent is documented thread-safe). */
static void app_wake_ui(void) {
    SDL_Event ev;
    SDL_zero(ev);
    ev.type = SDL_USEREVENT;
    ev.user.code = 0x564D; /* "VM" */
    SDL_PushEvent(&ev);
}

#define VM_KEY_QUEUE_CAP 256
typedef struct VmKeyCmd { int code; int p0; int p1; } VmKeyCmd;
static VmKeyCmd g_vm_keyq[VM_KEY_QUEUE_CAP];
static int g_vm_keyq_head = 0, g_vm_keyq_tail = 0;

/* Called on the UI thread: queue a guest key event for the VM thread.  The
 * UI thread never calls event() itself while the worker is running. */
static bool app_vm_post_event(App *app, int code, int p0, int p1) {
    if (!app || !app->vm_thread_active || !app->vm_mutex) return false;
    SDL_LockMutex(app->vm_mutex);
    int next = (g_vm_keyq_tail + 1) % VM_KEY_QUEUE_CAP;
    if (next == g_vm_keyq_head) {
        SDL_UnlockMutex(app->vm_mutex);
        return false;
    }
    g_vm_keyq[g_vm_keyq_tail].code = code;
    g_vm_keyq[g_vm_keyq_tail].p0 = p0;
    g_vm_keyq[g_vm_keyq_tail].p1 = p1;
    g_vm_keyq_tail = next;
    SDL_CondSignal(app->vm_cond);
    SDL_UnlockMutex(app->vm_mutex);
    return true;
}

static bool app_vm_post_key(App *app, int key, bool pressed) {
    return app_vm_post_event(app, pressed ? MR_KEY_PRESS : MR_KEY_RELEASE, key, 0);
}

/* UI-owned pause intent (an emulator overlay is open).  Always signal the
 * VM thread: it either parks at once or resumes without waiting for a timer. */
static void app_vm_set_paused(App *app, bool paused) {
    if (!app) return;
    if (!app->vm_mutex) { app->vm_paused = paused; return; }
    SDL_LockMutex(app->vm_mutex);
    bool changed = app->vm_paused != paused;
    app->vm_paused = paused;
    if (changed) SDL_CondSignal(app->vm_cond);
    SDL_UnlockMutex(app->vm_mutex);
}

static int app_vm_thread_main(void *arg) {
    App *app = (App *)arg;
    for (;;) {
        VmKeyCmd batch[16];
        int n = 0;
        bool stop, paused;
        SDL_LockMutex(app->vm_mutex);
        for (;;) {
            stop = app->vm_thread_stop;
            if (stop) break;
            paused = app->vm_paused;
            if (!paused) {
                if (g_vm_keyq_head != g_vm_keyq_tail) break;
                if (app->program_started && app->mrp_timer_active &&
                    SDL_GetTicks64() >= app->mrp_timer_due_ms) break;
            }
            Uint32 timeout = 1000;
            if (!paused && app->program_started && app->mrp_timer_active) {
                Sint64 rem = (Sint64)app->mrp_timer_due_ms - (Sint64)SDL_GetTicks64();
                timeout = rem <= 0 ? 0 : (Uint32)(rem > 1000 ? 1000 : rem);
            }
            SDL_CondWaitTimeout(app->vm_cond, app->vm_mutex, timeout);
        }
        if (!stop) {
            while (n < 16 && g_vm_keyq_head != g_vm_keyq_tail) {
                batch[n++] = g_vm_keyq[g_vm_keyq_head];
                g_vm_keyq_head = (g_vm_keyq_head + 1) % VM_KEY_QUEUE_CAP;
            }
        }
        SDL_UnlockMutex(app->vm_mutex);
        if (stop) break;

        for (int i = 0; i < n && !g_mrp_exit_requested; ++i) {
            app_open_mrp_dispatch_window(app);
            event(batch[i].code, batch[i].p0, batch[i].p1);
            app_close_mrp_dispatch_window(app);
        }
        if (g_mrp_exit_requested) { app_wake_ui(); continue; }

        /* While an emulator overlay is open the runtime is parked: no timer,
         * no network poll.  Keys queued before the pause (the releases from
         * logic_handle_button's release_all_mrp) were delivered above. */
        if (paused) continue;

        network_poll();
        if (g_mrp_exit_requested) { app_wake_ui(); continue; }

        SDL_LockMutex(app->vm_mutex);
        paused = app->vm_paused;
        SDL_UnlockMutex(app->vm_mutex);
        if (paused) continue;

        if (app->program_started && app->mrp_timer_active &&
            SDL_GetTicks64() >= app->mrp_timer_due_ms) {
            unsigned int armed_before = app->mrp_timer_arm_generation;
            app_open_mrp_dispatch_window(app);
            timer();
            app_close_mrp_dispatch_window(app);
            if (g_mrp_exit_requested) { app_wake_ui(); continue; }
            if (app->program_started && app->mrp_timer_active &&
                app->mrp_timer_arm_generation == armed_before) {
                Uint64 period = settings_mrp_period_ms(app->settings.frame_rate,
                                                       app->mrp_timer_interval);
                if (period < 1) period = 1;
                Uint64 now = SDL_GetTicks64();
                Uint64 next = app->mrp_timer_due_ms + period;
                app->mrp_timer_due_ms = next > now ? next : now + period;
            }
        }
        if (g_mrp_exit_requested) app_wake_ui();
    }
    return 0;
}

static void app_stop_vm_thread(App *app) {
    if (!app || !app->vm_thread_active) return;
    SDL_LockMutex(app->vm_mutex);
    app->vm_thread_stop = true;
    SDL_CondSignal(app->vm_cond);
    SDL_UnlockMutex(app->vm_mutex);
    SDL_WaitThread(app->vm_thread, NULL);
    app->vm_thread = NULL;
    app->vm_thread_active = false;
    app->vm_thread_stop = false;
    app->vm_paused = false;
    if (app->vm_cond) { SDL_DestroyCond(app->vm_cond); app->vm_cond = NULL; }
    if (app->vm_mutex) { SDL_DestroyMutex(app->vm_mutex); app->vm_mutex = NULL; }
    g_vm_keyq_head = g_vm_keyq_tail = 0;
}

static void app_start_vm_thread(App *app) {
    if (app->vm_thread_active) return;
    app->vm_mutex = SDL_CreateMutex();
    app->vm_cond = SDL_CreateCond();
    if (!app->vm_mutex || !app->vm_cond) {
        if (app->vm_cond) { SDL_DestroyCond(app->vm_cond); app->vm_cond = NULL; }
        if (app->vm_mutex) { SDL_DestroyMutex(app->vm_mutex); app->vm_mutex = NULL; }
        SDL_Log("EasyMrp: could not create VM thread primitives; staying single-threaded");
        return;
    }
    app->vm_thread_stop = false;
    app->vm_paused = false;
    g_vm_keyq_head = g_vm_keyq_tail = 0;
    app->vm_thread = SDL_CreateThread(app_vm_thread_main, "easy-mrp-vm", app);
    if (!app->vm_thread) {
        SDL_Log("EasyMrp: could not start VM thread; staying single-threaded");
        SDL_DestroyCond(app->vm_cond); app->vm_cond = NULL;
        SDL_DestroyMutex(app->vm_mutex); app->vm_mutex = NULL;
        return;
    }
    app->vm_thread_active = true;
}

#else /* EASYMRP_PREVIEW */

static void app_wake_ui(void) {}
static bool app_vm_post_key(App *app, int key, bool pressed) {
    (void)app; (void)key; (void)pressed; return false;
}
static bool app_vm_post_event(App *app, int code, int p0, int p1) {
    (void)app; (void)code; (void)p0; (void)p1; return false;
}
static void app_vm_set_paused(App *app, bool paused) { (void)app; (void)paused; }
static void app_stop_vm_thread(App *app) { (void)app; }
static void app_start_vm_thread(App *app) { (void)app; }

#endif

/* EasyMrp is controller-only.  Drop every mouse event at the SDL event
 * filter, before the UI sees it; no button, wheel, motion or mouse capture is
 * accepted.  Touch is also prevented from being synthesized as a mouse. */
static int SDLCALL block_mouse_events(void *userdata, SDL_Event *event) {
    (void)userdata;
    if (!event) return 1;
    switch (event->type) {
        case SDL_MOUSEMOTION:
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
        case SDL_MOUSEWHEEL:
            return 0;
        default:
            return 1;
    }
}

/* ------------------------------------------------------------------------- */
/* Rendering                                                                 */
/* ------------------------------------------------------------------------- */

/* Shared rotating activity indicator for MRP startup and in-VM jumps. */
static void render_spinner(Ui *ui, float cx, float cy, float radius, Uint64 now) {
    enum { DOTS = 12 };
    const float full = 6.28318530718f;
    float phase = (float)((now % 1000u) / 1000.0) * full;
    for (int i = 0; i < DOTS; ++i) {
        float t = (float)i / (float)(DOTS - 1);
        float angle = ((float)i / (float)DOTS) * full - phase;
        SDL_Color color = color_lerp(color_rgba(53, 76, 106, 220), PAL.accent, t * t);
        float dot = 3.2f + 2.2f * t;
        ui_circle(ui, cx + cosf(angle) * radius, cy + sinf(angle) * radius, dot, color);
    }
    ui_text_bold_center(ui, cx, cy - 18.0f, 26.0f, PAL.accent_soft, "MRP");
}

/* ------------------------------------------------------------------------- */
/* MRP text-entry overlay                                                    */
/* ------------------------------------------------------------------------- */

/* Runs on the UI thread after an mr_editCreate callback queued a request. */
static void app_text_edit_poll(App *app) {
    if (!app || !app->edit_mutex) return;
    bool have_request = false;
    uint32_t handle = 0, title[64], initial[TEXT_EDIT_MAX_CODEPOINTS];
    int title_length = 0, initial_length = 0, kind = 0, max_length = 0;
    SDL_LockMutex(app->edit_mutex);
    if (app->edit_request_pending) {
        have_request = true;
        app->edit_request_pending = false;
        handle = app->edit_request_handle;
        title_length = app->edit_request_title_length;
        initial_length = app->edit_request_initial_length;
        kind = app->edit_request_kind;
        max_length = app->edit_request_max_length;
        memcpy(title, app->edit_request_title, sizeof(title));
        memcpy(initial, app->edit_request_initial, sizeof(initial));
    }
    SDL_UnlockMutex(app->edit_mutex);
    if (!have_request) return;

    text_edit_init(&app->edit, kind, max_length, initial, initial_length);
    app->edit_handle = handle;
    if (!text_edit_utf32_to_utf8(title, title_length, app->edit_title, sizeof(app->edit_title)))
        app->edit_title[0] = '\0';
    memset(app->edit_pad_down, 0, sizeof(app->edit_pad_down));
    app->edit_ime_preedit[0] = '\0';
    /* Opening the editor releases any gameplay key that was physically held
     * (including mapped directions); its later release belongs to the editor
     * now, so it must not remain stuck in the guest after we return. */
    release_all_physical(app);
    app->edit_active = true;
    SDL_StartTextInput();
    app_vm_set_paused(app, true);
    app->dirty = true;
}

/* Main thread: hand the result back to the guest on its own thread, then
 * resume it so the game can process MR_DIALOG_EVENT and call editGetText. */
static void app_text_edit_finish(App *app, bool submitted) {
    if (!app || !app->edit_active) return;
    SDL_LockMutex(app->edit_mutex);
    app->edit_result_handle = app->edit_handle;
    app->edit_result_length = app->edit.length;
    memcpy(app->edit_result_text, app->edit.text, (size_t)app->edit.length * sizeof(uint32_t));
    app->edit_result_ready = true;
    SDL_UnlockMutex(app->edit_mutex);
    app->edit_active = false;
    memset(app->edit_pad_down, 0, sizeof(app->edit_pad_down));
    app->edit_ime_preedit[0] = '\0';
    SDL_StopTextInput();
    bool queued = app_vm_post_event(app, 6 /* MR_DIALOG_EVENT */, submitted ? 0 : 1, 0);
    if (!queued) {
#ifndef EASYMRP_PREVIEW
        if (!app->vm_thread_active && app->program_started)
            event(6, submitted ? 0 : 1, 0);
#else
        (void)queued;
#endif
    }
    app_vm_set_paused(app, app->logic.overlay != OVERLAY_NONE);
    app->dirty = true;
}

static void app_text_edit_handle_pad(App *app, int pad, bool pressed) {
    if (!app->edit_active || pad < 0 || pad >= PAD_COUNT) return;
    if (!pressed) {
        app->edit_pad_down[pad] = false;
        return;
    }
    if (app->edit_pad_down[pad]) return;
    app->edit_pad_down[pad] = true;
    TextEdit *edit = &app->edit;
    switch (pad) {
    case PAD_DPAD_UP: text_edit_navigate(edit, 0, -1); break;
    case PAD_DPAD_DOWN: text_edit_navigate(edit, 0, 1); break;
    case PAD_DPAD_LEFT: text_edit_navigate(edit, -1, 0); break;
    case PAD_DPAD_RIGHT: text_edit_navigate(edit, 1, 0); break;
    case PAD_A:
        if (text_edit_activate(edit)) { app_text_edit_finish(app, true); return; }
        break;
    case PAD_B:
        text_edit_backspace(edit);
        break;
    case PAD_X:
        (void)text_edit_commit_candidate(edit, edit->candidate_index);
        break;
    case PAD_Y:
        text_edit_toggle_language(edit);
        break;
    case PAD_L1: text_edit_cycle_candidate(edit, -1); break;
    case PAD_R1: text_edit_cycle_candidate(edit, 1); break;
    case PAD_START:
        if (text_edit_submit(edit)) { app_text_edit_finish(app, true); return; }
        break;
    case PAD_SELECT:
        app_text_edit_finish(app, false);
        return;
    default: break;
    }
    app->dirty = true;
}

static void text_edit_visible(const TextEdit *edit, char *out, size_t out_size, bool *empty) {
    *empty = edit->length == 0;
    if (*empty || out_size == 0) { if (out_size) out[0] = '\0'; return; }
    bool masked = edit->kind == TEXT_EDIT_PASSWORD;
    const int tail_limit = 20;
    uint32_t shown[tail_limit];
    int skip = edit->length > tail_limit ? edit->length - tail_limit : 0;
    int count = edit->length - skip;
    for (int i = 0; i < count; ++i) shown[i] = masked ? 0x2022u : edit->text[skip + i];
    if (skip > 0) {
        if (out_size < 4) { out[0] = '\0'; return; }
        memcpy(out, "…", 3);
        (void)text_edit_utf32_to_utf8(shown, count, out + 3, out_size - 3);
    } else {
        (void)text_edit_utf32_to_utf8(shown, count, out, out_size);
    }
}

static void render_text_edit(Ui *ui, App *app) {
    bool en = app->english;
    TextEdit *edit = &app->edit;
    float w = fminf(616.0f, ui->vw - 16.0f);
    float h = fminf(470.0f, ui->vh - 10.0f);
    float x = (ui->vw - w) * 0.5f, y = (ui->vh - h) * 0.5f;
    overlay_panel(ui, x, y, w, h, 18.0f);
    ui_text_bold(ui, x + 24.0f, y + 8.0f, 24.0f, PAL.accent,
                 text_zh_or_en(en, "MRP 文本输入", "MRP TEXT INPUT"));
    const char *mode = edit->chinese
        ? text_zh_or_en(en, "中文 · 拼音", "Chinese · Pinyin")
        : text_zh_or_en(en, "英文 · 符号", "Latin · Symbols");
    ui_text_right(ui, x + w - 24.0f, y + 8.0f, 24.0f, edit->chinese ? PAL.mint : PAL.blue, mode);
    const char *title = app->edit_title[0] ? app->edit_title
        : text_zh_or_en(en, "输入文字", "Enter text");
    ui_text_ellipsis(ui, x + 24.0f, y + 39.0f, 32.0f, PAL.text, title, w - 48.0f);

    float field_x = x + 22.0f, field_y = y + 85.0f, field_w = w - 44.0f, field_h = 52.0f;
    ui_round_outline(ui, field_x, field_y, field_w, field_h, 10.0f,
                     color_rgba(86, 120, 158, 255), color_rgba(8, 18, 32, 250));
    char shown[1024];
    bool empty = false;
    text_edit_visible(edit, shown, sizeof(shown), &empty);
    float text_x = field_x + 14.0f, text_y = field_y + 8.0f;
    float shown_w = 0.0f;
    if (empty) {
        const char *placeholder = text_zh_or_en(en, "在此输入文字…", "Type here…");
        ui_text(ui, text_x, text_y, 28.0f, PAL.faint, placeholder);
    } else {
        shown_w = ui_text(ui, text_x, text_y, 28.0f, PAL.text, shown);
    }
    ui_rect(ui, text_x + shown_w + 2.0f, field_y + 10.0f, 2.0f, 32.0f, PAL.accent);

    float comp_y = y + 145.0f;
    if (edit->chinese) {
        char comp[96];
        if (app->edit_ime_preedit[0]) {
            snprintf(comp, sizeof(comp), en ? "IME %s" : "输入法 %s", app->edit_ime_preedit);
            ui_text_bold(ui, x + 24.0f, comp_y, 24.0f, PAL.accent_soft, comp);
            ui_text_right(ui, x + w - 24.0f, comp_y, 24.0f, PAL.muted,
                          text_zh_or_en(en, "系统输入法组字中…", "Composing with system IME…"));
        } else if (edit->composition_length > 0) {
            snprintf(comp, sizeof(comp), en ? "Pinyin %s" : "拼音 %s", edit->composition);
            ui_text_bold(ui, x + 24.0f, comp_y, 24.0f, PAL.accent_soft, comp);
            const uint16_t *list = NULL;
            int count = text_edit_candidates(edit, &list);
            const char *how = count > 0
                ? text_zh_or_en(en, "L1/R1 换候选 · X 选字", "L1/R1 Next · X Pick")
                : text_zh_or_en(en, "继续输入完整拼音", "Keep typing pinyin");
            ui_text_right(ui, x + w - 24.0f, comp_y, 24.0f, PAL.muted, how);
        } else {
            ui_text(ui, x + 24.0f, comp_y, 24.0f, PAL.muted,
                    text_zh_or_en(en, "拼音输入 · 选字母并按 A 输入", "Pinyin input · pick letters with A"));
        }
    } else {
        ui_text(ui, x + 24.0f, comp_y, 24.0f, PAL.muted,
                text_zh_or_en(en, "英文 / 数字 / 符号 · Y 切换中文", "Latin / digits / symbols · Y switches Chinese"));
    }
    if (edit->chinese && edit->composition_length > 0) {
        const uint16_t *list = NULL;
        int count = text_edit_candidates(edit, &list);
        if (count > 0) {
            int first = (edit->candidate_index / 7) * 7;
            float slot_w = 70.0f, gap = 5.0f, cand_y = y + 177.0f;
            float start_x = x + (w - (7 * slot_w + 6 * gap)) * 0.5f;
            for (int i = 0; i < 7 && first + i < count; ++i) {
                bool selected = first + i == edit->candidate_index;
                float cx = start_x + i * (slot_w + gap);
                ui_round_rect(ui, cx, cand_y, slot_w, 38.0f, 8.0f,
                              selected ? PAL.accent : color_rgba(24, 42, 65, 245));
                uint32_t cp = list[first + i];
                char glyph[8];
                text_edit_utf32_to_utf8(&cp, 1, glyph, sizeof(glyph));
                ui_text_bold_center(ui, cx + slot_w * 0.5f, cand_y + 2.0f, 28.0f,
                                    selected ? PAL.dark : PAL.text, glyph);
            }
        }
    }

    float kx = x + 24.0f, kw = w - 48.0f;
    float ky = y + 219.0f, key_h = 36.0f, gap_y = 4.0f, gap_x = 4.0f;
    for (int row = 0; row < TEXT_EDIT_ROWS; ++row) {
        bool actions = row == TEXT_EDIT_ROWS - 1;
        int cells = actions ? 5 : 10;
        float gap = actions ? 6.0f : gap_x;
        float key_w = (kw - (cells - 1) * gap) / (float)cells;
        float ry = ky + row * (key_h + gap_y);
        for (int col = 0; col < cells; ++col) {
            int nav_col = actions ? col * 2 : col;
            bool focused = edit->row == row && edit->col == nav_col;
            float rx = kx + col * (key_w + gap);
            SDL_Color bg = focused ? PAL.accent : color_rgba(27, 44, 67, 245);
            ui_round_rect(ui, rx, ry, key_w, key_h, 7.0f, bg);
            char label[8];
            const char *text = label;
            if (actions) {
                switch ((TextEditAction)col) {
                case TEXT_EDIT_ACTION_SHIFT: text = en ? "Shift" : (edit->shift ? "小写" : "大写"); break;
                case TEXT_EDIT_ACTION_SYMBOLS: text = edit->symbols ? "ABC" : "?123"; break;
                case TEXT_EDIT_ACTION_SPACE: text = en ? "Space" : "空格"; break;
                case TEXT_EDIT_ACTION_BACKSPACE: text = en ? "Del" : "删除"; break;
                case TEXT_EDIT_ACTION_DONE: text = en ? "Done" : "完成"; break;
                }
            } else {
                label[0] = 0;
                text_edit_char_at(edit, row, col, label);
                label[1] = '\0';
            }
            if (focused) ui_text_bold_center(ui, rx + key_w * 0.5f, ry + 2.0f, 24.0f, PAL.dark, text);
            else ui_text_center(ui, rx + key_w * 0.5f, ry + 2.0f, 24.0f,
                                actions && col == 4 ? PAL.mint : PAL.text, text);
        }
    }
    Hint hints[] = {
        {"A", text_zh_or_en(en, "输入", "Type")},
        {"B", text_zh_or_en(en, "删除", "Del")},
        {"Y", text_zh_or_en(en, "中/英", "中/EN")},
        {"START", text_zh_or_en(en, "完成", "Done")},
        {"SELECT", text_zh_or_en(en, "取消", "Cancel")},
    };
    draw_hints_centered(ui, ui->vw * 0.5f, y + h - 36.0f, hints, 5, 24.0f);
}

static void render_program_loading(Ui *ui, App *app, bool switching) {
    bool en = app->english;
    fill_px(ui, 0, 0, ui->width, ui->height, color_rgba(4, 9, 17, 190));
    float w = fminf(584.0f, ui->vw - 24.0f);
    float h = 266.0f;
    float x = (ui->vw - w) * 0.5f, y = (ui->vh - h) * 0.5f;
    overlay_panel(ui, x, y, w, h, 18.0f);
    ui_round_rect(ui, x + 24.0f, y + 14.0f, 34.0f, 4.0f, 2.0f, PAL.accent);
    Uint64 now = SDL_GetTicks64();
    float cx = x + w * 0.5f;
    render_spinner(ui, cx, y + 67.0f, 29.0f, now);
    ui_text_bold_center(ui, cx, y + 115.0f, 32.0f, PAL.text,
                        switching
                            ? text_zh_or_en(en, "正在处理跳转…", "Processing jump…")
                            : text_zh_or_en(en, "正在启动 MRP…", "Starting MRP…"));
    const char *name = switching ? app->internal_switch_name : app->starting_program_name;
    if (ui_text_width(ui, 24.0f, name) <= w - 50.0f) {
        ui_text_center(ui, cx, y + 160.0f, 24.0f, PAL.accent_soft, name);
    } else {
        ui_text_ellipsis(ui, x + 25.0f, y + 160.0f, 24.0f, PAL.accent_soft, name, w - 50.0f);
    }
    ui_text_center(ui, cx, y + 200.0f, 24.0f, PAL.muted,
                   switching
                       ? text_zh_or_en(en, "正在处理目标请求，请稍候…", "Processing the request, please wait…")
                       : text_zh_or_en(en, "正在准备模拟器核心，请稍候…", "Preparing the emulator core, please wait…"));
}

static void render_scene(App *app) {
    Ui *ui = &app->ui;
    int draw_w = app->window_width, draw_h = app->window_height;
    if (SDL_GetRendererOutputSize(app->renderer, &draw_w, &draw_h) != 0 || draw_w <= 0 || draw_h <= 0) {
        draw_w = app->window_width;
        draw_h = app->window_height;
    }
    ui_begin_frame(ui, draw_w, draw_h);
    app->window_width = draw_w;
    app->window_height = draw_h;
    ui->english = app->english;
    SDL_SetRenderDrawColor(app->renderer, 8, 17, 31, 255);
    SDL_RenderClear(app->renderer);

    bool showing_program = app->logic.screen == APP_SCREEN_RUNNING && app->active_program >= 0;
    if (showing_program) {
#ifdef EASYMRP_PREVIEW
        if (app->frame_dirty) {
            SDL_UpdateTexture(app->mrp_texture, NULL, app->framebuffer, MRP_FB_WIDTH * 2);
            app->frame_dirty = false;
        }
        MrpViewport view = layout_viewport(draw_w, draw_h, &app->settings);
        SDL_Rect src = {0, 0, MRP_FB_WIDTH, MRP_FB_HEIGHT};
        SDL_Rect dst = {(int)lroundf(view.dst_x), (int)lroundf(view.dst_y),
                        (int)lroundf(view.dst_w), (int)lroundf(view.dst_h)};
        SDL_Point center = {(int)lroundf(view.center_x - view.dst_x),
                            (int)lroundf(view.center_y - view.dst_y)};
        SDL_RenderCopyEx(app->renderer, app->mrp_texture, &src, &dst,
                         (double)view.angle, &center, SDL_FLIP_NONE);
#else
        int panel_w = app->mrp_screen_width >= 64 ? app->mrp_screen_width : MRP_FB_WIDTH;
        int panel_h = app->mrp_screen_height >= 64 ? app->mrp_screen_height : MRP_FB_HEIGHT;
        MrpViewport view = layout_viewport_ex(draw_w, draw_h, panel_w, panel_h, &app->settings);
        easy_graphics_present_mrp(app->renderer, app->mrp_texture,
                                  (int)lroundf(view.dst_x), (int)lroundf(view.dst_y),
                                  (int)lroundf(view.dst_w), (int)lroundf(view.dst_h),
                                  (double)view.angle,
                                  (int)lroundf(view.center_x - view.dst_x),
                                  (int)lroundf(view.center_y - view.dst_y));
        app->frame_dirty = false;
#endif
    } else {
        render_library(ui, app);
    }

    if (app->starting_program) render_program_loading(ui, app, false);
    else if (app->internal_switch_loading) render_program_loading(ui, app, true);
    render_toast(ui, app);
    /* The emulator menu is the highest drawing layer: painted last so no
     * guest frame, loading notice or toast can ever cover it.  It is drawn
     * regardless of runtime state (absolute, independent of the guest). */
    if (app->logic.overlay != OVERLAY_NONE) render_overlay(ui, app);
    if (app->edit_active) render_text_edit(ui, app);
    SDL_RenderPresent(app->renderer);
}

#ifdef EASYMRP_PREVIEW
static bool save_screenshot(App *app, const char *path) {
    int w = 0, h = 0;
    if (SDL_GetRendererOutputSize(app->renderer, &w, &h) != 0) return false;
    unsigned char *pixels = (unsigned char *)malloc((size_t)w * (size_t)h * 4);
    if (!pixels) return false;
    if (SDL_RenderReadPixels(app->renderer, NULL, SDL_PIXELFORMAT_ARGB8888, pixels, w * 4) != 0) {
        free(pixels);
        return false;
    }
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormatFrom(pixels, w, h, 32, w * 4,
                                                               SDL_PIXELFORMAT_ARGB8888);
    bool ok = surface && SDL_SaveBMP(surface, path) == 0;
    if (surface) SDL_FreeSurface(surface);
    free(pixels);
    return ok;
}

static void capture_tap(AppLogic *logic, int pad) {
    LogicEffects fx;
    logic_handle_button(logic, pad, true, &fx);
    logic_handle_button(logic, pad, false, &fx);
}

static void prepare_capture_scenario(App *app) {
    AppLogic *logic = &app->logic;
    const char *scenario = app->scenario;
    if (strcmp(scenario, "menu") == 0) {
        capture_tap(logic, PAD_SELECT);
    } else if (strcmp(scenario, "display") == 0) {
        capture_tap(logic, PAD_SELECT);
        capture_tap(logic, PAD_A);
        capture_tap(logic, PAD_DPAD_DOWN);
    } else if (strcmp(scenario, "mapping") == 0) {
        capture_tap(logic, PAD_SELECT);
        capture_tap(logic, PAD_DPAD_DOWN);
        capture_tap(logic, PAD_A);
        for (int i = 0; i < 8; ++i) capture_tap(logic, PAD_DPAD_DOWN);
    } else if (strcmp(scenario, "picker") == 0) {
        capture_tap(logic, PAD_SELECT);
        capture_tap(logic, PAD_DPAD_DOWN);
        capture_tap(logic, PAD_A);
        for (int i = 0; i < 8; ++i) capture_tap(logic, PAD_DPAD_DOWN);
        capture_tap(logic, PAD_A);
    } else if (strcmp(scenario, "home") == 0) {
        logic_set_running(logic);
        capture_tap(logic, PAD_START);
    } else if (strcmp(scenario, "program_menu") == 0) {
        capture_tap(logic, PAD_Y);
    } else if (strcmp(scenario, "sort") == 0) {
        capture_tap(logic, PAD_Y);
        capture_tap(logic, PAD_DPAD_DOWN);
        capture_tap(logic, PAD_DPAD_DOWN);
        capture_tap(logic, PAD_A);
    } else if (strcmp(scenario, "delete") == 0) {
        capture_tap(logic, PAD_Y);
        for (int i = 0; i < 3; ++i) capture_tap(logic, PAD_DPAD_DOWN);
        capture_tap(logic, PAD_A);
    } else if (strcmp(scenario, "loading") == 0) {
        if (app->programs.count > 0) {
            snprintf(app->starting_program_name, sizeof(app->starting_program_name), "%s",
                     app->programs.items[0].name);
        }
        app->starting_program = true;
    } else if (strcmp(scenario, "failure") == 0) {
        /* Preview-only: app_load_program() fails because this build has no
         * ARM core, letting us verify the start-failure toast is drawn. */
        if (app->programs.count > 0) app_load_program(app, 0);
    } else if (strcmp(scenario, "switching") == 0) {
        /* Preview-only visual check of the shared jump spinner template. */
        app->logic.screen = APP_SCREEN_RUNNING;
        snprintf(app->internal_switch_name, sizeof(app->internal_switch_name), "%s", "netpay.mrp");
        app->internal_switch_loading = true;
        app->internal_switch_started_ms = SDL_GetTicks64();
        app->internal_switch_until_ms = app->internal_switch_started_ms + 1000u;
    } else if (strcmp(scenario, "library_favorites") == 0) {
        logic->library_tab = LIBRARY_TAB_FAVORITES;
        logic->program_focus = 0;
        app->library_scroll = 0;
        app_rebuild_library_view(app, NULL);
    } else if (strcmp(scenario, "library_history") == 0) {
        logic->library_tab = LIBRARY_TAB_HISTORY;
        logic->program_focus = 0;
        app->library_scroll = 0;
        app_rebuild_library_view(app, NULL);
    } else if (strcmp(scenario, "clear_history") == 0) {
        logic->library_tab = LIBRARY_TAB_HISTORY;
        logic->program_focus = 0;
        app->library_scroll = 0;
        app_rebuild_library_view(app, NULL);
        capture_tap(logic, PAD_X);
    } else if (strcmp(scenario, "text_edit") == 0) {
        const uint32_t initial[] = {0x4f60, 0x597d, 0x4e16, 0x754c};
        text_edit_init(&app->edit, TEXT_EDIT_ANY, 40, initial, 4);
        snprintf(app->edit_title, sizeof(app->edit_title), "%s",
                 app->english ? "Change nickname" : "修改昵称");
        memcpy(app->edit.composition, "zhong", 6);
        app->edit.composition_length = 5;
        app->edit.candidate_index = 1;
        app->edit_active = true;
    } else if (strcmp(scenario, "text_edit_ascii") == 0) {
        const uint32_t initial[] = {'E', 'a', 's', 'y', 'M', 'r', 'p', '1', '2', '3'};
        text_edit_init(&app->edit, TEXT_EDIT_PASSWORD, 24, initial, 10);
        snprintf(app->edit_title, sizeof(app->edit_title), "%s",
                 app->english ? "Wi-Fi password" : "Wi-Fi 密码");
        app->edit_active = true;
    } else if (strcmp(scenario, "library_scrolled") == 0) {
        app->library_visible_rows = 4;
        for (int i = 0; i < 4; ++i) {
            capture_tap(logic, PAD_DPAD_DOWN);
            app_library_sync_scroll(app);
        }
    } else if (strcmp(scenario, "library_page") == 0) {
        app_library_page(app, 1);
    } else if (strcmp(scenario, "exit") == 0) {
        capture_tap(logic, PAD_SELECT);
        capture_tap(logic, PAD_DPAD_UP);
        capture_tap(logic, PAD_A);
    } else if (strcmp(scenario, "library") != 0) {
        SDL_Log("Unknown capture scenario '%s'; using library", scenario);
    }
}

#endif /* EASYMRP_PREVIEW */

static bool parse_size(const char *text, int *width, int *height) {
    char *end = NULL;
    long w = strtol(text, &end, 10);
    if (end == text) return false;
    while (*end == ' ' || *end == ',') ++end;
    if (*end == 'x' || *end == 'X') ++end;
    long h = strtol(end, &end, 10);
    if (w < 240 || h < 180 || w > 8192 || h > 8192) return false;
    *width = (int)w;
    *height = (int)h;
    return true;
}

static bool env_window_size(int *width, int *height) {
    const char *size = getenv("EASYMRP_WINDOW");
    return size && parse_size(size, width, height);
}

/* ------------------------------------------------------------------------- */
/* Main                                                                      */
/* ------------------------------------------------------------------------- */

int main(int argc, char *argv[]) {
    App app;
    memset(&app, 0, sizeof(app));
    g_app = &app;
#ifndef EASYMRP_PREVIEW
    bridge_set_program_open_notice(app_notice_program_open);
    network_set_wakeup_callback(app_network_wakeup);
#endif
    app.active_program = -1;
    app.pending_load_index = -1;
    app.mrp_screen_width = MRP_FB_WIDTH;
    app.mrp_screen_height = MRP_FB_HEIGHT;
    app.left_sector = app.right_sector = -1;
    app.running = true;
    app.dirty = true;
    app.full_runtime = true;
#ifdef EASYMRP_PREVIEW
    app.full_runtime = false;
#endif
    int requested_width = 0, requested_height = 0;
    const char *save_dir_arg = NULL;
    const char *data_dir_arg = NULL;
    const char *lang = getenv("GIZLET_LANG");
#ifdef EASYMRP_PREVIEW
    bool capture = false;
#endif
    {
        const char *swap = getenv("GIZLET_SWAP_AB");
        app.swap_ab = swap && strcmp(swap, "1") == 0;
    }

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
            if (!parse_size(argv[++i], &requested_width, &requested_height)) {
                fprintf(stderr, "Invalid --size (expected WIDTHxHEIGHT)\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--root") == 0 && i + 1 < argc) {
            snprintf(app.forced_root, sizeof(app.forced_root), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--save-dir") == 0 && i + 1 < argc) {
            save_dir_arg = argv[++i];
        } else if (strcmp(argv[i], "--data-dir") == 0 && i + 1 < argc) {
            data_dir_arg = argv[++i];
#ifdef EASYMRP_PREVIEW
        } else if (strcmp(argv[i], "--capture-dir") == 0 && i + 1 < argc) {
            snprintf(app.capture_dir, sizeof(app.capture_dir), "%s", argv[++i]);
            capture = true;
        } else if (strcmp(argv[i], "--scenario") == 0 && i + 1 < argc) {
            snprintf(app.scenario, sizeof(app.scenario), "%s", argv[++i]);
#endif
        } else if (strcmp(argv[i], "--font") == 0 && i + 1 < argc) {
            snprintf(app.font_override, sizeof(app.font_override), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--lang") == 0 && i + 1 < argc) {
            lang = argv[++i];
#ifdef EASYMRP_PREVIEW
        } else if (strcmp(argv[i], "--fresh-settings") == 0) {
            app.fresh_settings = true;
#endif
        } else if (strcmp(argv[i], "--swap-ab") == 0) {
            app.swap_ab = true;
        } else if (strcmp(argv[i], "--no-swap-ab") == 0) {
            app.swap_ab = false;
        } else if (strcmp(argv[i], "--version") == 0) {
            printf("EasyMrp %s\n", EASYMRP_VERSION);
            return 0;
        } else if (strcmp(argv[i], "--help") == 0) {
            printf("EasyMrp %s\n", EASYMRP_VERSION);
            printf("Usage: easy-mrp [--size WxH] [--root MRP_DIR] [--data-dir DIR] [--save-dir DIR]\n");
            printf("                [--lang zh|en] [--font TTF] [--swap-ab|--no-swap-ab] [--version]\n");
#ifdef EASYMRP_PREVIEW
            printf("       easy-mrp --capture-dir DIR --scenario library|menu|display|mapping|picker|home|exit [--size WxH]\n");
#endif
            return 0;
        }
    }
    app.english = lang && (strncmp(lang, "en", 2) == 0);
    app.ui.english = app.english;

#ifdef EASYMRP_PREVIEW
    if (capture && !getenv("SDL_VIDEODRIVER")) {
        SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
    }
    if (capture) app.fresh_settings = true;
#endif

    app_initialize_paths(&app, save_dir_arg, data_dir_arg);
    app_load_favorites(&app);
    app_load_history(&app);
    if (app.forced_root[0]) {
        char resolved[MAX_PATH_LEN];
        if (fullpath_one(resolved, sizeof(resolved), app.forced_root)) {
            snprintf(app.forced_root, sizeof(app.forced_root), "%s", resolved);
        }
    }
    int window_width = 1024;
    int window_height = 768;
    bool device = getenv("GIZLET_APP_DIR") != NULL;
    if (device) { window_width = 640; window_height = 480; }
    (void)env_window_size(&window_width, &window_height);
    if (requested_width > 0) { window_width = requested_width; window_height = requested_height; }
    app.window_width = window_width;
    app.window_height = window_height;

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "0");
    SDL_SetHintWithPriority(SDL_HINT_MOUSE_TOUCH_EVENTS, "0", SDL_HINT_OVERRIDE);
    SDL_SetHintWithPriority(SDL_HINT_TOUCH_MOUSE_EVENTS, "0", SDL_HINT_OVERRIDE);
    SDL_SetHintWithPriority(SDL_HINT_MOUSE_AUTO_CAPTURE, "0", SDL_HINT_OVERRIDE);
    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    app.edit_mutex = SDL_CreateMutex();
    if (!app.edit_mutex) {
        fprintf(stderr, "SDL_CreateMutex failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    Uint32 window_flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN;
#ifdef EASYMRP_PREVIEW
    if (device && !capture)
#else
    if (device)
#endif
        window_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    app.window = SDL_CreateWindow("EasyMrp", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                  window_width, window_height, window_flags);
    if (!app.window) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    /* Explicitly disable mouse capture and cursor visibility.  Mouse events
     * are filtered out by block_mouse_events(); the application is driven
     * only by the controller, keyboard preview controls and the D-pad. */
    SDL_SetEventFilter(block_mouse_events, NULL);
    SDL_ShowCursor(SDL_DISABLE);
    SDL_SetRelativeMouseMode(SDL_FALSE);
    SDL_CaptureMouse(SDL_FALSE);
    SDL_GetWindowSize(app.window, &app.window_width, &app.window_height);
    app.renderer = SDL_CreateRenderer(app.window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!app.renderer) app.renderer = SDL_CreateRenderer(app.window, -1, SDL_RENDERER_SOFTWARE);
    if (!app.renderer) {
        fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(app.window);
        SDL_Quit();
        return 1;
    }
    app.mrp_texture = SDL_CreateTexture(app.renderer, SDL_PIXELFORMAT_RGB565,
                                        SDL_TEXTUREACCESS_STREAMING,
                                        MRP_TEXTURE_MAX_WIDTH, MRP_TEXTURE_MAX_HEIGHT);
    if (!app.mrp_texture) {
        fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
        return 1;
    }
    app.ui.renderer = app.renderer;
    app.ui.english = app.english;
    if (!ui_load_font(&app.ui, &app)) {
        fprintf(stderr, "EasyMrp: cannot load a UI font. Set EASYMRP_FONT or GIZLET_FONT_DIR, or keep assets/fonts/EasyMrpSans.ttf beside the binary.\n");
        return 1;
    }
    (void)ui_load_app_icon(&app.ui, &app);

#ifndef EASYMRP_PREVIEW
    {
        ResourcePackStatus pack;
        resource_pack_migrate_legacy(app.data_root);
        if (!resource_pack_prepare(app.resource_pack_path, app.runtime_root, &pack)) {
            char message[256];
            snprintf(message, sizeof(message), "Mythroad 资源包不完整：%s", pack.detail);
            app_set_toast(&app, message, 8000);
        }
    }
#endif

    discover_programs(&app);
    app_sort_programs(&app);
    logic_init(&app.logic, &app.settings, 0, false);
    app_rebuild_library_view(&app, NULL);
    app.dirty = true;

    SDL_GameControllerEventState(SDL_ENABLE);
    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        if (SDL_IsGameController(i)) {
            app.controller = SDL_GameControllerOpen(i);
            if (app.controller) break;
        }
    }

#ifdef EASYMRP_PREVIEW
    if (capture) {
        if (!app.capture_dir[0]) snprintf(app.capture_dir, sizeof(app.capture_dir), "capture");
        ensure_dir(app.capture_dir);
        prepare_capture_scenario(&app);
        render_scene(&app);
        /* A second present makes readback work consistently on software renderers. */
        SDL_PumpEvents();
        render_scene(&app);
        const char *name = app.scenario[0] ? app.scenario : "library";
        char output[MAX_PATH_LEN];
        snprintf(output, sizeof(output), "%s/%s.bmp", app.capture_dir, name);
        bool ok = save_screenshot(&app, output);
        printf("%s %s\n", ok ? "CAPTURE" : "CAPTURE_FAILED", output);
        SDL_DestroyTexture(app.mrp_texture);
        if (app.ui.app_icon) SDL_DestroyTexture(app.ui.app_icon);
        SDL_DestroyRenderer(app.renderer);
        SDL_DestroyWindow(app.window);
        SDL_Quit();
        return ok ? 0 : 1;
    }
#endif /* EASYMRP_PREVIEW */

    render_scene(&app);
    app.dirty = false;
    /* Launcher handoff / window mapping can swallow the very first present.
     * Keep presenting for a short startup window while events are pumped, so
     * the library (or an auto-started MRP's first list frame) is visible
     * without requiring a d-pad press to trigger another redraw. */
    const Uint64 startup_present_until = SDL_GetTicks64() + 1500;

    while (app.running) {
        app_update_jump_loading(&app);
        app_text_edit_poll(&app);
#ifndef EASYMRP_PREVIEW
        if (app.starting_program && app.start_thread && SDL_AtomicGet(&app.start_done))
            app_finalize_program_start(&app);
        easy_graphics_configure(app.program_started ? 1 : 0, app.settings.frame_rate);
#endif
        if (app.focus_release_deadline_ms != 0 &&
            SDL_GetTicks64() >= app.focus_release_deadline_ms) {
            app.focus_release_deadline_ms = 0;
            release_all_physical(&app);
        }
        if (app.pending_load_index >= 0) {
            int index = app.pending_load_index;
            app.pending_load_index = -1;
            if (index >= 0 && index < app.all_programs.count) {
#ifndef EASYMRP_PREVIEW
                app_begin_program_start(&app, index);
#else
                snprintf(app.starting_program_name, sizeof(app.starting_program_name), "%s",
                         app.all_programs.items[index].name);
                app.starting_program = true;
                app.dirty = true;
                render_scene(&app);
                app.dirty = false;
                app_load_program(&app, index);
                app.starting_program = false;
                app.dirty = true;
                /* Do not go back to WaitEvent before presenting the new
                 * game/library frame, otherwise a timerless game can stay
                 * hidden until the next input arrives. */
                render_scene(&app);
                app.dirty = false;
#endif
            }
            continue;
        }
#ifndef EASYMRP_PREVIEW
        /* With the VM worker running it owns network_poll() as well; the
         * single-threaded fallback keeps the old main-thread delivery. */
        if (!app.vm_thread_active) network_poll();
        if (app.program_started && g_mrp_exit_requested) {
            app_finish_game_exit(&app);
        }
        if (app.dirty) {
            render_scene(&app);
            app.dirty = false;
        }
#endif
        SDL_Event event;
        Uint32 now32 = SDL_GetTicks();
        if (app.toast[0] && SDL_TICKS_PASSED(now32, app.toast_until)) {
            app.toast[0] = '\0';
            app.dirty = true;
        }
        /* Block until input, the MRP's next timer tick, or the toast
         * deadline, whichever is first.  The MRP timer is driven directly
         * here on the main thread: no SDL timer-callback thread, no event
         * queue pile-up, and no periodic redraw when nothing is due. */
        int wait_ms = -1;
        if (app.toast[0]) {
            Sint64 remaining = (Sint64)app.toast_until - (Sint64)now32;
            wait_ms = remaining <= 0 ? 0 : (remaining > 1000 ? 1000 : (int)remaining);
        }
        if (!app.vm_thread_active && app.program_started && app.mrp_timer_active &&
            app.logic.overlay == OVERLAY_NONE) {
            Sint64 remaining = (Sint64)app.mrp_timer_due_ms - (Sint64)SDL_GetTicks64();
            int timer_wait = remaining <= 0 ? 0 : (remaining > 1000 ? 1000 : (int)remaining);
            if (wait_ms < 0 || timer_wait < wait_ms) wait_ms = timer_wait;
        }
        if (app.focus_release_deadline_ms != 0) {
            Sint64 remaining = (Sint64)app.focus_release_deadline_ms - (Sint64)SDL_GetTicks64();
            int focus_wait = remaining <= 0 ? 0 : (remaining > 250 ? 250 : (int)remaining);
            if (wait_ms < 0 || focus_wait < wait_ms) wait_ms = focus_wait;
        }
        if (app.library_repeat_active) {
            Sint64 remaining = (Sint64)app.library_repeat_next_ms - (Sint64)SDL_GetTicks64();
            int repeat_wait = remaining <= 0 ? 0 : (remaining > 1000 ? 1000 : (int)remaining);
            if (wait_ms < 0 || repeat_wait < wait_ms) wait_ms = repeat_wait;
        }
        if (app.starting_program || app.internal_switch_loading) {
            /* Animate the shared spinner while loading or processing a jump. */
            if (wait_ms < 0 || wait_ms > 33) wait_ms = 33;
        }
        const bool startup_present = SDL_GetTicks64() < startup_present_until;
        if (startup_present && (wait_ms < 0 || wait_ms > 16)) wait_ms = 16;
        int got = wait_ms >= 0 ? SDL_WaitEventTimeout(&event, wait_ms) : SDL_WaitEvent(&event);
        if (got) {
            app_handle_event(&app, &event);
            /* Bound the drain so a burst of events cannot delay an MRP tick
             * or make a button press feel unresponsive. */
            int drained = 1;
            while (drained < 64 && SDL_PollEvent(&event)) {
                app_handle_event(&app, &event);
                ++drained;
            }
        } else if (wait_ms < 0) {
            continue;
        }
        now32 = SDL_GetTicks();
        if (app.toast[0] && SDL_TICKS_PASSED(now32, app.toast_until)) {
            app.toast[0] = '\0';
            app.dirty = true;
        }
        app_library_repeat_tick(&app);
        app_update_jump_loading(&app);
#ifndef EASYMRP_PREVIEW
        /* A program can request exit from its timer or from an input event.
         * Handle it right away instead of waiting for another timer tick. */
        if (app.program_started && g_mrp_exit_requested) {
            app_finish_game_exit(&app);
        }
#endif
#ifndef EASYMRP_PREVIEW
        if (!app.vm_thread_active && app.program_started && app.mrp_timer_active &&
            app.logic.overlay == OVERLAY_NONE &&
            SDL_GetTicks64() >= app.mrp_timer_due_ms) {
            unsigned int armed_before = app.mrp_timer_arm_generation;
            app_open_mrp_dispatch_window(&app);
            timer();
            app_close_mrp_dispatch_window(&app);
            if (g_mrp_exit_requested) {
                app_finish_game_exit(&app);
            } else if (app.program_started && app.mrp_timer_active &&
                       app.mrp_timer_arm_generation == armed_before) {
                /* A single timerStart() is a periodic timer: when the guest
                 * does not re-arm inside its timer callback, schedule the
                 * next tick here.  The old loop kept calling an overdue
                 * timer back-to-back, which made some MRPs draw (and run)
                 * far too fast.  The configured frame-rate cap is applied
                 * to both re-armed and automatically repeated ticks. */
                Uint64 period = settings_mrp_period_ms(app.settings.frame_rate,
                                                       app.mrp_timer_interval);
                if (period < 1) period = 1;
                Uint64 now = SDL_GetTicks64();
                Uint64 next = app.mrp_timer_due_ms + period;
                app.mrp_timer_due_ms = next > now ? next : now + period;
            }
        }
#endif
        if (app.dirty || startup_present || app.starting_program || app.internal_switch_loading) {
            render_scene(&app);
            app.dirty = false;
        }
    }

#ifndef EASYMRP_PREVIEW
    app_join_start_thread(&app);
#endif
    release_all_physical(&app);
    emulator_stop(&app);
#ifndef EASYMRP_PREVIEW
    audio_close();
#endif
    ui_clear_text_cache(&app.ui);
    free(app.ui.font_data);
    if (app.controller) SDL_GameControllerClose(app.controller);
    if (app.mrp_texture) SDL_DestroyTexture(app.mrp_texture);
    if (app.ui.app_icon) SDL_DestroyTexture(app.ui.app_icon);
    if (app.renderer) SDL_DestroyRenderer(app.renderer);
    if (app.window) SDL_DestroyWindow(app.window);
    if (app.edit_mutex) { SDL_DestroyMutex(app.edit_mutex); app.edit_mutex = NULL; }
    SDL_Quit();
    return 0;
}
