#include "../src/resource_pack.h"
#include "../src/resource_manifest.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static int check_file(const char *root, const char *name, uint32_t size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", root, name);
    struct stat st;
    if (stat(path, &st) != 0 || (uint32_t)st.st_size != size) {
        fprintf(stderr, "FAIL missing/size %s\n", path);
        return 0;
    }
    return 1;
}

static int files_identical(const char *root, const char *a, const char *b) {
    char left[1024], right[1024];
    snprintf(left, sizeof(left), "%s/%s", root, a);
    snprintf(right, sizeof(right), "%s/%s", root, b);
    FILE *fa = fopen(left, "rb"), *fb = fopen(right, "rb");
    if (!fa || !fb) {
        if (fa) fclose(fa);
        if (fb) fclose(fb);
        return 0;
    }
    unsigned char ba[4096], bb[4096];
    int same = 1;
    while (same) {
        size_t na = fread(ba, 1, sizeof(ba), fa);
        size_t nb = fread(bb, 1, sizeof(bb), fb);
        if (na != nb || memcmp(ba, bb, na) != 0) same = 0;
        if (na < sizeof(ba)) break;
    }
    if (ferror(fa) || ferror(fb)) same = 0;
    fclose(fa);
    fclose(fb);
    return same;
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s mythroad.zip empty-data-dir\n", argv[0]);
        return 2;
    }
    const char *zip = argv[1], *root = argv[2];
    ResourcePackStatus status;
    memset(&status, 0, sizeof(status));

    if (!resource_pack_prepare(zip, root, &status) || !status.extracted ||
        status.verified_files != RESOURCE_MANIFEST_COUNT) {
        fprintf(stderr, "FAIL first extraction: %s (%d/%d)\n", status.detail, status.verified_files, status.total_files);
        return 1;
    }
    for (int i = 0; i < RESOURCE_MANIFEST_COUNT; ++i) {
        if (!check_file(root, RESOURCE_MANIFEST[i].path, RESOURCE_MANIFEST[i].size)) return 1;
    }
    if (!files_identical(root, "system/fonts16.bin", "system/gb16.bin")) {
        fprintf(stderr, "FAIL deduplicated font alias content differs\n");
        return 1;
    }
    int alias_count = 0;
    for (int i = 0; i < RESOURCE_MANIFEST_COUNT; ++i)
        if (RESOURCE_MANIFEST[i].alias_of) ++alias_count;
    if (alias_count != 5) {
        fprintf(stderr, "FAIL expected 5 deduplicated aliases, got %d\n", alias_count);
        return 1;
    }
    char nested_alias[1024];
    snprintf(nested_alias, sizeof(nested_alias), "%s/mythroad", root);
    struct stat alias_stat;
    if (stat(nested_alias, &alias_stat) == 0) {
        fprintf(stderr, "FAIL recursive/nested mythroad entry exists at %s\n", nested_alias);
        return 1;
    }
    printf("ok first run extracts all %d resources\n", status.verified_files);
    printf("ok no recursive mythroad entry or alias is created\n");

    memset(&status, 0, sizeof(status));
    if (!resource_pack_prepare(zip, root, &status) || status.extracted ||
        status.verified_files != RESOURCE_MANIFEST_COUNT) {
        fprintf(stderr, "FAIL no-op second run: extracted=%d %s\n", status.extracted, status.detail);
        return 1;
    }
    printf("ok complete resources are not extracted again\n");

    char absent_dsm[1024];
    snprintf(absent_dsm, sizeof(absent_dsm), "%s/dsm_gm.mrp", root);
    if (stat(absent_dsm, &alias_stat) == 0) {
        fprintf(stderr, "FAIL dsm_gm.mrp must not be extracted from base resources\n");
        return 1;
    }
    for (int i = 0; i < RESOURCE_MANIFEST_COUNT; ++i) {
        if (strcmp(RESOURCE_MANIFEST[i].path, "dsm_gm.mrp") == 0) {
            fprintf(stderr, "FAIL dsm_gm.mrp must not be in the resource manifest\n");
            return 1;
        }
    }
    printf("ok dsm_gm.mrp is not bundled in the base resource pack\n");

    char repair_path[1024];
    snprintf(repair_path, sizeof(repair_path), "%s/plugins/advbar.mrp", root);
    FILE *file = fopen(repair_path, "r+b");
    if (!file) return 1;
    fputc(0, file);
    fputc(0, file);
    fclose(file);
    memset(&status, 0, sizeof(status));
    if (!resource_pack_prepare(zip, root, &status) || !status.extracted ||
        status.verified_files != RESOURCE_MANIFEST_COUNT) {
        fprintf(stderr, "FAIL corrupted file repair: %s\n", status.detail);
        return 1;
    }
    printf("ok corrupted plugin resource triggers full overwrite/extract\n");

    char font_path[1024];
    snprintf(font_path, sizeof(font_path), "%s/system/gb12.uc2", root);
    remove(font_path);
    memset(&status, 0, sizeof(status));
    if (!resource_pack_prepare(zip, root, &status) || !status.extracted ||
        status.verified_files != RESOURCE_MANIFEST_COUNT || !check_file(root, "system/gb12.uc2", 1179630)) {
        fprintf(stderr, "FAIL missing file repair: %s\n", status.detail);
        return 1;
    }
    printf("ok missing font triggers automatic extraction\n");

    char alias_font[1024];
    snprintf(alias_font, sizeof(alias_font), "%s/system/gb16.bin", root);
    if (remove(alias_font) != 0) {
        fprintf(stderr, "FAIL could not remove deduplicated alias for repair test\n");
        return 1;
    }
    memset(&status, 0, sizeof(status));
    if (!resource_pack_prepare(zip, root, &status) || !status.extracted ||
        status.verified_files != RESOURCE_MANIFEST_COUNT ||
        !files_identical(root, "system/fonts16.bin", "system/gb16.bin")) {
        fprintf(stderr, "FAIL missing deduplicated alias repair: %s\n", status.detail);
        return 1;
    }
    printf("ok missing deduplicated font alias is restored from its primary payload\n");

    char user_path[1024];
    snprintf(user_path, sizeof(user_path), "%s/user_program.mrp", root);
    file = fopen(user_path, "wb");
    if (!file) return 1;
    fputs("user file must survive", file);
    fclose(file);
    remove(font_path);
    memset(&status, 0, sizeof(status));
    if (!resource_pack_prepare(zip, root, &status) || !check_file(root, "user_program.mrp", 22)) {
        fprintf(stderr, "FAIL user file was damaged\n");
        return 1;
    }
    printf("ok user-created .mrp files survive resource repair\n");
    return 0;
}
