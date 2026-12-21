#include "../src/settings.h"
#include "../src/layout.h"
#include "../src/logic.h"
#include "../src/program_data.h"
#include "../src/mrp_meta.h"
#include "../src/cfunction_patch.h"
#include "../src/pinyin.h"
#include "../src/text_edit.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#define TEST_MKDIR(path) _mkdir(path)
#define TEST_RMDIR(path) _rmdir(path)
#else
#include <unistd.h>
#define TEST_MKDIR(path) mkdir((path), 0777)
#define TEST_RMDIR(path) rmdir(path)
#endif

static int tests_run = 0;
#define TEST(name) do { tests_run++; printf("  ok %s\n", name); } while (0)
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 0.01)

static void press(AppLogic *logic, int pad, LogicEffects *effects) {
    logic_handle_button(logic, pad, true, effects);
}
static void release(AppLogic *logic, int pad, LogicEffects *effects) {
    logic_handle_button(logic, pad, false, effects);
}
static void tap(AppLogic *logic, int pad, LogicEffects *effects) {
    press(logic, pad, effects);
    release(logic, pad, effects);
}
static int has_effect(const LogicEffects *effects, LogicEffectKind kind, int value, int pressed) {
    for (int i = 0; i < effects->count; ++i) {
        if (effects->items[i].kind == kind && (value < -999 || effects->items[i].value == value) &&
            (pressed < 0 || effects->items[i].pressed == pressed)) return 1;
    }
    return 0;
}
static int count_kind(const LogicEffects *effects, LogicEffectKind kind) {
    int n = 0;
    for (int i = 0; i < effects->count; ++i) if (effects->items[i].kind == kind) n++;
    return n;
}

static void test_defaults_and_metadata(void) {
    Settings s;
    settings_defaults(&s);
    assert(s.position == DISPLAY_POSITION_CENTER);
    assert(s.mode == DISPLAY_MODE_AUTO);
    assert(s.orientation == DISPLAY_ORIENTATION_0);
    assert(s.sort_mode == PROGRAM_SORT_NAME_ASC);
    assert(s.frame_rate == MRP_FRAME_RATE_30);
    assert(MAP_SOURCE_COUNT == 22);
    assert(MRP_TARGET_CHOICE_COUNT == 20);
    const char *zh = settings_mode_label(DISPLAY_MODE_INTEGER_3X, false);
    assert(strstr(zh, "整数缩放 3") != NULL);
    assert(strcmp(settings_position_label(DISPLAY_POSITION_TOP, false), "顶部") == 0);
    assert(strcmp(settings_orientation_label(3, false), "270°") == 0);
    TEST("defaults and every required display label");
}

static void test_default_mapping(void) {
    Settings s;
    settings_defaults(&s);
    assert(s.mapping[PAD_Y] == MRP_TARGET_SOFTLEFT);
    assert(s.mapping[PAD_A] == MRP_TARGET_SOFTRIGHT);
    assert(s.mapping[PAD_B] == MRP_TARGET_OK);
    assert(s.mapping[PAD_X] == MRP_TARGET_KEY_0);
    assert(s.mapping[PAD_DPAD_UP] == MRP_TARGET_UP);
    assert(s.mapping[PAD_DPAD_DOWN] == MRP_TARGET_DOWN);
    assert(s.mapping[PAD_DPAD_LEFT] == MRP_TARGET_LEFT);
    assert(s.mapping[PAD_DPAD_RIGHT] == MRP_TARGET_RIGHT);
    assert(s.mapping[PAD_LSTICK_UP] == MRP_TARGET_KEY_2);
    assert(s.mapping[PAD_LSTICK_DOWN] == MRP_TARGET_KEY_8);
    assert(s.mapping[PAD_LSTICK_LEFT] == MRP_TARGET_KEY_4);
    assert(s.mapping[PAD_LSTICK_RIGHT] == MRP_TARGET_KEY_6);
    assert(s.mapping[PAD_L3] == MRP_TARGET_KEY_5);
    assert(s.mapping[PAD_L1] == MRP_TARGET_KEY_1);
    assert(s.mapping[PAD_R1] == MRP_TARGET_KEY_3);
    assert(s.mapping[PAD_L2] == MRP_TARGET_KEY_7);
    assert(s.mapping[PAD_R2] == MRP_TARGET_KEY_9);
    assert(s.mapping[PAD_RSTICK_LEFT] == MRP_TARGET_STAR);
    assert(s.mapping[PAD_RSTICK_RIGHT] == MRP_TARGET_POUND);
    assert(s.mapping[PAD_RSTICK_UP] == MRP_TARGET_NONE);
    assert(s.mapping[PAD_RSTICK_DOWN] == MRP_TARGET_NONE);
    assert(s.mapping[PAD_R3] == MRP_TARGET_NONE);
    TEST("all requested default bindings");
}

static void test_every_default_target_emits_the_right_mrp_code(void) {
    Settings s;
    settings_defaults(&s);
    AppLogic logic;
    logic_init(&logic, &s, 0, true);
    LogicEffects fx;
    struct { int pad; int key; } cases[] = {
        {PAD_Y, 17}, {PAD_A, 18}, {PAD_B, 20}, {PAD_X, 0},
        {PAD_DPAD_UP, 12}, {PAD_DPAD_DOWN, 13}, {PAD_DPAD_LEFT, 14}, {PAD_DPAD_RIGHT, 15},
        {PAD_LSTICK_UP, 2}, {PAD_LSTICK_DOWN, 8}, {PAD_LSTICK_LEFT, 4}, {PAD_LSTICK_RIGHT, 6},
        {PAD_L3, 5}, {PAD_L1, 1}, {PAD_R1, 3}, {PAD_L2, 7}, {PAD_R2, 9},
        {PAD_RSTICK_LEFT, 10}, {PAD_RSTICK_RIGHT, 11},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        press(&logic, cases[i].pad, &fx);
        assert(fx.count == 1);
        assert(fx.items[0].kind == LOGIC_EFFECT_MRP_EVENT);
        assert(fx.items[0].value == cases[i].key);
        assert(fx.items[0].pressed == 1);
        release(&logic, cases[i].pad, &fx);
        assert(fx.count == 1 && fx.items[0].value == cases[i].key && fx.items[0].pressed == 0);
    }
    press(&logic, PAD_RSTICK_UP, &fx); assert(fx.count == 0);
    press(&logic, PAD_R3, &fx); assert(fx.count == 0);
    TEST("default physical input -> MRP key code including 2/8/4/6 and 1/3/7/9");
}

static void test_viewport_geometry(void) {
    Settings s;
    settings_defaults(&s);
    MrpViewport v;

    v = layout_viewport(640, 480, &s);
    assert(v.width == 360 && v.height == 480 && v.x == 140 && v.y == 0);
    assert(v.angle == 0 && v.dst_x == 140 && v.dst_y == 0 && v.dst_w == 360 && v.dst_h == 480);

    s.position = DISPLAY_POSITION_TOP;
    v = layout_viewport(640, 480, &s);
    assert(v.y == 0);
    s.mode = DISPLAY_MODE_NATIVE;
    v = layout_viewport(640, 480, &s);
    assert(v.width == 240 && v.height == 320 && v.x == 200 && v.y == 0);
    s.position = DISPLAY_POSITION_CENTER;
    v = layout_viewport(640, 480, &s);
    assert(v.y == 80);
    s.position = DISPLAY_POSITION_BOTTOM;
    v = layout_viewport(640, 480, &s);
    assert(v.y == 160);

    s.mode = DISPLAY_MODE_STRETCH;
    v = layout_viewport(640, 480, &s);
    assert(v.x == 0 && v.y == 0 && v.width == 640 && v.height == 480 && v.fills_screen);

    s.mode = DISPLAY_MODE_AUTO;
    s.position = DISPLAY_POSITION_CENTER;
    s.orientation = DISPLAY_ORIENTATION_90;
    v = layout_viewport(640, 480, &s);
    assert(v.width == 640 && v.height == 480 && v.angle == 90);
    assert(v.dst_w == 480 && v.dst_h == 640 && v.dst_x == 80 && v.dst_y == -80);

    s.orientation = DISPLAY_ORIENTATION_0;
    s.mode = DISPLAY_MODE_INTEGER_2X;
    s.position = DISPLAY_POSITION_CENTER;
    v = layout_viewport(1024, 768, &s);
    assert(v.actual_integer == 2 && !v.clipped_integer);
    assert(v.width == 480 && v.height == 640 && v.x == 272 && v.y == 64);

    s.orientation = DISPLAY_ORIENTATION_90;
    s.mode = DISPLAY_MODE_INTEGER_3X;
    v = layout_viewport(1024, 768, &s);
    assert(v.actual_integer == 3 && !v.clipped_integer);
    assert(v.width == 960 && v.height == 720 && v.x == 32 && v.y == 24);
    assert(v.dst_w == 720 && v.dst_h == 960 && NEAR(v.center_x, 512) && NEAR(v.center_y, 384));

    s.mode = DISPLAY_MODE_INTEGER_6X;
    v = layout_viewport(640, 480, &s);
    assert(v.actual_integer == 2 && v.clipped_integer && v.width == 640 && v.height == 480);
    v = layout_viewport(1024, 768, &s);
    assert(v.actual_integer == 3 && v.clipped_integer && v.width == 960 && v.height == 720);

    s.mode = DISPLAY_MODE_INTEGER_2X;
    s.orientation = DISPLAY_ORIENTATION_270;
    s.sort_mode = PROGRAM_SORT_SIZE_DESC;
    s.frame_rate = MRP_FRAME_RATE_60;
    s.position = DISPLAY_POSITION_TOP;
    v = layout_viewport(1024, 768, &s);
    assert(v.width == 640 && v.height == 480 && v.x == 192 && v.y == 0 && v.angle == 270);

    Settings adaptive;
    settings_defaults(&adaptive);
    v = layout_viewport_ex(640, 480, 320, 480, &adaptive);
    assert(v.width == 320 && v.height == 480 && v.x == 160 && v.y == 0);
    v = layout_viewport_ex(640, 480, 176, 220, &adaptive);
    assert(v.width == 384 && v.height == 480 && v.x == 128 && v.y == 0);
    v = layout_viewport_ex(640, 480, 480, 800, &adaptive);
    assert(v.width == 288 && v.height == 480 && v.x == 176 && v.y == 0);
    adaptive.mode = DISPLAY_MODE_INTEGER_2X;
    v = layout_viewport_ex(640, 480, 320, 480, &adaptive);
    assert(v.requested_integer == 2 && v.actual_integer == 1 && v.clipped_integer);
    assert(v.width == 320 && v.height == 480 && v.x == 160 && v.y == 0);
    TEST("position, mode, orientation and fitted integer scaling geometry");
}

static void test_mrp_resolution_detection(void) {
    int w = 0, h = 0;
    assert(mrp_parse_resolution_label("game-320x480.mrp", &w, &h) && w == 320 && h == 480);
    assert(mrp_parse_resolution_label("3D超音速飞行-v1002-240x320.mrp", &w, &h) && w == 240 && h == 320);
    assert(mrp_parse_resolution_label("game_240×400.mrp", &w, &h) && w == 240 && h == 400);
    assert(mrp_parse_resolution_label("320X240_demo.mrp", &w, &h) && w == 320 && h == 240);
    assert(!mrp_parse_resolution_label("app240320", &w, &h));
    assert(!mrp_parse_resolution_label("game-999x999.mrp", &w, &h));
    assert(mrp_resolution_from_crc(0x0001b575u, 374758u, &w, &h) && w == 240 && h == 400);
    assert(!mrp_resolution_from_crc(0x0001b575u, 374759u, &w, &h));
    mrp_detect_screen_size("unused", "app176220/unknown-old-game.mrp", 1, &w, &h);
    assert(w == 176 && h == 220);
    mrp_detect_screen_size("unused", "app240320/game-320x480.mrp", 1, &w, &h);
    assert(w == 320 && h == 480); /* explicit filename label wins */
    mrp_detect_screen_size("unused", "app240400/unknown.mrp", 1, &w, &h);
    assert(w == 240 && h == 400);
    mrp_detect_screen_size("unused", "app240320/unknown.mrp", 1, &w, &h);
    assert(w == 240 && h == 320);
    TEST("MRP resolution labels, known-build database lookup and folder fallback");
}

static void test_cfunction_screen_patch(void) {
    FILE *file = fopen("runtime/cfunction.ext", "rb");
    assert(file != NULL);
    assert(fseek(file, 0, SEEK_END) == 0);
    long length = ftell(file);
    assert(length > 0x20800);
    assert(fseek(file, 0, SEEK_SET) == 0);
    unsigned char *original = (unsigned char *)malloc((size_t)length);
    unsigned char *image = (unsigned char *)malloc((size_t)length);
    assert(original && image);
    assert(fread(original, 1, (size_t)length, file) == (size_t)length);
    fclose(file);
    memcpy(image, original, (size_t)length);
    assert(!cfunction_patch_screen_info(image, (size_t)length, 321, 480));
    assert(memcmp(image, original, (size_t)length) == 0);
    assert(cfunction_patch_screen_info(image, (size_t)length, 320, 480));
    uint32_t w_instruction = 0, h_instruction = 0;
    memcpy(&w_instruction, image + 0x20760, 4);
    memcpy(&h_instruction, image + 0x20768, 4);
    assert(w_instruction == (0xE3A01F00u | (320u >> 2)));
    assert(h_instruction == (0xE3A01F00u | (480u >> 2)));
    /* Only the two screeninfo immediates changed. */
    assert(memcmp(image, original, 0x20760) == 0);
    assert(memcmp(image + 0x20764, original + 0x20764, 4) == 0);
    assert(memcmp(image + 0x2076c, original + 0x2076c, (size_t)length - 0x2076c) == 0);
    free(image);
    free(original);
    TEST("cfunction.ext in-memory screeninfo patch supports 320x480 without touching the file");
}

static void test_settings_roundtrip(void) {
    const char *path = "easymrp-test-settings.ini";
    remove(path);
    remove("easymrp-test-settings.ini.tmp");
    Settings s, loaded;
    settings_defaults(&s);
    s.position = DISPLAY_POSITION_BOTTOM;
    s.mode = DISPLAY_MODE_INTEGER_4X;
    s.orientation = DISPLAY_ORIENTATION_270;
    s.mapping[PAD_Y] = MRP_TARGET_POUND;
    s.mapping[PAD_X] = MRP_TARGET_KEY_5;
    s.mapping[PAD_RSTICK_LEFT] = MRP_TARGET_NONE;
    snprintf(s.data_dir, sizeof(s.data_dir), "/home/custom mythroad");
    assert(settings_save(&s, path));
    assert(settings_load(&loaded, path));
    assert(memcmp(&s, &loaded, sizeof(s)) == 0);
    FILE *f = fopen(path, "wb");
    assert(f);
    fputs("position=99\nmode=7\norientation=2\nmap.0=18\nmap.999=3\nmap.1=-2\nmap.2=oops\n", f);
    fclose(f);
    assert(settings_load(&loaded, path));
    assert(loaded.position == DISPLAY_POSITION_CENTER);
    assert(loaded.mode == DISPLAY_MODE_INTEGER_6X);
    assert(loaded.orientation == DISPLAY_ORIENTATION_180);
    assert(loaded.frame_rate == MRP_FRAME_RATE_30);
    assert(loaded.mapping[PAD_Y] == MRP_TARGET_POUND);
    assert(loaded.mapping[PAD_A] == MRP_TARGET_SOFTRIGHT);
    assert(!settings_load(&loaded, "does-not-exist-easymrp.ini"));
    Settings d; settings_defaults(&d);
    assert(memcmp(&loaded, &d, sizeof(d)) == 0);
    // A v1 settings file with the old default Y/A targets migrates to the
    // v1.4.0 defaults exactly once; custom remaps in other slots survive.
    f = fopen(path, "wb");
    assert(f);
    fputs("# EasyMrp settings v1\nposition=1\nmode=0\norientation=0\n"
          "map.0=1\nmap.1=0\nmap.2=2\nmap.3=18\n", f);
    fclose(f);
    assert(settings_load(&loaded, path));
    assert(loaded.mapping[PAD_Y] == MRP_TARGET_SOFTLEFT);
    assert(loaded.mapping[PAD_A] == MRP_TARGET_SOFTRIGHT);
    assert(loaded.mapping[PAD_B] == MRP_TARGET_OK);
    assert(loaded.mapping[PAD_X] == MRP_TARGET_POUND); // custom binding preserved
    // v2 files with the old default unmapped X migrate X to key 0; sort
    // order is absent there and falls back to name ascending.
    f = fopen(path, "wb");
    assert(f);
    fputs("# EasyMrp settings v2\nposition=0\nmode=0\norientation=0\nmap.3=19\n", f);
    fclose(f);
    assert(settings_load(&loaded, path));
    assert(loaded.mapping[PAD_X] == MRP_TARGET_KEY_0);
    assert(loaded.sort_mode == PROGRAM_SORT_NAME_ASC);
    assert(loaded.frame_rate == MRP_FRAME_RATE_30);
    f = fopen(path, "wb");
    assert(f);
    fputs("# EasyMrp settings v2\nposition=0\nmode=0\norientation=0\nmap.3=18\n", f);
    fclose(f);
    assert(settings_load(&loaded, path));
    assert(loaded.mapping[PAD_X] == MRP_TARGET_POUND); // explicit remap survives v3 migration
    remove(path);
    remove("easymrp-test-settings.ini.tmp");
    TEST("settings save/load, invalid values and missing file fallback");
}

static void test_select_is_unconditional(void) {
    Settings s; settings_defaults(&s);
    AppLogic logic; LogicEffects fx;
    logic_init(&logic, &s, 0, true);
    press(&logic, PAD_A, &fx);
    assert(fx.count == 1 && fx.items[0].kind == LOGIC_EFFECT_MRP_EVENT && fx.items[0].value == 18);
    // Gameplay -> root menu (and the held program key is released).
    press(&logic, PAD_SELECT, &fx);
    assert(logic.overlay == OVERLAY_ROOT_MENU);
    assert(fx.count == 1 && fx.items[0].kind == LOGIC_EFFECT_MRP_EVENT && fx.items[0].pressed == 0);
    release(&logic, PAD_SELECT, &fx);
    release(&logic, PAD_A, &fx);
    tap(&logic, PAD_SELECT, &fx);
    assert(logic.overlay == OVERLAY_NONE);

    // Display settings -> SELECT -> root. A held SELECT must not auto-toggle.
    tap(&logic, PAD_SELECT, &fx); tap(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_DISPLAY_SETTINGS);
    tap(&logic, PAD_SELECT, &fx); assert(logic.overlay == OVERLAY_ROOT_MENU);

    // Key mapping list -> SELECT -> root.
    tap(&logic, PAD_DPAD_DOWN, &fx); tap(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_MAPPING_LIST);
    tap(&logic, PAD_SELECT, &fx); assert(logic.overlay == OVERLAY_ROOT_MENU);

    // Mapping picker -> SELECT -> root (not one level back to the list).
    tap(&logic, PAD_DPAD_DOWN, &fx); tap(&logic, PAD_A, &fx); tap(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_MAPPING_PICKER);
    tap(&logic, PAD_SELECT, &fx); assert(logic.overlay == OVERLAY_ROOT_MENU);

    // Exit confirmation -> SELECT -> root.
    tap(&logic, PAD_DPAD_UP, &fx); tap(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_CONFIRM_EXIT_GAME);
    tap(&logic, PAD_SELECT, &fx); assert(logic.overlay == OVERLAY_ROOT_MENU);

    // START return-home prompt -> SELECT -> root.
    press(&logic, PAD_START, &fx); assert(logic.overlay == OVERLAY_CONFIRM_HOME);
    release(&logic, PAD_START, &fx);
    tap(&logic, PAD_SELECT, &fx); assert(logic.overlay == OVERLAY_ROOT_MENU);

    // While SELECT is held, repeated key-down events are not new presses.
    press(&logic, PAD_SELECT, &fx);
    press(&logic, PAD_SELECT, &fx);
    assert(logic.overlay == OVERLAY_NONE);
    release(&logic, PAD_SELECT, &fx);
    TEST("SELECT opens the program menu from gameplay and from nested UI");
}

static void test_start_home_prompt_and_cancel(void) {
    Settings s; settings_defaults(&s);
    AppLogic logic; LogicEffects fx;
    logic_init(&logic, &s, 0, true);
    press(&logic, PAD_Y, &fx);
    press(&logic, PAD_START, &fx);
    assert(logic.overlay == OVERLAY_CONFIRM_HOME);
    assert(count_kind(&fx, LOGIC_EFFECT_EXIT_GAME) == 0);
    assert(count_kind(&fx, LOGIC_EFFECT_MRP_EVENT) == 1 && fx.items[0].pressed == 0); // releases Y
    // Repeating START while the prompt is already open does not confirm/exit.
    release(&logic, PAD_START, &fx);
    press(&logic, PAD_START, &fx);
    assert(logic.overlay == OVERLAY_CONFIRM_HOME);
    assert(count_kind(&fx, LOGIC_EFFECT_EXIT_GAME) == 0);
    release(&logic, PAD_START, &fx);
    // B cancels: the current MRP keeps running and receives input again.
    tap(&logic, PAD_B, &fx);
    assert(logic.overlay == OVERLAY_NONE && logic.screen == APP_SCREEN_RUNNING);
    release(&logic, PAD_Y, &fx); // fresh press after cancelling
    press(&logic, PAD_Y, &fx);
    assert(fx.count == 1 && fx.items[0].value == 17 && fx.items[0].pressed == 1);
    release(&logic, PAD_Y, &fx);
    // START from inside the SELECT menu prompts too; B resumes gameplay.
    press(&logic, PAD_SELECT, &fx);
    release(&logic, PAD_SELECT, &fx);
    assert(logic.overlay == OVERLAY_ROOT_MENU);
    press(&logic, PAD_START, &fx);
    assert(logic.overlay == OVERLAY_CONFIRM_HOME);
    release(&logic, PAD_START, &fx);
    tap(&logic, PAD_B, &fx);
    assert(logic.overlay == OVERLAY_NONE && logic.screen == APP_SCREEN_RUNNING);
    // A agrees: emit the safe EXIT_GAME effect and close the prompt.  The
    // state machine has no restart effect or second-START confirm path.
    press(&logic, PAD_START, &fx);
    release(&logic, PAD_START, &fx);
    press(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_NONE);
    assert(fx.count == 1 && has_effect(&fx, LOGIC_EFFECT_EXIT_GAME, 0, 0));
    release(&logic, PAD_A, &fx);
    // In the library there is no running MRP: START is a no-op.
    logic_init(&logic, &s, 0, false);
    tap(&logic, PAD_START, &fx);
    assert(logic.overlay == OVERLAY_NONE && logic.screen == APP_SCREEN_LIBRARY);
    TEST("START asks Return home; A exits MRP, B keeps running, no VM restart");
}

static void test_remapping_only_affects_the_mrp_program(void) {
    Settings s; settings_defaults(&s);
    AppLogic logic; LogicEffects fx;
    logic_init(&logic, &s, 0, true);
    press(&logic, PAD_SELECT, &fx);
    release(&logic, PAD_SELECT, &fx);
    tap(&logic, PAD_DPAD_DOWN, &fx); // root -> key mapping
    assert(logic.root_focus == 1);
    tap(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_MAPPING_LIST);
    assert(logic.mapping_focus == 0); // Y
    tap(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_MAPPING_PICKER);
    assert(logic.picker_focus == MRP_TARGET_SOFTLEFT);
    tap(&logic, PAD_DPAD_UP, &fx); // moves through the target choices
    // Choose Unmapped explicitly by moving to index 19 from the current index.
    while (logic.picker_focus != MRP_TARGET_NONE) tap(&logic, PAD_DPAD_DOWN, &fx);
    press(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_MAPPING_LIST);
    assert(s.mapping[PAD_Y] == MRP_TARGET_NONE);
    assert(has_effect(&fx, LOGIC_EFFECT_SAVE_SETTINGS, 0, 0));
    release(&logic, PAD_A, &fx);
    tap(&logic, PAD_B, &fx); // root
    tap(&logic, PAD_B, &fx); // close menu
    assert(logic.overlay == OVERLAY_NONE);
    press(&logic, PAD_Y, &fx); assert(fx.count == 0);
    release(&logic, PAD_Y, &fx);
    // A is unmapped in the emulator UI only? The UI still uses A to confirm.
    tap(&logic, PAD_SELECT, &fx); // root
    tap(&logic, PAD_A, &fx); // display settings regardless of remapped Y
    assert(logic.overlay == OVERLAY_DISPLAY_SETTINGS);
    Settings before = s;
    tap(&logic, PAD_A, &fx);
    assert(s.position != before.position); // cycling UI setting through physical A still works
    // SELECT opens the menu regardless of the mapping table.
    press(&logic, PAD_SELECT, &fx); assert(logic.overlay == OVERLAY_ROOT_MENU);
    // Put a mapped program key on A and verify it neither confirms UI nor gets menu interference.
    release(&logic, PAD_SELECT, &fx);
    press(&logic, PAD_SELECT, &fx); // close root
    release(&logic, PAD_SELECT, &fx);
    settings_set_mapping(&s, PAD_A, MRP_TARGET_KEY_9);
    release(&logic, PAD_A, &fx);
    press(&logic, PAD_A, &fx);
    assert(fx.count == 1 && fx.items[0].value == 9 && fx.items[0].pressed == 1);
    release(&logic, PAD_A, &fx);
    // Reset defaults through X stays available in the mapping list.
    press(&logic, PAD_SELECT, &fx); release(&logic, PAD_SELECT, &fx);
    tap(&logic, PAD_DPAD_DOWN, &fx); tap(&logic, PAD_A, &fx);
    tap(&logic, PAD_X, &fx);
    assert(s.mapping[PAD_A] == MRP_TARGET_SOFTRIGHT && s.mapping[PAD_Y] == MRP_TARGET_SOFTLEFT);
    TEST("remapping changes MRP input only; SELECT/START/A/B UI stays fixed");
}

static void test_reference_counts_and_input_swallowing(void) {
    Settings s; settings_defaults(&s);
    s.mapping[PAD_Y] = MRP_TARGET_LEFT;
    s.mapping[PAD_A] = MRP_TARGET_LEFT;
    AppLogic logic; LogicEffects fx;
    logic_init(&logic, &s, 0, true);
    press(&logic, PAD_Y, &fx);
    assert(fx.count == 1 && fx.items[0].value == 14 && fx.items[0].pressed == 1);
    press(&logic, PAD_A, &fx);
    assert(fx.count == 0); // already held by Y
    release(&logic, PAD_Y, &fx);
    assert(fx.count == 0); // A still holds it
    release(&logic, PAD_A, &fx);
    assert(fx.count == 1 && fx.items[0].value == 14 && fx.items[0].pressed == 0);
    // While the menu is open, D-pad navigates and never reaches the MRP program.
    press(&logic, PAD_SELECT, &fx); release(&logic, PAD_SELECT, &fx);
    press(&logic, PAD_DPAD_DOWN, &fx);
    assert(fx.count == 0 && logic.root_focus == 1);
    release(&logic, PAD_DPAD_DOWN, &fx);
    assert(fx.count == 0);
    press(&logic, PAD_SELECT, &fx); release(&logic, PAD_SELECT, &fx);
    press(&logic, PAD_DPAD_DOWN, &fx);
    assert(fx.count == 1 && fx.items[0].value == 13 && fx.items[0].pressed == 1);
    release(&logic, PAD_DPAD_DOWN, &fx);
    assert(fx.count == 1 && fx.items[0].pressed == 0);
    TEST("multiple sources sharing a key use reference counts; menu swallows game input");
}

static void test_menu_flows_and_library(void) {
    Settings s; settings_defaults(&s);
    AppLogic logic; LogicEffects fx;
    logic_init(&logic, &s, 3, false);
    tap(&logic, PAD_DPAD_UP, &fx); assert(logic.program_focus == 2);
    press(&logic, PAD_A, &fx); assert(has_effect(&fx, LOGIC_EFFECT_LOAD_PROGRAM, 2, 0));
    release(&logic, PAD_A, &fx);
    // root > display: A or left/right cycles and persists
    tap(&logic, PAD_SELECT, &fx); tap(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_DISPLAY_SETTINGS);
    tap(&logic, PAD_DPAD_DOWN, &fx); assert(logic.display_focus == 1);
    int old = s.mode;
    press(&logic, PAD_A, &fx); assert(s.mode == (old + 1) % DISPLAY_MODE_COUNT);
    assert(has_effect(&fx, LOGIC_EFFECT_SAVE_SETTINGS, 0, 0));
    release(&logic, PAD_A, &fx);
    tap(&logic, PAD_DPAD_LEFT, &fx); assert(s.mode == old);
    tap(&logic, PAD_B, &fx); assert(logic.overlay == OVERLAY_ROOT_MENU);
    tap(&logic, PAD_B, &fx); assert(logic.overlay == OVERLAY_NONE);
    // Exit from library asks to exit the app; from a running program it returns to library.
    tap(&logic, PAD_SELECT, &fx); tap(&logic, PAD_DPAD_UP, &fx); // root focus 0 -> up wraps to Exit
    assert(logic.root_focus == 2);
    tap(&logic, PAD_A, &fx); assert(logic.overlay == OVERLAY_CONFIRM_EXIT_APP);
    tap(&logic, PAD_B, &fx); assert(logic.overlay == OVERLAY_ROOT_MENU);
    tap(&logic, PAD_A, &fx); assert(logic.overlay == OVERLAY_CONFIRM_EXIT_APP);
    press(&logic, PAD_A, &fx); assert(has_effect(&fx, LOGIC_EFFECT_EXIT_APP, 0, 0));
    release(&logic, PAD_A, &fx);
    // Root menu is now only display, mapping and exit: the directory picker
    // and its settings were removed in favour of the fixed three-folder map.
    assert(logic.root_item_count == 3);
    tap(&logic, PAD_SELECT, &fx);
    assert(logic.overlay == OVERLAY_ROOT_MENU && logic.root_focus == 0);
    tap(&logic, PAD_DPAD_DOWN, &fx); assert(logic.root_focus == 1);
    tap(&logic, PAD_DPAD_DOWN, &fx); assert(logic.root_focus == 2);
    press(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_CONFIRM_EXIT_APP);
    assert(fx.count == 0);
    release(&logic, PAD_A, &fx);
    tap(&logic, PAD_B, &fx); assert(logic.overlay == OVERLAY_ROOT_MENU && logic.root_focus == 2);
    tap(&logic, PAD_DPAD_DOWN, &fx); assert(logic.root_focus == 0);
    tap(&logic, PAD_B, &fx); assert(logic.overlay == OVERLAY_NONE);
    logic_set_running(&logic);
    tap(&logic, PAD_SELECT, &fx); tap(&logic, PAD_DPAD_UP, &fx);
    assert(logic.root_focus == 2);
    tap(&logic, PAD_A, &fx); assert(logic.overlay == OVERLAY_CONFIRM_EXIT_GAME);
    press(&logic, PAD_A, &fx); assert(has_effect(&fx, LOGIC_EFFECT_EXIT_GAME, 0, 0));
    release(&logic, PAD_A, &fx);
    logic_set_library(&logic, 2);
    assert(logic.screen == APP_SCREEN_LIBRARY && logic.overlay == OVERLAY_NONE && logic.program_focus <= 1);
    TEST("menu navigation, display cycling, exit confirmations and library navigation");
}

static void test_simultaneous_and_last_pressed_direction(void) {
    Settings s; settings_defaults(&s);
    AppLogic logic; LogicEffects fx;
    logic_init(&logic, &s, 0, true);
    press(&logic, PAD_DPAD_DOWN, &fx);
    assert(fx.count == 1 && fx.items[0].value == 13 && fx.items[0].pressed == 1);
    press(&logic, PAD_DPAD_RIGHT, &fx);
    // DOWN+RIGHT holds both real arrow keys and never synthesizes key 9.
    assert(fx.count == 1 && fx.items[0].value == 15 && fx.items[0].pressed == 1);
    assert(logic.target_refs[MRP_TARGET_DOWN] == 1 && logic.target_refs[MRP_TARGET_RIGHT] == 1);
    assert(logic.target_refs[MRP_TARGET_KEY_9] == 0);
    // Pressing UP wins the vertical axis across the arrow/numeric groups:
    // DOWN is released and UP appears while RIGHT stays held.
    press(&logic, PAD_DPAD_UP, &fx);
    assert(fx.count == 2);
    assert(fx.items[0].value == 13 && fx.items[0].pressed == 0);
    assert(fx.items[1].value == 12 && fx.items[1].pressed == 1);
    assert(logic.target_refs[MRP_TARGET_UP] == 1);
    assert(logic.target_refs[MRP_TARGET_RIGHT] == 1);
    assert(logic.target_refs[MRP_TARGET_DOWN] == 0);
    assert(logic.target_refs[MRP_TARGET_KEY_3] == 0);
    release(&logic, PAD_DPAD_DOWN, &fx);
    assert(fx.count == 0); // already released by newest-press priority
    release(&logic, PAD_DPAD_RIGHT, &fx);
    assert(fx.count == 1 && fx.items[0].value == 15 && fx.items[0].pressed == 0);
    release(&logic, PAD_DPAD_UP, &fx);
    assert(fx.count == 1 && fx.items[0].value == 12 && fx.items[0].pressed == 0);
    // Releasing a newer conflicting direction brings the still-held older one back.
    press(&logic, PAD_DPAD_LEFT, &fx);
    assert(fx.count == 1 && fx.items[0].value == 14 && fx.items[0].pressed == 1);
    press(&logic, PAD_DPAD_RIGHT, &fx);
    assert(fx.count == 2);
    assert(fx.items[0].value == 14 && fx.items[0].pressed == 0);
    assert(fx.items[1].value == 15 && fx.items[1].pressed == 1);
    release(&logic, PAD_DPAD_RIGHT, &fx);
    assert(fx.count == 2);
    assert(fx.items[0].value == 15 && fx.items[0].pressed == 0);
    assert(fx.items[1].value == 14 && fx.items[1].pressed == 1);
    assert(logic.target_refs[MRP_TARGET_LEFT] == 1 && logic.target_refs[MRP_TARGET_RIGHT] == 0);
    release(&logic, PAD_DPAD_LEFT, &fx);
    assert(fx.count == 1 && fx.items[0].value == 14 && fx.items[0].pressed == 0);
    // Diagonal hold/release: releasing RIGHT leaves DOWN active and re-presses
    // it for single-key guests, then releasing DOWN releases it.
    press(&logic, PAD_DPAD_DOWN, &fx);
    press(&logic, PAD_DPAD_RIGHT, &fx);
    assert(fx.count == 1 && fx.items[0].value == 15 && fx.items[0].pressed == 1);
    release(&logic, PAD_DPAD_RIGHT, &fx);
    assert(fx.count == 2);
    assert(fx.items[0].value == 15 && fx.items[0].pressed == 0);
    assert(fx.items[1].value == 13 && fx.items[1].pressed == 1);
    assert(logic.target_refs[MRP_TARGET_DOWN] == 1);
    release(&logic, PAD_DPAD_DOWN, &fx);
    assert(fx.count == 1 && fx.items[0].value == 13 && fx.items[0].pressed == 0);
    TEST("held directions: no synthesized key, simultaneous axes, axis priority and old key resume");
}

static void test_held_key_restored_for_single_key_guest(void) {
    Settings s; settings_defaults(&s);
    AppLogic logic; LogicEffects fx;
    logic_init(&logic, &s, 0, true);
    // 丧尸危城-style guest: it remembers only the latest key.  Holding OK,
    // pressing RIGHT, then releasing RIGHT must send OK press again.
    press(&logic, PAD_B, &fx); // default B = MRP OK (20)
    assert(fx.count == 1 && fx.items[0].value == 20 && fx.items[0].pressed == 1);
    press(&logic, PAD_DPAD_RIGHT, &fx);
    assert(fx.count == 1 && fx.items[0].value == 15 && fx.items[0].pressed == 1);
    release(&logic, PAD_DPAD_RIGHT, &fx);
    assert(fx.count == 2);
    assert(fx.items[0].value == 15 && fx.items[0].pressed == 0);
    assert(fx.items[1].value == 20 && fx.items[1].pressed == 1);
    release(&logic, PAD_B, &fx);
    assert(fx.count == 1 && fx.items[0].value == 20 && fx.items[0].pressed == 0);

    // With OK + DOWN + RIGHT held only the real RIGHT key is added (no key 9).
    // Releasing RIGHT restores only the newest still-held older key (DOWN),
    // not the even older OK. Releasing DOWN next restores OK.
    press(&logic, PAD_B, &fx);
    press(&logic, PAD_DPAD_DOWN, &fx);
    press(&logic, PAD_DPAD_RIGHT, &fx);
    assert(fx.count == 1 && fx.items[0].value == 15 && fx.items[0].pressed == 1);
    release(&logic, PAD_DPAD_RIGHT, &fx);
    assert(fx.count == 2);
    assert(fx.items[0].value == 15 && fx.items[0].pressed == 0);
    assert(fx.items[1].value == 13 && fx.items[1].pressed == 1);
    assert(logic.target_refs[MRP_TARGET_OK] == 1 && logic.target_refs[MRP_TARGET_DOWN] == 1);
    release(&logic, PAD_DPAD_DOWN, &fx);
    assert(fx.count == 2);
    assert(fx.items[0].value == 13 && fx.items[0].pressed == 0);
    assert(fx.items[1].value == 20 && fx.items[1].pressed == 1);
    release(&logic, PAD_B, &fx);
    assert(fx.count == 1 && fx.items[0].value == 20 && fx.items[0].pressed == 0);
    TEST("single-key guest: releasing newest key re-presses the newest held older key (OK)");
}

static void assert_no_synthesized_keys(const AppLogic *logic) {
    assert(logic->target_refs[MRP_TARGET_KEY_1] == 0);
    assert(logic->target_refs[MRP_TARGET_KEY_3] == 0);
    assert(logic->target_refs[MRP_TARGET_KEY_7] == 0);
    assert(logic->target_refs[MRP_TARGET_KEY_9] == 0);
}

static void test_no_synthesized_diagonal_buttons(void) {
    Settings s; settings_defaults(&s);
    AppLogic logic; LogicEffects fx;
    struct { int first, second, first_key, second_key; } cases[] = {
        {PAD_DPAD_UP, PAD_DPAD_LEFT, 12, 14},
        {PAD_DPAD_UP, PAD_DPAD_RIGHT, 12, 15},
        {PAD_DPAD_DOWN, PAD_DPAD_LEFT, 13, 14},
        {PAD_DPAD_DOWN, PAD_DPAD_RIGHT, 13, 15},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        logic_init(&logic, &s, 0, true);
        press(&logic, cases[i].first, &fx);
        assert(fx.count == 1 && fx.items[0].value == cases[i].first_key && fx.items[0].pressed == 1);
        press(&logic, cases[i].second, &fx);
        // D-pad diagonal holds both real arrow keys and synthesizes nothing.
        assert(fx.count == 1 && fx.items[0].value == cases[i].second_key && fx.items[0].pressed == 1);
        assert_no_synthesized_keys(&logic);
        release(&logic, cases[i].second, &fx);
        assert(fx.count == 2);
        assert(fx.items[0].value == cases[i].second_key && fx.items[0].pressed == 0);
        assert(fx.items[1].value == cases[i].first_key && fx.items[1].pressed == 1);
        release(&logic, cases[i].first, &fx);
        assert(fx.count == 1 && fx.items[0].value == cases[i].first_key && fx.items[0].pressed == 0);
    }
    // Remapped real buttons producing numeric 2/4/6/8 also synthesize nothing.
    Settings numeric; settings_defaults(&numeric);
    numeric.mapping[PAD_DPAD_UP] = MRP_TARGET_KEY_2;
    numeric.mapping[PAD_DPAD_DOWN] = MRP_TARGET_KEY_8;
    numeric.mapping[PAD_DPAD_LEFT] = MRP_TARGET_KEY_4;
    numeric.mapping[PAD_DPAD_RIGHT] = MRP_TARGET_KEY_6;
    struct { int first, second, first_key, second_key; } numeric_cases[] = {
        {PAD_DPAD_UP, PAD_DPAD_LEFT, 2, 4},
        {PAD_DPAD_UP, PAD_DPAD_RIGHT, 2, 6},
        {PAD_DPAD_DOWN, PAD_DPAD_LEFT, 8, 4},
        {PAD_DPAD_DOWN, PAD_DPAD_RIGHT, 8, 6},
    };
    for (size_t i = 0; i < sizeof(numeric_cases) / sizeof(numeric_cases[0]); ++i) {
        logic_init(&logic, &numeric, 0, true);
        press(&logic, numeric_cases[i].first, &fx);
        assert(fx.count == 1 && fx.items[0].value == numeric_cases[i].first_key && fx.items[0].pressed == 1);
        press(&logic, numeric_cases[i].second, &fx);
        assert(fx.count == 1 && fx.items[0].value == numeric_cases[i].second_key && fx.items[0].pressed == 1);
        assert_no_synthesized_keys(&logic);
        release(&logic, numeric_cases[i].second, &fx);
        assert(fx.count == 2);
        assert(fx.items[0].value == numeric_cases[i].second_key && fx.items[0].pressed == 0);
        assert(fx.items[1].value == numeric_cases[i].first_key && fx.items[1].pressed == 1);
        release(&logic, numeric_cases[i].first, &fx);
    }
    // Releasing OK with a D-pad diagonal held restores the newest remaining
    // real direction (LEFT), not a synthesized corner or OK.
    logic_init(&logic, &s, 0, true);
    press(&logic, PAD_DPAD_UP, &fx);
    press(&logic, PAD_DPAD_LEFT, &fx);
    press(&logic, PAD_B, &fx);
    assert(fx.count == 1 && fx.items[0].value == 20 && fx.items[0].pressed == 1);
    release(&logic, PAD_B, &fx);
    assert(fx.count == 2);
    assert(fx.items[0].value == 20 && fx.items[0].pressed == 0);
    assert(fx.items[1].value == 14 && fx.items[1].pressed == 1);
    assert_no_synthesized_keys(&logic);
    // Opposite directions across arrow and keypad groups use newest priority.
    logic_init(&logic, &s, 0, true);
    press(&logic, PAD_LSTICK_DOWN, &fx); // 8 = down
    press(&logic, PAD_DPAD_UP, &fx);     // arrow up is newer
    assert(fx.count == 2);
    assert(fx.items[0].value == 8 && fx.items[0].pressed == 0);
    assert(fx.items[1].value == 12 && fx.items[1].pressed == 1);
    release(&logic, PAD_DPAD_UP, &fx);
    assert(fx.count == 2);
    assert(fx.items[0].value == 12 && fx.items[0].pressed == 0);
    assert(fx.items[1].value == 8 && fx.items[1].pressed == 1);
    TEST("no synthesized buttons: D-pad and remapped numeric presses emit only their mapped keys");
}

static void test_analog_sticks_do_not_synthesize_diagonal_keys(void) {
    Settings s; settings_defaults(&s);
    AppLogic logic; LogicEffects fx;
    struct { int first, second, first_key, second_key; } cases[] = {
        {PAD_LSTICK_UP, PAD_LSTICK_LEFT, 2, 4},
        {PAD_LSTICK_UP, PAD_LSTICK_RIGHT, 2, 6},
        {PAD_LSTICK_DOWN, PAD_LSTICK_LEFT, 8, 4},
        {PAD_LSTICK_DOWN, PAD_LSTICK_RIGHT, 8, 6},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        logic_init(&logic, &s, 0, true);
        press(&logic, cases[i].first, &fx);
        assert(fx.count == 1 && fx.items[0].value == cases[i].first_key && fx.items[0].pressed == 1);
        press(&logic, cases[i].second, &fx);
        assert(fx.count == 1 && fx.items[0].value == cases[i].second_key && fx.items[0].pressed == 1);
        assert_no_synthesized_keys(&logic);
        release(&logic, cases[i].second, &fx);
        assert(fx.count == 2);
        assert(fx.items[0].value == cases[i].second_key && fx.items[0].pressed == 0);
        assert(fx.items[1].value == cases[i].first_key && fx.items[1].pressed == 1);
        release(&logic, cases[i].first, &fx);
        assert(fx.count == 1 && fx.items[0].value == cases[i].first_key && fx.items[0].pressed == 0);
    }
    // Right stick behaves the same when remapped to 2/4/6/8.
    Settings r; settings_defaults(&r);
    r.mapping[PAD_RSTICK_UP] = MRP_TARGET_KEY_2;
    r.mapping[PAD_RSTICK_DOWN] = MRP_TARGET_KEY_8;
    r.mapping[PAD_RSTICK_LEFT] = MRP_TARGET_KEY_4;
    r.mapping[PAD_RSTICK_RIGHT] = MRP_TARGET_KEY_6;
    logic_init(&logic, &r, 0, true);
    press(&logic, PAD_RSTICK_UP, &fx);
    assert(fx.count == 1 && fx.items[0].value == 2 && fx.items[0].pressed == 1);
    press(&logic, PAD_RSTICK_LEFT, &fx);
    assert(fx.count == 1 && fx.items[0].value == 4 && fx.items[0].pressed == 1);
    assert_no_synthesized_keys(&logic);
    release(&logic, PAD_RSTICK_LEFT, &fx);
    assert(fx.count == 2);
    assert(fx.items[0].value == 4 && fx.items[0].pressed == 0);
    assert(fx.items[1].value == 2 && fx.items[1].pressed == 1);
    release(&logic, PAD_RSTICK_UP, &fx);
    assert(fx.count == 1 && fx.items[0].value == 2 && fx.items[0].pressed == 0);
    TEST("analog stick diagonals hold only adjacent mapped keys; no synthetic 1/3/7/9 for left or right stick");
}

static void test_frame_rate_setting_and_period(void) {
    Settings s;
    settings_defaults(&s);
    assert(s.frame_rate == MRP_FRAME_RATE_30);
    assert(settings_valid_frame_rate(20) && settings_valid_frame_rate(30) &&
           settings_valid_frame_rate(60) && settings_valid_frame_rate(0));
    assert(!settings_valid_frame_rate(15) && !settings_valid_frame_rate(31));
    assert(strcmp(settings_frame_rate_label(30, false), "30 FPS") == 0);
    assert(strstr(settings_frame_rate_label(0, false), "无限") != NULL);
    assert(strcmp(settings_frame_rate_label(0, true), "Unlimited") == 0);
    settings_cycle(&s, 3, 1);
    assert(s.frame_rate == MRP_FRAME_RATE_60);
    settings_cycle(&s, 3, 1);
    assert(s.frame_rate == MRP_FRAME_RATE_UNLIMITED);
    settings_cycle(&s, 3, 1);
    assert(s.frame_rate == MRP_FRAME_RATE_20);
    settings_cycle(&s, 3, 1);
    assert(s.frame_rate == MRP_FRAME_RATE_30);
    settings_cycle(&s, 3, -1);
    assert(s.frame_rate == MRP_FRAME_RATE_20);
    // A requested interval shorter than the cap is stretched; slower native
    // intervals are preserved.  Unlimited leaves the guest interval alone.
    assert(settings_mrp_period_ms(MRP_FRAME_RATE_30, 10) == 34);
    assert(settings_mrp_period_ms(MRP_FRAME_RATE_30, 40) == 40);
    assert(settings_mrp_period_ms(MRP_FRAME_RATE_20, 1) == 50);
    assert(settings_mrp_period_ms(MRP_FRAME_RATE_60, 1) == 17);
    assert(settings_mrp_period_ms(MRP_FRAME_RATE_UNLIMITED, 1) == 1);
    assert(settings_mrp_period_ms(999, 1) == 34);

    settings_defaults(&s);
    AppLogic logic; LogicEffects fx;
    logic_init(&logic, &s, 0, false);
    press(&logic, PAD_SELECT, &fx); release(&logic, PAD_SELECT, &fx);
    press(&logic, PAD_A, &fx); release(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_DISPLAY_SETTINGS);
    for (int i = 0; i < 3; ++i) tap(&logic, PAD_DPAD_DOWN, &fx);
    assert(logic.display_focus == 3);
    int old = s.frame_rate;
    press(&logic, PAD_A, &fx);
    assert(s.frame_rate == MRP_FRAME_RATE_60);
    assert(has_effect(&fx, LOGIC_EFFECT_SAVE_SETTINGS, 0, 0));
    release(&logic, PAD_A, &fx);
    tap(&logic, PAD_DPAD_LEFT, &fx);
    assert(s.frame_rate == old);
    tap(&logic, PAD_DPAD_DOWN, &fx);
    assert(logic.display_focus == 0);
    tap(&logic, PAD_B, &fx); tap(&logic, PAD_B, &fx);
    assert(logic.overlay == OVERLAY_NONE);
    TEST("frame-rate setting cycles 20/30/60/unlimited, defaults 30 and caps the timer period");
}

static void test_program_refresh_favorites_sort_delete_menu(void) {
    Settings s; settings_defaults(&s);
    AppLogic logic; LogicEffects fx;
    logic_init(&logic, &s, 3, false);
    logic.program_focus = 1;
    press(&logic, PAD_X, &fx);
    assert(fx.count == 1 && fx.items[0].kind == LOGIC_EFFECT_REFRESH_PROGRAMS);
    release(&logic, PAD_X, &fx);
    press(&logic, PAD_Y, &fx);
    assert(logic.overlay == OVERLAY_PROGRAM_MENU && logic.program_menu_focus == 0);
    release(&logic, PAD_Y, &fx);
    press(&logic, PAD_A, &fx);
    assert(fx.count == 1 && fx.items[0].kind == LOGIC_EFFECT_SET_FAVORITE && fx.items[0].value == 1);
    assert(logic.overlay == OVERLAY_NONE);
    release(&logic, PAD_A, &fx);

    press(&logic, PAD_Y, &fx); release(&logic, PAD_Y, &fx);
    tap(&logic, PAD_DPAD_DOWN, &fx);
    tap(&logic, PAD_DPAD_DOWN, &fx);
    assert(logic.program_menu_focus == 2);
    press(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_PROGRAM_SORT && logic.program_sort_focus == s.sort_mode);
    release(&logic, PAD_A, &fx);
    tap(&logic, PAD_DPAD_DOWN, &fx);
    assert(logic.program_sort_focus == PROGRAM_SORT_NAME_DESC);
    press(&logic, PAD_A, &fx);
    assert(s.sort_mode == PROGRAM_SORT_NAME_DESC);
    assert(has_effect(&fx, LOGIC_EFFECT_SET_PROGRAM_SORT, PROGRAM_SORT_NAME_DESC, 0));
    assert(has_effect(&fx, LOGIC_EFFECT_SAVE_SETTINGS, 0, 0));
    assert(logic.overlay == OVERLAY_NONE);
    release(&logic, PAD_A, &fx);

    press(&logic, PAD_Y, &fx); release(&logic, PAD_Y, &fx);
    tap(&logic, PAD_DPAD_DOWN, &fx); tap(&logic, PAD_DPAD_DOWN, &fx);
    press(&logic, PAD_A, &fx); release(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_PROGRAM_SORT);
    tap(&logic, PAD_B, &fx);
    assert(logic.overlay == OVERLAY_PROGRAM_MENU);
    tap(&logic, PAD_DPAD_DOWN, &fx);
    assert(logic.program_menu_focus == 3);
    press(&logic, PAD_A, &fx); release(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_CONFIRM_DELETE_PROGRAM);
    tap(&logic, PAD_B, &fx);
    assert(logic.overlay == OVERLAY_PROGRAM_MENU);
    tap(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_CONFIRM_DELETE_PROGRAM);
    press(&logic, PAD_A, &fx);
    assert(has_effect(&fx, LOGIC_EFFECT_DELETE_PROGRAM, logic.program_focus, 0));
    assert(logic.overlay == OVERLAY_NONE);
    release(&logic, PAD_A, &fx);

    press(&logic, PAD_Y, &fx); release(&logic, PAD_Y, &fx);
    tap(&logic, PAD_DPAD_UP, &fx);
    assert(logic.program_menu_focus == 4);
    press(&logic, PAD_A, &fx); release(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_NONE);
    TEST("X refresh, Y program menu actions, sort submenu and delete confirmation");
}

static void test_gizlet_swap_ab(void) {
    // Gizlet OS's GIZLET_SWAP_AB=1 trades the physical controller A and B
    // before the app sees them.  SELECT and START never move.
    assert(logic_effective_pad(PAD_A, false) == PAD_A);
    assert(logic_effective_pad(PAD_B, false) == PAD_B);
    assert(logic_effective_pad(PAD_A, true) == PAD_B);
    assert(logic_effective_pad(PAD_B, true) == PAD_A);
    for (int pad = 0; pad < PAD_COUNT; ++pad) {
        if (pad != PAD_A && pad != PAD_B) assert(logic_effective_pad(pad, true) == pad);
    }

    Settings s; settings_defaults(&s);
    AppLogic logic; LogicEffects fx;
    logic_init(&logic, &s, 0, true);
    // In a swapped profile, SDL's B (the physical A button) is Gizlet A:
    // it sends Right softkey to MRP instead of OK.
    int gizlet_a = logic_effective_pad(PAD_B, true);
    int gizlet_b = logic_effective_pad(PAD_A, true);
    assert(gizlet_a == PAD_A && gizlet_b == PAD_B);
    press(&logic, gizlet_a, &fx);
    assert(fx.count == 1 && fx.items[0].value == 18 && fx.items[0].pressed == 1);
    release(&logic, gizlet_a, &fx);
    press(&logic, gizlet_b, &fx);
    assert(fx.count == 1 && fx.items[0].value == 20 && fx.items[0].pressed == 1);
    release(&logic, gizlet_b, &fx);

    // The same swapped input confirms in the library, goes back from a
    // mapping list and still lets SELECT/START work unchanged.
    logic_set_library(&logic, 1);
    press(&logic, gizlet_a, &fx); assert(has_effect(&fx, LOGIC_EFFECT_LOAD_PROGRAM, 0, 0));
    release(&logic, gizlet_a, &fx);
    logic_init(&logic, &s, 0, false);
    int select_effective = logic_effective_pad(PAD_SELECT, true);
    int start_effective = logic_effective_pad(PAD_START, true);
    assert(select_effective == PAD_SELECT && start_effective == PAD_START);
    tap(&logic, select_effective, &fx); assert(logic.overlay == OVERLAY_ROOT_MENU);
    tap(&logic, gizlet_a, &fx); assert(logic.overlay == OVERLAY_DISPLAY_SETTINGS);
    tap(&logic, gizlet_b, &fx); assert(logic.overlay == OVERLAY_ROOT_MENU);
    logic_set_running(&logic);
    tap(&logic, start_effective, &fx); assert(logic.overlay == OVERLAY_CONFIRM_HOME);
    tap(&logic, gizlet_b, &fx); assert(logic.overlay == OVERLAY_NONE);
    TEST("GIZLET_SWAP_AB trades A/B in both menus and MRP defaults; SELECT/START stay fixed");
}

static void test_sdl_to_gizlet_ab_baseline(void) {
    // Gizlet OS update: SDL's standardized south=A/east=B now matches the
    // Gizlet baseline, so the SDL labels pass through (no second swap).
    assert(logic_sdl_ab_to_pad(true) == PAD_A);
    assert(logic_sdl_ab_to_pad(false) == PAD_B);
    Settings s; settings_defaults(&s);
    AppLogic logic; LogicEffects fx;
    logic_init(&logic, &s, 0, true);
    // SDL A -> Gizlet A -> MRP Right softkey; SDL B -> Gizlet B -> MRP OK.
    int gizlet_a = logic_effective_pad(logic_sdl_ab_to_pad(true), false);
    int gizlet_b = logic_effective_pad(logic_sdl_ab_to_pad(false), false);
    assert(gizlet_a == PAD_A && gizlet_b == PAD_B);
    press(&logic, gizlet_a, &fx);
    assert(fx.count == 1 && fx.items[0].value == 18 && fx.items[0].pressed == 1);
    release(&logic, gizlet_a, &fx);
    press(&logic, gizlet_b, &fx);
    assert(fx.count == 1 && fx.items[0].value == 20 && fx.items[0].pressed == 1);
    release(&logic, gizlet_b, &fx);
    TEST("SDL A/B follows the updated Gizlet OS convention before MRP and menu rules");
}

static void test_write_file(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    assert(file != NULL);
    assert(fputs(text, file) >= 0);
    assert(fclose(file) == 0);
}

static bool test_file_exists(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    fclose(file);
    return true;
}

static void test_mrp_metadata_gbk(void) {
    static const unsigned char app_gbk[] = {0xd2, 0xec, 0xd0, 0xce, 0xa3, 0xa1};
    char text[64];
    assert(mrp_decode_gbk(app_gbk, sizeof(app_gbk), text, sizeof(text)));
    assert(strcmp(text, "异形！") == 0);

    unsigned char header[240];
    memset(header, 0, sizeof(header));
    memcpy(header, "MRPG", 4);
    memcpy(header + 28, app_gbk, sizeof(app_gbk));
    memcpy(header + 88, "SIMLINK", 7);
    const char *path = "build/tests/easymrp-meta-test.mrp";
    FILE *file = fopen(path, "wb");
    assert(file != NULL);
    assert(fwrite(header, 1, sizeof(header), file) == sizeof(header));
    assert(fclose(file) == 0);
    MrpMeta meta;
    assert(mrp_read_meta(path, &meta));
    assert(strcmp(meta.appname, "异形！") == 0);
    assert(strcmp(meta.vendor, "SIMLINK") == 0);
    remove(path);

    unsigned char bad[240];
    memset(bad, 0, sizeof(bad));
    assert(!mrp_read_meta(path, &meta));
    TEST("MRP header appname/vendor are decoded from GBK for the library title");
}

static bool has_effect_kind(const LogicEffects *fx, LogicEffectKind kind) {
    for (int i = 0; i < fx->count; ++i) if (fx->items[i].kind == kind) return true;
    return false;
}

static void test_library_tabs_paging_and_repeat_timing(void) {
    Settings s;
    settings_defaults(&s);
    AppLogic logic;
    LogicEffects fx;
    logic_init(&logic, &s, 9, false);
    assert(logic.library_tab == LIBRARY_TAB_ALL);

    // R2 moves All -> Favorites -> History -> All; L2 moves backwards.
    press(&logic, PAD_R2, &fx);
    assert(logic.library_tab == LIBRARY_TAB_FAVORITES && logic.program_focus == 0);
    assert(has_effect(&fx, LOGIC_EFFECT_SET_LIBRARY_TAB, LIBRARY_TAB_FAVORITES, 0));
    release(&logic, PAD_R2, &fx);
    tap(&logic, PAD_R2, &fx);
    assert(logic.library_tab == LIBRARY_TAB_HISTORY);
    tap(&logic, PAD_R2, &fx);
    assert(logic.library_tab == LIBRARY_TAB_ALL);
    press(&logic, PAD_L2, &fx);
    assert(logic.library_tab == LIBRARY_TAB_HISTORY);
    assert(has_effect(&fx, LOGIC_EFFECT_SET_LIBRARY_TAB, LIBRARY_TAB_HISTORY, 0));
    release(&logic, PAD_L2, &fx);

    // L1/R1 request a page step in the library; D-pad still moves one row.
    press(&logic, PAD_R1, &fx);
    assert(has_effect(&fx, LOGIC_EFFECT_LIBRARY_PAGE, 1, 0));
    release(&logic, PAD_R1, &fx);
    press(&logic, PAD_L1, &fx);
    assert(has_effect(&fx, LOGIC_EFFECT_LIBRARY_PAGE, -1, 0));
    release(&logic, PAD_L1, &fx);
    tap(&logic, PAD_DPAD_DOWN, &fx);
    assert(logic.program_focus == 1);

    // While a program runs, L2/R2/L1/R1 remain MRP inputs and never switch tabs.
    int tab_before = logic.library_tab;
    logic_set_running(&logic);
    press(&logic, PAD_R2, &fx);
    assert(logic.library_tab == tab_before && !has_effect_kind(&fx, LOGIC_EFFECT_SET_LIBRARY_TAB));
    release(&logic, PAD_R2, &fx);
    press(&logic, PAD_R1, &fx);
    assert(!has_effect_kind(&fx, LOGIC_EFFECT_LIBRARY_PAGE));
    release(&logic, PAD_R1, &fx);

    // Hold-repeat interval: initial slow rate, monotonically faster, max at 3 s.
    assert(logic_library_repeat_interval_ms(0) == LIBRARY_REPEAT_SLOW_MS);
    assert(logic_library_repeat_interval_ms(LIBRARY_REPEAT_DELAY_MS) == LIBRARY_REPEAT_SLOW_MS);
    unsigned int a = logic_library_repeat_interval_ms(1000);
    unsigned int b = logic_library_repeat_interval_ms(2000);
    assert(a < LIBRARY_REPEAT_SLOW_MS);
    assert(b < a);
    assert(logic_library_repeat_interval_ms(LIBRARY_REPEAT_RAMP_MS) == LIBRARY_REPEAT_FAST_MS);
    assert(logic_library_repeat_interval_ms(10000) == LIBRARY_REPEAT_FAST_MS);
    TEST("library tabs L2/R2, L1/R1 paging and accelerating hold-repeat timing");
}

static void test_exit_confirm_does_not_relaunch_program(void) {
    Settings s;
    settings_defaults(&s);
    AppLogic logic;
    LogicEffects fx;
    logic_init(&logic, &s, 2, true);
    press(&logic, PAD_START, &fx);
    assert(logic.overlay == OVERLAY_CONFIRM_HOME);
    release(&logic, PAD_START, &fx);
    press(&logic, PAD_A, &fx);
    assert(has_effect(&fx, LOGIC_EFFECT_EXIT_GAME, 0, 0));
    assert(logic.overlay == OVERLAY_NONE);
    /* The same physical A press remains held while the library becomes
     * visible.  A repeated/continued button-down must be swallowed, not
     * treated as a new "run focused program" press. */
    logic_set_library(&logic, 2);
    press(&logic, PAD_A, &fx);
    assert(!has_effect_kind(&fx, LOGIC_EFFECT_LOAD_PROGRAM));
    assert(fx.count == 0);
    release(&logic, PAD_A, &fx);
    assert(fx.count == 0);
    press(&logic, PAD_A, &fx);
    assert(has_effect(&fx, LOGIC_EFFECT_LOAD_PROGRAM, 0, 0));
    /* The launch press also must not turn into a guest key-down if a
     * duplicate controller event arrives right after logic_set_running. */
    logic_set_running(&logic);
    press(&logic, PAD_A, &fx);
    assert(fx.count == 0);
    release(&logic, PAD_A, &fx);
    assert(fx.count == 0);
    press(&logic, PAD_A, &fx);
    assert(fx.count == 1 && fx.items[0].kind == LOGIC_EFFECT_MRP_EVENT);
    release(&logic, PAD_A, &fx);
    TEST("exit confirmation / launch press cannot relaunch via held or duplicate A");
}

static void test_library_x_actions_per_tab(void) {
    Settings s;
    settings_defaults(&s);
    AppLogic logic;
    LogicEffects fx;
    logic_init(&logic, &s, 3, false);

    /* All: X still requests a refresh. */
    assert(logic.library_tab == LIBRARY_TAB_ALL);
    press(&logic, PAD_X, &fx);
    assert(fx.count == 1 && has_effect(&fx, LOGIC_EFFECT_REFRESH_PROGRAMS, 0, 0));
    release(&logic, PAD_X, &fx);

    /* Favorites: X immediately asks the host to remove the selected favorite. */
    logic.library_tab = LIBRARY_TAB_FAVORITES;
    press(&logic, PAD_X, &fx);
    assert(fx.count == 1 && has_effect(&fx, LOGIC_EFFECT_SET_FAVORITE, 0, 0));
    assert(logic.overlay == OVERLAY_NONE);
    release(&logic, PAD_X, &fx);

    /* History: X opens the confirmation without clearing yet. */
    logic.library_tab = LIBRARY_TAB_HISTORY;
    press(&logic, PAD_X, &fx);
    assert(logic.overlay == OVERLAY_CONFIRM_CLEAR_HISTORY && fx.count == 0);
    release(&logic, PAD_X, &fx);
    /* B cancels. */
    tap(&logic, PAD_B, &fx);
    assert(logic.overlay == OVERLAY_NONE && fx.count == 0);
    /* A confirms and emits the clear-history action. */
    tap(&logic, PAD_X, &fx);
    assert(logic.overlay == OVERLAY_CONFIRM_CLEAR_HISTORY);
    press(&logic, PAD_A, &fx);
    assert(logic.overlay == OVERLAY_NONE);
    assert(fx.count == 1 && has_effect(&fx, LOGIC_EFFECT_CLEAR_HISTORY, 0, 0));
    release(&logic, PAD_A, &fx);

    /* While an MRP is running X is still mapped to MRP key 0. */
    logic_set_running(&logic);
    press(&logic, PAD_X, &fx);
    assert(fx.count == 1 && fx.items[0].kind == LOGIC_EFFECT_MRP_EVENT && fx.items[0].value == 0);
    release(&logic, PAD_X, &fx);
    TEST("library X: refresh on All, unfavorite on Favorites, confirm clear on History");
}

static void text_edit_press_char(TextEdit *edit, char wanted) {
    for (int row = 0; row < TEXT_EDIT_ROWS - 1; ++row) {
        for (int col = 0; col < TEXT_EDIT_COLS; ++col) {
            char found = 0;
            if (text_edit_char_at(edit, row, col, &found) && found == wanted) {
                edit->row = row;
                edit->col = col;
                (void)text_edit_activate(edit);
                return;
            }
        }
    }
    assert(!"requested key not present on current keyboard page");
}

static void test_text_edit_and_chinese_pinyin(void) {
    int count = 0;
    const uint16_t *zhong = pinyin_candidates("zhong", &count);
    assert(zhong && count > 10 && zhong[0] == 0x4e2d);
    const uint16_t *guo = pinyin_candidates("guo", &count);
    assert(guo && count > 5 && guo[0] == 0x56fd);
    assert(pinyin_candidates("notapinyin", &count) == NULL && count == 0);
    assert(pinyin_candidates("lv", &count) && count > 5);

    const uint32_t initial[] = {0x4f60, 0x597d}; /* 你好 */
    TextEdit edit;
    text_edit_init(&edit, TEXT_EDIT_ANY, 5, initial, 2);
    assert(edit.chinese && edit.length == 2 && edit.candidate_index == 0);
    const char *letters = "zhong";
    for (const char *p = letters; *p; ++p) text_edit_press_char(&edit, *p);
    assert(strcmp(edit.composition, "zhong") == 0);
    assert(text_edit_candidates(&edit, &zhong) > 10);
    text_edit_cycle_candidate(&edit, 1);
    assert(edit.candidate_index == 1 && zhong[1] == 0x79cd);
    assert(text_edit_commit_candidate(&edit, edit.candidate_index));
    assert(edit.composition_length == 0 && edit.length == 3 && edit.text[2] == 0x79cd);
    for (const char *p = "guo"; *p; ++p) text_edit_press_char(&edit, *p);
    assert(text_edit_submit(&edit) && edit.length == 4 && edit.text[3] == 0x56fd);

    /* Backspace removes composition first, then committed characters. */
    text_edit_press_char(&edit, 'n');
    text_edit_press_char(&edit, 'i');
    assert(strcmp(edit.composition, "ni") == 0);
    text_edit_backspace(&edit);
    assert(strcmp(edit.composition, "n") == 0 && edit.length == 4);
    text_edit_backspace(&edit);
    assert(edit.composition_length == 0 && edit.length == 4);
    /* An incomplete/invalid syllable never submits or inserts garbage. */
    text_edit_press_char(&edit, 'q');
    text_edit_press_char(&edit, 'q');
    assert(text_edit_candidates(&edit, &zhong) == 0);
    assert(!text_edit_submit(&edit) && !text_edit_commit_candidate(&edit, 0));
    text_edit_backspace(&edit); text_edit_backspace(&edit);
    assert(text_edit_submit(&edit));

    /* Y switches to direct Latin input; Shift applies once; symbols layer. */
    text_edit_toggle_language(&edit);
    assert(!edit.chinese);
    edit.shift = true;
    char cell = 0;
    assert(text_edit_char_at(&edit, 1, 0, &cell) && cell == 'Q');
    text_edit_press_char(&edit, 'Q');
    assert(edit.length == 5 && edit.text[4] == 'Q' && !edit.shift);
    text_edit_backspace(&edit);
    edit.row = TEXT_EDIT_ROWS - 1; edit.col = 1;
    (void)text_edit_activate(&edit); /* symbols action, column 2 */
    edit.col = 2;
    (void)text_edit_activate(&edit);
    assert(edit.symbols);
    assert(text_edit_char_at(&edit, 1, 0, &cell) && cell == '!');
    edit.row = 1; edit.col = 0;
    (void)text_edit_activate(&edit);
    assert(edit.length == 5 && edit.text[4] == '!');

    /* Desktop/SDL text input can insert committed UTF-8 directly, including
     * Chinese from an OS IME; it obeys the UCS-2 field limit and type rules. */
    TextEdit external;
    text_edit_init(&external, TEXT_EDIT_ANY, 8, NULL, 0);
    text_edit_toggle_language(&external);
    assert(text_edit_external_utf8(&external, "中文 ok") == 5);
    char utf8[64];
    assert(text_edit_to_utf8(&external, utf8, sizeof(utf8), false) > 0);
    assert(strcmp(utf8, "中文 ok") == 0);
    TextEdit numeric;
    text_edit_init(&numeric, TEXT_EDIT_NUMERIC, 3, NULL, 0);
    assert(!numeric.chinese);
    assert(text_edit_external_utf8(&numeric, "a12x3") == 3 && numeric.length == 3);
    uint8_t wire[32];
    size_t bytes = text_edit_encode_ucs2be(external.text, external.length, wire, sizeof(wire));
    assert(bytes == 12 && wire[0] == 0x4e && wire[1] == 0x2d && wire[2] == 0x65 && wire[3] == 0x87);
    uint32_t decoded[8];
    assert(text_edit_decode_ucs2be(wire, bytes, decoded, 8) == 5 && decoded[0] == 0x4e2d);
    TextEdit password;
    text_edit_init(&password, TEXT_EDIT_PASSWORD, 10, NULL, 0);
    assert(!password.chinese);
    text_edit_external_utf8(&password, "Abc123");
    assert(text_edit_to_utf8(&password, utf8, sizeof(utf8), true) > 0);
    assert(strcmp(utf8, "••••••") == 0);
    TEST("text editor: controller keyboard, pinyin candidates, UTF-8/IME and UCS-2BE");
}

static void test_program_data_tracking_and_delete_cleanup(void) {
    char root[512], save[512], path[1024];
    snprintf(root, sizeof(root), "build/tests/pd-root-%lu-%lu",
             (unsigned long)time(NULL), (unsigned long)clock());
    snprintf(save, sizeof(save), "build/tests/pd-save-%lu-%lu",
             (unsigned long)time(NULL), (unsigned long)clock());
    assert(TEST_MKDIR(root) == 0);
    assert(TEST_MKDIR(save) == 0);
    snprintf(path, sizeof(path), "%s/game.mrp", root);
    test_write_file(path, "game");
    snprintf(path, sizeof(path), "%s/system", root);
    assert(TEST_MKDIR(path) == 0);
    snprintf(path, sizeof(path), "%s/system/res.bin", root);
    test_write_file(path, "resource");
    snprintf(path, sizeof(path), "%s/user.txt", root);
    test_write_file(path, "user");

    /* Run 1: the MRP creates a folder and two files. */
    program_data_begin(root, save, "game.mrp");
    snprintf(path, sizeof(path), "%s/savedir", root);
    assert(TEST_MKDIR(path) == 0);
    snprintf(path, sizeof(path), "%s/savedir/record.dat", root);
    test_write_file(path, "record one");
    snprintf(path, sizeof(path), "%s/score.dat", root);
    test_write_file(path, "score one");
    program_data_commit();
    /* They stay exactly where the MRP wrote them, so records survive exit. */
    snprintf(path, sizeof(path), "%s/savedir/record.dat", root);
    assert(test_file_exists(path));
    snprintf(path, sizeof(path), "%s/score.dat", root);
    assert(test_file_exists(path));

    /* Run 2: previously created data is baseline, a new file is added. */
    program_data_begin(root, save, "game.mrp");
    snprintf(path, sizeof(path), "%s/savedir/second.dat", root);
    test_write_file(path, "record two");
    program_data_commit();
    snprintf(path, sizeof(path), "%s/savedir/record.dat", root);
    assert(test_file_exists(path));
    snprintf(path, sizeof(path), "%s/savedir/second.dat", root);
    assert(test_file_exists(path));

    /* Deleting the game removes its own created files/folder, not the game,
     * bundled resource or unrelated user file. */
    program_data_delete_for(root, save, "game.mrp");
    snprintf(path, sizeof(path), "%s/savedir/record.dat", root);
    assert(!test_file_exists(path));
    snprintf(path, sizeof(path), "%s/savedir", root);
    struct stat st;
    assert(stat(path, &st) != 0);
    snprintf(path, sizeof(path), "%s/score.dat", root);
    assert(!test_file_exists(path));
    snprintf(path, sizeof(path), "%s/game.mrp", root);
    assert(test_file_exists(path));
    snprintf(path, sizeof(path), "%s/system/res.bin", root);
    assert(test_file_exists(path));
    snprintf(path, sizeof(path), "%s/user.txt", root);
    assert(test_file_exists(path));
    program_data_cancel();

    /* Cleanup the test tree. */
    snprintf(path, sizeof(path), "%s/game.mrp", root); remove(path);
    snprintf(path, sizeof(path), "%s/user.txt", root); remove(path);
    snprintf(path, sizeof(path), "%s/system/res.bin", root); remove(path);
    snprintf(path, sizeof(path), "%s/system", root); TEST_RMDIR(path);
    TEST_RMDIR(root);
    snprintf(path, sizeof(path), "%s/program_data", save); TEST_RMDIR(path);
    TEST_RMDIR(save);
    TEST("MRP-created dirs/files persist after exit and are deleted with the game");
}

int main(void) {
    printf("EasyMrp core tests\n");
    test_defaults_and_metadata();
    test_default_mapping();
    test_every_default_target_emits_the_right_mrp_code();
    test_viewport_geometry();
    test_mrp_resolution_detection();
    test_cfunction_screen_patch();
    test_settings_roundtrip();
    test_select_is_unconditional();
    test_start_home_prompt_and_cancel();
    test_remapping_only_affects_the_mrp_program();
    test_reference_counts_and_input_swallowing();
    test_simultaneous_and_last_pressed_direction();
    test_held_key_restored_for_single_key_guest();
    test_no_synthesized_diagonal_buttons();
    test_analog_sticks_do_not_synthesize_diagonal_keys();
    test_frame_rate_setting_and_period();
    test_program_refresh_favorites_sort_delete_menu();
    test_menu_flows_and_library();
    test_gizlet_swap_ab();
    test_sdl_to_gizlet_ab_baseline();
    test_program_data_tracking_and_delete_cleanup();
    test_mrp_metadata_gbk();
    test_library_tabs_paging_and_repeat_timing();
    test_exit_confirm_does_not_relaunch_program();
    test_library_x_actions_per_tab();
    test_text_edit_and_chinese_pinyin();
    printf("PASS %d tests\n", tests_run);
    return 0;
}
