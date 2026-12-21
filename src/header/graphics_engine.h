#ifndef EASYMRP_GRAPHICS_ENGINE_H
#define EASYMRP_GRAPHICS_ENGINE_H

/* Rust MRP graphics driver (rust/core/src/graphics.rs).  The C UI keeps its
 * own SDL controls/overlays; MRP frames, pacing and present are Rust-owned. */
void easy_graphics_configure(int active, unsigned int fps);
void easy_graphics_set_resolution(unsigned int width, unsigned int height);
void easy_graphics_clear(void);
void easy_graphics_open_dispatch_window(void);
void easy_graphics_close_dispatch_window(void);
void easy_graphics_draw_bitmap(const unsigned short *bmp);
int easy_graphics_present_mrp(void *renderer, void *texture,
                              int dx, int dy, int dw, int dh,
                              double angle, int cx, int cy);

#endif
