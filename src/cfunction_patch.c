#include "cfunction_patch.h"

#include <stdint.h>
#include <string.h>

static bool patch_size(unsigned int value) {
    return value >= 64u && value <= 1020u && (value % 4u) == 0u;
}

bool cfunction_patch_screen_info(unsigned char *buffer, size_t length,
                                 unsigned int width, unsigned int height) {
    if (!buffer) return false;
    if (!patch_size(width) || !patch_size(height)) return false;
    if (width == 240u && height == 320u) return true;
    /* ARM32 code of the bundled vmrp cfunction.ext, mr_getScreenInfo():
     *   cmp r0,#0 ; beq null ; mov r1,#240 ; str r1,[r0]
     *   mov r1,#320 ; str r1,[r0,#4] ; mov r1,#16 ; str r1,[r0,#8]
     *   ... return 0
     * Only the two immediate MOV instructions are replaced. */
    static const unsigned char signature[] = {
        0x00, 0x00, 0x50, 0xe3, 0x05, 0x00, 0x00, 0x0a,
        0xf0, 0x10, 0xa0, 0xe3, 0x00, 0x10, 0x80, 0xe5,
        0x50, 0x1f, 0xa0, 0xe3, 0x04, 0x10, 0x80, 0xe5,
        0x10, 0x10, 0xa0, 0xe3, 0x08, 0x10, 0x80, 0xe5,
        0x00, 0x00, 0xa0, 0xe3, 0x1e, 0xff, 0x2f, 0xe1,
    };
    for (size_t i = 0; i + sizeof(signature) <= length; ++i) {
        if (memcmp(buffer + i, signature, sizeof(signature)) != 0) continue;
        /* ARM MOV r1,#imm8 ROR (rotate*2).  rotate=15 (ROR30) encodes any
         * multiple of four <= 1020 as imm8=value/4: ROR30(v/4)=v. */
        uint32_t width_instruction = 0xE3A01F00u | (uint32_t)(width >> 2);
        uint32_t height_instruction = 0xE3A01F00u | (uint32_t)(height >> 2);
        memcpy(buffer + i + 8, &width_instruction, sizeof(width_instruction));
        memcpy(buffer + i + 16, &height_instruction, sizeof(height_instruction));
        return true;
    }
    return false;
}
