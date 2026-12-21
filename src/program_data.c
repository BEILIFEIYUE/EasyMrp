#include "program_data.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define PD_MKDIR(path) _mkdir(path)
#define PD_RMDIR(path) _rmdir(path)
#else
#include <unistd.h>
#define PD_MKDIR(path) mkdir((path), 0777)
#define PD_RMDIR(path) rmdir(path)
#endif

#define PD_PATH_MAX 2048

typedef struct ProgramDataEntry {
    char *rel;
    bool dir;
    long long size;
    long long mtime;
} ProgramDataEntry;

typedef struct ProgramDataList {
    ProgramDataEntry *items;
    int count;
    int capacity;
} ProgramDataList;

static ProgramDataList g_before;
static ProgramDataList g_tracked;
static bool g_active;
static char g_root[PD_PATH_MAX];
static char g_manifest[PD_PATH_MAX];

static void pd_list_clear(ProgramDataList *list) {
    if (!list) return;
    for (int i = 0; i < list->count; ++i) free(list->items[i].rel);
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static int pd_list_find(const ProgramDataList *list, const char *rel) {
    for (int i = 0; i < list->count; ++i) {
        if (strcmp(list->items[i].rel, rel) == 0) return i;
    }
    return -1;
}

static bool pd_list_add(ProgramDataList *list, const char *rel, bool dir,
                        long long size, long long mtime) {
    if (pd_list_find(list, rel) >= 0) return true;
    if (list->count == list->capacity) {
        int next = list->capacity ? list->capacity * 2 : 64;
        ProgramDataEntry *grown = (ProgramDataEntry *)realloc(
            list->items, (size_t)next * sizeof(*grown));
        if (!grown) return false;
        list->items = grown;
        list->capacity = next;
    }
    char *copy = (char *)malloc(strlen(rel) + 1);
    if (!copy) return false;
    strcpy(copy, rel);
    ProgramDataEntry *entry = &list->items[list->count++];
    entry->rel = copy;
    entry->dir = dir;
    entry->size = size;
    entry->mtime = mtime;
    return true;
}

static long long pd_mtime(const struct stat *st) {
#ifdef _WIN32
    return (long long)st->st_mtime;
#else
    return (long long)st->st_mtim.tv_sec * 1000000000LL + (long long)st->st_mtim.tv_nsec;
#endif
}

static bool pd_make_dirs(const char *path) {
    char tmp[PD_PATH_MAX];
    if (!path || !*path || strlen(path) >= sizeof(tmp)) return false;
    strcpy(tmp, path);
    size_t len = strlen(tmp);
    while (len > 1 && (tmp[len - 1] == '/' || tmp[len - 1] == '\\')) tmp[--len] = '\0';
    for (char *p = tmp + 1; *p; ++p) {
        if (*p != '/' && *p != '\\') continue;
        char slash = *p;
        *p = '\0';
#ifdef _WIN32
        if (!(strlen(tmp) == 2 && tmp[1] == ':')) PD_MKDIR(tmp);
#else
        PD_MKDIR(tmp);
#endif
        *p = slash;
    }
    PD_MKDIR(tmp);
    struct stat st;
    return stat(tmp, &st) == 0 && S_ISDIR(st.st_mode);
}

static void pd_scan(const char *root, const char *prefix, ProgramDataList *out) {
    char dirpath[PD_PATH_MAX];
    if (prefix && *prefix) snprintf(dirpath, sizeof(dirpath), "%s/%s", root, prefix);
    else snprintf(dirpath, sizeof(dirpath), "%s", root);
    DIR *dir = opendir(dirpath);
    if (!dir) return;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        char rel[PD_PATH_MAX];
        if (prefix && *prefix)
            snprintf(rel, sizeof(rel), "%s/%s", prefix, entry->d_name);
        else
            snprintf(rel, sizeof(rel), "%s", entry->d_name);
        if (strcmp(rel, ".easymrp_launch.mrp") == 0) continue;
        char full[PD_PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", root, rel);
        struct stat st;
#ifdef _WIN32
        if (stat(full, &st) != 0) continue;
#else
        if (lstat(full, &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue;
#endif
        if (S_ISDIR(st.st_mode)) {
            pd_list_add(out, rel, true, 0, pd_mtime(&st));
            pd_scan(root, rel, out);
        } else if (S_ISREG(st.st_mode)) {
            pd_list_add(out, rel, false, (long long)st.st_size, pd_mtime(&st));
        }
    }
    closedir(dir);
}

static unsigned long long pd_hash_parts(const char *a, const char *b) {
    unsigned long long hash = 1469598103934665603ULL;
    const char *parts[3] = {a ? a : "", "\n", b ? b : ""};
    for (int k = 0; k < 3; ++k) {
        for (const unsigned char *p = (const unsigned char *)parts[k]; *p; ++p) {
            hash ^= (unsigned long long)*p;
            hash *= 1099511628211ULL;
        }
    }
    return hash;
}

static void pd_manifest_path(const char *save_dir, const char *root,
                             const char *rel, char *out, size_t out_size) {
    unsigned long long hash = pd_hash_parts(root, rel);
    snprintf(out, out_size, "%s/program_data/%016llx.list", save_dir, hash);
}

static void pd_load_manifest(ProgramDataList *out) {
    FILE *file = fopen(g_manifest, "rb");
    if (!file) return;
    char line[PD_PATH_MAX];
    while (fgets(line, sizeof(line), file)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        if (len < 3 || (line[0] != 'F' && line[0] != 'D') || line[1] != '\t') continue;
        pd_list_add(out, line + 2, line[0] == 'D', 0, 0);
    }
    fclose(file);
}

static bool pd_write_manifest(const ProgramDataList *tracked) {
    char directory[PD_PATH_MAX];
    snprintf(directory, sizeof(directory), "%s", g_manifest);
    char *slash = strrchr(directory, '/');
    if (!slash) return false;
    *slash = '\0';
    if (!pd_make_dirs(directory)) return false;
    if (tracked->count == 0) {
        remove(g_manifest);
        return true;
    }
    char tmp[PD_PATH_MAX];
    if (strlen(g_manifest) + 5 >= sizeof(tmp)) return false;
    snprintf(tmp, sizeof(tmp), "%s.tmp", g_manifest);
    FILE *file = fopen(tmp, "wb");
    if (!file) return false;
    bool ok = true;
    for (int i = 0; i < tracked->count; ++i) {
        if (fprintf(file, "%c\t%s\n", tracked->items[i].dir ? 'D' : 'F',
                    tracked->items[i].rel) < 0) {
            ok = false;
            break;
        }
    }
    if (fclose(file) != 0) ok = false;
    if (!ok) {
        remove(tmp);
        return false;
    }
#ifdef _WIN32
    remove(g_manifest);
#endif
    if (rename(tmp, g_manifest) != 0) {
        remove(tmp);
        return false;
    }
    return true;
}

void program_data_cancel(void) {
    pd_list_clear(&g_before);
    pd_list_clear(&g_tracked);
    g_active = false;
    g_root[0] = '\0';
    g_manifest[0] = '\0';
}

void program_data_begin(const char *data_root, const char *save_dir,
                        const char *program_rel_path) {
    program_data_cancel();
    if (!data_root || !*data_root || !save_dir || !*save_dir ||
        !program_rel_path || !*program_rel_path) return;
    snprintf(g_root, sizeof(g_root), "%s", data_root);
    size_t n = strlen(g_root);
    while (n > 1 && (g_root[n - 1] == '/' || g_root[n - 1] == '\\')) g_root[--n] = '\0';
    pd_manifest_path(save_dir, g_root, program_rel_path, g_manifest, sizeof(g_manifest));
    pd_load_manifest(&g_tracked);
    pd_scan(g_root, NULL, &g_before);
    g_active = true;
}

void program_data_commit(void) {
    if (!g_active) return;
    ProgramDataList after = {0};
    pd_scan(g_root, NULL, &after);
    if (after.count == 0 && g_before.count > 0) {
        /* Scanning failed; leave the previous manifest untouched. */
        pd_list_clear(&after);
        program_data_cancel();
        return;
    }
    for (int i = 0; i < after.count; ++i) {
        ProgramDataEntry *entry = &after.items[i];
        if (pd_list_find(&g_before, entry->rel) < 0) {
            pd_list_add(&g_tracked, entry->rel, entry->dir, 0, 0);
        }
    }
    for (int i = 0; i < g_tracked.count;) {
        int found = pd_list_find(&after, g_tracked.items[i].rel);
        if (found < 0 || after.items[found].dir != g_tracked.items[i].dir) {
            free(g_tracked.items[i].rel);
            g_tracked.items[i] = g_tracked.items[--g_tracked.count];
        } else {
            ++i;
        }
    }
    pd_write_manifest(&g_tracked);
    pd_list_clear(&after);
    program_data_cancel();
}

bool program_data_delete_for(const char *data_root, const char *save_dir,
                             const char *program_rel_path) {
    if (!data_root || !*data_root || !save_dir || !*save_dir ||
        !program_rel_path || !*program_rel_path) return false;
    char root[PD_PATH_MAX];
    snprintf(root, sizeof(root), "%s", data_root);
    size_t n = strlen(root);
    while (n > 1 && (root[n - 1] == '/' || root[n - 1] == '\\')) root[--n] = '\0';
    char manifest[PD_PATH_MAX];
    pd_manifest_path(save_dir, root, program_rel_path, manifest, sizeof(manifest));
    char old_manifest[PD_PATH_MAX];
    snprintf(old_manifest, sizeof(old_manifest), "%s", g_manifest);
    snprintf(g_manifest, sizeof(g_manifest), "%s", manifest);
    ProgramDataList tracked = {0};
    pd_load_manifest(&tracked);
    bool ok = true;
    for (int i = 0; i < tracked.count; ++i) {
        if (tracked.items[i].dir) continue;
        char full[PD_PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", root, tracked.items[i].rel);
        if (remove(full) != 0) ok = false;
    }
    bool progress = true;
    while (progress) {
        progress = false;
        for (int i = 0; i < tracked.count; ++i) {
            if (!tracked.items[i].dir || tracked.items[i].rel[0] == '\0') continue;
            char full[PD_PATH_MAX];
            snprintf(full, sizeof(full), "%s/%s", root, tracked.items[i].rel);
            if (PD_RMDIR(full) == 0) {
                tracked.items[i].dir = false; /* deleted: do not retry */
                progress = true;
            }
        }
    }
    if (remove(manifest) != 0) {
        FILE *probe = fopen(manifest, "rb");
        if (probe) {
            fclose(probe);
            ok = false;
        }
    }
    char parent[PD_PATH_MAX];
    snprintf(parent, sizeof(parent), "%s", manifest);
    char *slash = strrchr(parent, '/');
    if (slash) {
        *slash = '\0';
        PD_RMDIR(parent);
    }
    snprintf(g_manifest, sizeof(g_manifest), "%s", old_manifest);
    pd_list_clear(&tracked);
    return ok;
}
