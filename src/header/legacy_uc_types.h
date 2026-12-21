#ifndef EASYMRP_LEGACY_UC_TYPES_H
#define EASYMRP_LEGACY_UC_TYPES_H

/* The bridge still uses the legacy uc_* function-like macros and register
 * names from the former Unicorn backend.  These are only opaque type/enum
 * names mapped to our own ArmRuntime; no Unicorn headers or runtime library
 * are required or bundled. */

#include <stdint.h>

typedef struct ArmRuntime uc_engine;

typedef enum {
    UC_ARM_REG_R0 = 0,
    UC_ARM_REG_R1,
    UC_ARM_REG_R2,
    UC_ARM_REG_R3,
    UC_ARM_REG_R4,
    UC_ARM_REG_R5,
    UC_ARM_REG_R6,
    UC_ARM_REG_R7,
    UC_ARM_REG_R8,
    UC_ARM_REG_R9,
    UC_ARM_REG_R10,
    UC_ARM_REG_R11,
    UC_ARM_REG_R12,
    UC_ARM_REG_SP,
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_CPSR,
    UC_ARM_REG_FPSCR,
} uc_arm_reg;

typedef enum {
    UC_ERR_OK = 0,
} uc_err;

typedef enum {
    UC_MEM_READ = 16,
    UC_MEM_WRITE,
    UC_MEM_FETCH,
    UC_MEM_READ_UNMAPPED,
    UC_MEM_WRITE_UNMAPPED,
    UC_MEM_FETCH_UNMAPPED,
    UC_MEM_WRITE_PROT,
    UC_MEM_READ_PROT,
    UC_MEM_FETCH_PROT,
    UC_MEM_READ_AFTER,
} uc_mem_type;

#endif
