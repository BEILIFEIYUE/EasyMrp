#ifndef EASYMRP_CFUNCTION_PATCH_H
#define EASYMRP_CFUNCTION_PATCH_H

#include <stdbool.h>
#include <stddef.h>

/* Patch the private in-memory cfunction.ext copy so its mr_getScreenInfo()
 * reports the selected physical MRP size.  The on-disk extension stays
 * untouched.  Supported sizes are multiples of four from 64 to 1020; the
 * default 240x320 needs no patch.  Returns false if the expected instruction
 * sequence cannot be found in the supplied image. */
bool cfunction_patch_screen_info(unsigned char *buffer, size_t length,
                                 unsigned int width, unsigned int height);

#endif
