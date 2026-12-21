#include "./header/vmrp.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>

#include "./header/bridge.h"
#include "./header/fileLib.h"
#include "./header/memory.h"
#include "./header/utils.h"
#include "./header/arm_runtime.h"
#include "./header/guest_memory.h"
#include "cfunction_patch.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

uint8_t *mrpMemPtr;  // 模拟器的全部内存
static GuestMemory guestMemory;
static ArmRuntime *runtime = NULL;
jmp_buf g_vmrp_error_jmp;
int g_vmrp_error_jmp_armed = 0;
volatile int g_mrp_exit_requested = 0;
char g_vmrp_last_error[160] = "";
static unsigned int g_screen_width = SCREEN_WIDTH;
static unsigned int g_screen_height = SCREEN_HEIGHT;

void vmrp_set_screen_size(unsigned int width, unsigned int height) {
    if (width >= 64u && width <= 1020u && (width % 4u) == 0u &&
        height >= 64u && height <= 1020u && (height % 4u) == 0u) {
        g_screen_width = width;
        g_screen_height = height;
    } else {
        g_screen_width = SCREEN_WIDTH;
        g_screen_height = SCREEN_HEIGHT;
    }
}

static void vmrp_set_error(const char *message) {
    snprintf(g_vmrp_last_error, sizeof(g_vmrp_last_error), "%s", message ? message : "");
}

void vmrp_raise_fatal(void) {
    if (g_vmrp_error_jmp_armed) {
        g_vmrp_error_jmp_armed = 0;
        longjmp(g_vmrp_error_jmp, 1);
    }
    exit(1);
}

int freeVmrp(void) {
    if (runtime) arm_runtime_destroy(runtime);
    runtime = NULL;
    guest_memory_destroy(&guestMemory);
    mrpMemPtr = NULL;
    return 0;
}

ArmRuntime *initVmrp(void) {
    if (!guest_memory_init(&guestMemory, START_ADDRESS, TOTAL_MEMORY)) {
        fprintf(stderr, "Failed to allocate guest memory\n");
        return NULL;
    }
    mrpMemPtr = guestMemory.main.host;
#ifdef VMRP_ENABLE_NATIVE_ARM
    ArmRuntime *new_runtime = arm_runtime_create_native(&guestMemory);
#else
    ArmRuntime *new_runtime = arm_runtime_create_dynarmic(&guestMemory);
#endif
    if (!new_runtime) {
        fprintf(stderr, "Failed to create requested ARM runtime\n");
        guest_memory_destroy(&guestMemory);
        mrpMemPtr = NULL;
        return NULL;
    }
    initMemoryManager(MEMORY_MANAGER_ADDRESS, MEMORY_MANAGER_SIZE);

    int err = bridge_init(new_runtime);
    if (err) {
        fprintf(stderr, "Failed bridge_init(): %d\n", err);
        goto end;
    }
    // 设置栈
    uint32_t value = STACK_ADDRESS + STACK_SIZE;  // 满递减
    arm_runtime_reg_write(new_runtime, ARM_RUNTIME_SP, value);

    return new_runtime;
end:
    arm_runtime_destroy(new_runtime);
    guest_memory_destroy(&guestMemory);
    mrpMemPtr = NULL;
    return NULL;
}

#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE
int32_t c_event(int32_t code, int32_t p1, int32_t p2) {
    if (runtime) {
        return bridge_dsm_mr_event(runtime, code, p1, p2);
    }
    return MR_FAILED;
}
#endif

int32_t event(int32_t code, int32_t p1, int32_t p2) {
    if (runtime) {
        return bridge_dsm_mr_event(runtime, code, p1, p2);
    }
    return MR_FAILED;
}

int32_t timer() {
    if (runtime) {
        return bridge_dsm_mr_timer(runtime);
    }
    return MR_FAILED;
}

int32_t loadCode() {
    const char *filename = getenv("EASYMRP_EXT_PATH");
    if (!filename || !*filename) filename = "cfunction.ext";
    /* cfunction.ext is host application data, not guest file-system input:
     * read it directly so the guest bridge can confine every MRP file access
     * to the configured directory. */
    FILE *file = fopen(filename, "rb");
    if (!file) return MR_FAILED;
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); return MR_FAILED; }
    long len = ftell(file);
    if (len <= 0 || fseek(file, 0, SEEK_SET) != 0) { fclose(file); return MR_FAILED; }
    char *buf = (char *)malloc((size_t)len);
    if (buf == NULL) {
        fclose(file);
        return MR_FAILED;
    }
    if (fread(buf, 1, (size_t)len, file) != (size_t)len) {
        free(buf);
        fclose(file);
        return MR_FAILED;
    }
    fclose(file);
    if (!cfunction_patch_screen_info((unsigned char *)buf, (size_t)len,
                                     g_screen_width, g_screen_height)) {
        free(buf);
        vmrp_set_error("无法为当前 MRP 分辨率准备运行时");
        return MR_FAILED;
    }
    if (!arm_runtime_mem_write(runtime, CODE_ADDRESS, buf, (size_t)len)) {
        free(buf);
        return MR_FAILED;
    }
    free(buf);
    return MR_SUCCESS;
}

int startVmrp(const char *mrpFile, const char *extName, const char *entry) {
    g_mrp_exit_requested = 0;
    vmrp_set_error("");
    runtime = initVmrp();
    if (runtime == NULL) {
        vmrp_set_error("内存/CPU 初始化失败");
        goto fail;
    }

    if (loadCode() == MR_FAILED) {
        vmrp_set_error("cfunction.ext 加载失败");
        goto fail;
    }
    if (bridge_ext_init(runtime) != UC_ERR_OK) {
        vmrp_set_error("Mythroad 扩展初始化失败");
        goto fail;
    }

    {
        int32_t dsm_ret = bridge_dsm_init(runtime);
        if (dsm_ret != MR_SUCCESS) {
            vmrp_set_error("Mythroad DSM 初始化失败");
            goto fail;
        }
        uint32_t ret = bridge_dsm_mr_start_dsm(runtime, (char *)mrpFile, (char *)extName, (char *)entry);
        if (ret != MR_SUCCESS) {
            char detail[80];
            snprintf(detail, sizeof(detail), "MRP 载入失败 (0x%X)", (unsigned)ret);
            vmrp_set_error(detail);
            goto fail;
        }
    }

    return MR_SUCCESS;
fail:
    if (!g_vmrp_last_error[0]) vmrp_set_error("MRP 载入或初始化失败");
    freeVmrp();
    return MR_FAILED;
}
