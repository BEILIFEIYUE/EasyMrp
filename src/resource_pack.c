#include "resource_pack.h"
#include "resource_manifest.h"
#include "miniz.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define RP_MKDIR(path) _mkdir(path)
#define RP_UNLINK(path) _unlink(path)
#else
#include <unistd.h>
#define RP_MKDIR(path) mkdir((path), 0777)
#define RP_UNLINK(path) unlink(path)
#endif

static void rp_join(char *out, size_t out_size, const char *a, const char *b) {
    if (b && *b) snprintf(out, out_size, "%s/%s", a, b);
    else snprintf(out, out_size, "%s", a);
}

static bool rp_file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static bool rp_mkdir_recursive(const char *path) {
    char work[1024];
    snprintf(work, sizeof(work), "%s", path);
    size_t n = strlen(work);
    while (n > 1 && (work[n - 1] == '/' || work[n - 1] == '\\')) work[--n] = '\0';
    for (char *p = work + 1; *p; ++p) {
        if (*p == '/' || *p == '\\') {
            char saved = *p;
            *p = '\0';
            if (work[0] && !(strlen(work) == 2 && work[1] == ':')) {
                if (!rp_file_exists(work)) RP_MKDIR(work);
            }
            *p = saved;
        }
    }
    if (!rp_file_exists(work)) RP_MKDIR(work);
    return rp_file_exists(work);
}

static bool rp_ensure_parent(const char *file_path) {
    char parent[1024];
    snprintf(parent, sizeof(parent), "%s", file_path);
    char *slash = strrchr(parent, '/');
    if (!slash) slash = strrchr(parent, '\\');
    if (!slash) return true;
    *slash = '\0';
    return rp_mkdir_recursive(parent);
}

static bool rp_file_crc(const char *path, uint32_t expected_size, uint32_t expected_crc) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        (uint64_t)st.st_size != expected_size) return false;
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    unsigned char buffer[65536];
    mz_ulong crc = MZ_CRC32_INIT;
    uint64_t total = 0;
    while (true) {
        size_t got = fread(buffer, 1, sizeof(buffer), file);
        if (got) {
            crc = mz_crc32(crc, buffer, got);
            total += got;
        }
        if (got < sizeof(buffer)) break;
    }
    bool read_error = ferror(file) != 0;
    fclose(file);
    return !read_error && total == expected_size && (uint32_t)crc == expected_crc;
}

static bool rp_copy_payload(const char *source, const char *target) {
    FILE *src = fopen(source, "rb");
    if (!src) return false;
    FILE *dst = fopen(target, "wb");
    if (!dst) {
        fclose(src);
        return false;
    }
    unsigned char buffer[65536];
    bool ok = true;
    while (ok) {
        size_t got = fread(buffer, 1, sizeof(buffer), src);
        if (got && fwrite(buffer, 1, got, dst) != got) ok = false;
        if (got < sizeof(buffer)) {
            if (ferror(src)) ok = false;
            break;
        }
    }
    if (fclose(dst) != 0) ok = false;
    fclose(src);
    if (!ok) RP_UNLINK(target);
    return ok;
}

static int rp_verify(const char *data_root) {
    int verified = 0;
    for (int i = 0; i < RESOURCE_MANIFEST_COUNT; ++i) {
        char path[1024];
        rp_join(path, sizeof(path), data_root, RESOURCE_MANIFEST[i].path);
        if (rp_file_crc(path, RESOURCE_MANIFEST[i].size, RESOURCE_MANIFEST[i].crc)) verified++;
    }
    return verified;
}

static bool rp_extract(const char *zip_path, const char *data_root, char *detail, size_t detail_size) {
    mz_zip_archive archive;
    memset(&archive, 0, sizeof(archive));
    if (!mz_zip_reader_init_file(&archive, zip_path, 0)) {
        snprintf(detail, detail_size, "无法打开资源包 %s", zip_path);
        return false;
    }
    bool ok = true;
    for (int i = 0; i < RESOURCE_MANIFEST_COUNT && ok; ++i) {
        const ResourceManifestEntry *entry = &RESOURCE_MANIFEST[i];
        char target[1024];
        rp_join(target, sizeof(target), data_root, entry->path);
        if (entry->alias_of) {
            /* The archive stores byte-identical resources only once.  Put
             * every expected original filename back on disk: prefer a hard
             * link (no extra disk space), falling back to a private copy on
             * filesystems that do not support links.  The primary path is
             * ordered before its aliases and was verified above. */
            char source[1024];
            rp_join(source, sizeof(source), data_root, entry->alias_of);
            if (!rp_file_crc(source, entry->size, entry->crc)) {
                snprintf(detail, detail_size, "资源别名主文件损坏：%s", entry->alias_of);
                ok = false;
                break;
            }
            if (!rp_ensure_parent(target)) {
                snprintf(detail, detail_size, "无法创建资源目录：%s", target);
                ok = false;
                break;
            }
            RP_UNLINK(target);
            bool materialized = false;
#ifndef _WIN32
            materialized = link(source, target) == 0;
#endif
            if (!materialized) materialized = rp_copy_payload(source, target);
            if (!materialized || !rp_file_crc(target, entry->size, entry->crc)) {
                snprintf(detail, detail_size, "资源别名创建失败：%s", entry->path);
                ok = false;
                break;
            }
            continue;
        }
        int index = mz_zip_reader_locate_file(&archive, entry->path, NULL, 0);
        if (index < 0) {
            snprintf(detail, detail_size, "资源包缺少 %s", entry->path);
            ok = false;
            break;
        }
        mz_zip_archive_file_stat info;
        if (!mz_zip_reader_file_stat(&archive, (mz_uint)index, &info) ||
            info.m_uncomp_size != entry->size || info.m_crc32 != entry->crc) {
            snprintf(detail, detail_size, "资源包条目损坏：%s", entry->path);
            ok = false;
            break;
        }
        if (!rp_ensure_parent(target)) {
            snprintf(detail, detail_size, "无法创建资源目录：%s", target);
            ok = false;
            break;
        }
        RP_UNLINK(target);
        if (!mz_zip_reader_extract_to_file(&archive, (mz_uint)index, target, 0)) {
            snprintf(detail, detail_size, "解压失败：%s", entry->path);
            ok = false;
            break;
        }
        if (!rp_file_crc(target, entry->size, entry->crc)) {
            snprintf(detail, detail_size, "解压后校验失败：%s", entry->path);
            ok = false;
            break;
        }
    }
    mz_zip_reader_end(&archive);
    return ok;
}

/* v1.1.0 placed a "mythroad -> ." link inside its data root, which made
 * file browsers recurse forever.  The real directory must contain files,
 * never a link to itself.  Remove only that link if an older version left
 * one behind; unrelated directories and files are untouched. */
static void rp_remove_self_alias(const char *data_root) {
#ifndef _WIN32
    char alias[1024];
    rp_join(alias, sizeof(alias), data_root, "mythroad");
    struct stat st;
    if (lstat(alias, &st) == 0 && S_ISLNK(st.st_mode)) {
        unlink(alias);
    }
#else
    (void)data_root;
#endif
}

void resource_pack_migrate_legacy(const char *data_root) {
#ifndef _WIN32
    if (!data_root || strcmp(data_root, "/home/mythroad") != 0) return;
    /* Remove the recursive link in both the old capitalised directory and
     * the new lowercase one before considering a folder move. */
    rp_remove_self_alias("/home/Mythroad");
    rp_remove_self_alias("/home/mythroad");
    struct stat old_st, new_st;
    if (lstat("/home/Mythroad", &old_st) == 0 &&
        stat("/home/mythroad", &new_st) != 0 &&
        S_ISDIR(old_st.st_mode)) {
        (void)rename("/home/Mythroad", "/home/mythroad");
    }
#else
    (void)data_root;
#endif
}

bool resource_pack_prepare(const char *zip_path, const char *data_root, ResourcePackStatus *status) {
    ResourcePackStatus local;
    memset(&local, 0, sizeof(local));
    local.total_files = RESOURCE_MANIFEST_COUNT;
    if (!zip_path || !*zip_path || !data_root || !*data_root) {
        snprintf(local.detail, sizeof(local.detail), "资源包或数据目录为空");
        if (status) *status = local;
        return false;
    }
    if (!rp_mkdir_recursive(data_root)) {
        snprintf(local.detail, sizeof(local.detail), "无法创建目录 %s：%s", data_root, strerror(errno));
        if (status) *status = local;
        return false;
    }
    rp_remove_self_alias(data_root);
    local.verified_files = rp_verify(data_root);
    if (local.verified_files != RESOURCE_MANIFEST_COUNT) {
        if (!rp_extract(zip_path, data_root, local.detail, sizeof(local.detail))) {
            if (status) *status = local;
            return false;
        }
        local.extracted = true;
        local.verified_files = rp_verify(data_root);
        if (local.verified_files != RESOURCE_MANIFEST_COUNT) {
            if (!local.detail[0]) snprintf(local.detail, sizeof(local.detail), "资源解压后仍不完整");
            if (status) *status = local;
            return false;
        }
    }
    if (status) *status = local;
    return true;
}
