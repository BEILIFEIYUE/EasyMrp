#ifndef EASYMRP_LAYOUT_H
#define EASYMRP_LAYOUT_H

#include "settings.h"

/* Geometry for placing an MRP framebuffer of a given source size on a screen
 * of any size. Coordinates are output pixels. The texture is rotated around
 * its centre with SDL_RenderCopyEx, so dst_* is the pre-rotation rectangle
 * and the rotated bounds are x/y/width/height. */
typedef struct MrpViewport {
    float dst_x;
    float dst_y;
    float dst_w;
    float dst_h;
    float center_x;
    float center_y;
    float x;
    float y;
    float width;
    float height;
    int angle;
    int rotated_width;
    int rotated_height;
    int requested_integer;
    int actual_integer;
    bool clipped_integer;
    bool fills_screen;
} MrpViewport;

MrpViewport layout_viewport(int screen_width, int screen_height, const Settings *settings);
MrpViewport layout_viewport_ex(int screen_width, int screen_height,
                               int source_width, int source_height,
                               const Settings *settings);

#endif
