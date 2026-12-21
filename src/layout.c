#include "layout.h"

#include <math.h>
#include <string.h>

static int clamp_int(int value, int low, int high) {
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

MrpViewport layout_viewport_ex(int screen_width, int screen_height,
                               int source_width, int source_height,
                               const Settings *settings) {
    MrpViewport view;
    memset(&view, 0, sizeof(view));
    if (screen_width < 1) screen_width = 1;
    if (screen_height < 1) screen_height = 1;
    if (source_width < 1) source_width = 1;
    if (source_height < 1) source_height = 1;
    Settings fallback;
    if (!settings) {
        settings_defaults(&fallback);
        settings = &fallback;
    }

    int orientation = settings_valid_orientation(settings->orientation) ? settings->orientation : DISPLAY_ORIENTATION_0;
    int mode = settings_valid_mode(settings->mode) ? settings->mode : DISPLAY_MODE_AUTO;
    int position = settings_valid_position(settings->position) ? settings->position : DISPLAY_POSITION_CENTER;
    bool sideways = orientation == DISPLAY_ORIENTATION_90 || orientation == DISPLAY_ORIENTATION_270;

    int natural_w = sideways ? source_height : source_width;
    int natural_h = sideways ? source_width : source_height;
    int out_w = natural_w;
    int out_h = natural_h;
    view.requested_integer = 0;
    view.actual_integer = 0;

    switch (mode) {
        case DISPLAY_MODE_AUTO: {
            double scale = fmin((double)screen_width / natural_w, (double)screen_height / natural_h);
            out_w = (int)fmax(1.0, floor(natural_w * scale + 0.5));
            out_h = (int)fmax(1.0, floor(natural_h * scale + 0.5));
            if (out_w > screen_width) out_w = screen_width;
            if (out_h > screen_height) out_h = screen_height;
            break;
        }
        case DISPLAY_MODE_NATIVE:
            out_w = natural_w;
            out_h = natural_h;
            view.fills_screen = out_w >= screen_width && out_h >= screen_height;
            break;
        case DISPLAY_MODE_STRETCH:
            out_w = screen_width;
            out_h = screen_height;
            view.fills_screen = true;
            break;
        case DISPLAY_MODE_INTEGER_2X:
        case DISPLAY_MODE_INTEGER_3X:
        case DISPLAY_MODE_INTEGER_4X:
        case DISPLAY_MODE_INTEGER_5X:
        case DISPLAY_MODE_INTEGER_6X: {
            int requested = mode - DISPLAY_MODE_INTEGER_2X + 2;
            int fit = screen_width / natural_w;
            int vertical_fit = screen_height / natural_h;
            if (vertical_fit < fit) fit = vertical_fit;
            fit = clamp_int(fit, 1, 64);
            int actual = requested < fit ? requested : fit;
            view.requested_integer = requested;
            view.actual_integer = actual;
            view.clipped_integer = actual < requested;
            out_w = natural_w * actual;
            out_h = natural_h * actual;
            break;
        }
        default:
            out_w = natural_w;
            out_h = natural_h;
            break;
    }

    /* Modes that cannot fit (a screen smaller than the native MRP resolution
     * or exotic tiny windows for integer scaling) are contained instead of
     * overflowing off-screen. */
    if (out_w > screen_width || out_h > screen_height) {
        double scale = fmin((double)screen_width / out_w, (double)screen_height / out_h);
        out_w = clamp_int((int)floor(out_w * scale + 0.5), 1, screen_width);
        out_h = clamp_int((int)floor(out_h * scale + 0.5), 1, screen_height);
    }

    int x = (screen_width - out_w) / 2;
    int y;
    if (position == DISPLAY_POSITION_TOP) y = 0;
    else if (position == DISPLAY_POSITION_BOTTOM) y = screen_height - out_h;
    else y = (screen_height - out_h) / 2;

    int pre_w = sideways ? out_h : out_w;
    int pre_h = sideways ? out_w : out_h;
    view.x = (float)x;
    view.y = (float)y;
    view.width = (float)out_w;
    view.height = (float)out_h;
    view.rotated_width = out_w;
    view.rotated_height = out_h;
    view.center_x = x + out_w * 0.5f;
    view.center_y = y + out_h * 0.5f;
    view.dst_w = (float)pre_w;
    view.dst_h = (float)pre_h;
    view.dst_x = view.center_x - pre_w * 0.5f;
    view.dst_y = view.center_y - pre_h * 0.5f;
    view.angle = orientation == DISPLAY_ORIENTATION_90 ? 90 : orientation == DISPLAY_ORIENTATION_180 ? 180 : orientation == DISPLAY_ORIENTATION_270 ? 270 : 0;
    view.fills_screen = view.fills_screen || (out_w == screen_width && out_h == screen_height);
    return view;
}

MrpViewport layout_viewport(int screen_width, int screen_height, const Settings *settings) {
    return layout_viewport_ex(screen_width, screen_height, 240, 320, settings);
}
