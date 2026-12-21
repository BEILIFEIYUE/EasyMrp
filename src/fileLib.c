#include "./header/fileLib.h"
#include "./header/utils.h"

#include <string.h>
#include <dirent.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdlib.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <unistd.h>
#endif

// mrc_open需要返回0表示失败
static struct rb_root filef_map = RB_ROOT;
static uint32_t filef_count = 0;

// mrc_findStart需要返回-1表示失败
static struct rb_root dirf_map = RB_ROOT;
static uint32_t dirf_count = 0;

/* The Mythroad guest addresses its data as "mythroad/<name>".  EasyMrp runs
 * with CWD set to the selected MRP directory, so the guest path is reduced to
 * a relative path inside that directory.  This single function is also the
 * MRP filesystem sandbox: every path that reaches the host file system from
 * guest code must pass through it.  Absolute paths, drive paths and any
 * ".." component that would leave CWD are rejected.  Allowed paths are
 * lexically normalised, and existing symlink components are refused so a
 * link inside the directory cannot redirect a program outside it.  The only
 * file outside the directory read by the host is cfunction.ext, loaded
 * directly by vmrp.c, never through this guest bridge. */
static const char *mr_vfs_map(const char *path, char *scratch, size_t scratch_size) {
    if (!path || !*path || scratch_size < 2) return NULL;
#ifdef _WIN32
    if (path[0] == '/' || path[0] == '\\' || (path[0] && path[1] == ':')) return NULL;
#else
    const char *cursor = path;
    if (path[0] == '/') {
        /* Allow an absolute path only when it points inside the configured
         * directory itself; everything else is outside the sandbox. */
        char root[1024];
        if (!getcwd(root, sizeof(root))) return NULL;
        size_t n = strlen(root);
        while (n > 1 && root[n - 1] == '/') root[--n] = '\0';
        size_t root_len = strlen(root);
        if (strncmp(path, root, root_len) != 0) return NULL;
        if (path[root_len] != '/' && path[root_len] != '\0') return NULL;
        cursor = path + root_len;
        while (*cursor == '/' || *cursor == '\\') ++cursor;
    } else if (strcmp(path, "mythroad") == 0) {
        cursor = path + strlen(path);
    } else if (strncmp(path, "mythroad/", 9) == 0 || strncmp(path, "mythroad\\", 9) == 0) {
        cursor = path + 9;
        while (*cursor == '/' || *cursor == '\\') ++cursor;
    }
#endif
#ifdef _WIN32
    const char *cursor = path;
    if (strcmp(path, "mythroad") == 0) {
        cursor = path + strlen(path);
    } else if (strncmp(path, "mythroad/", 9) == 0 || strncmp(path, "mythroad\\", 9) == 0) {
        cursor = path + 9;
        while (*cursor == '/' || *cursor == '\\') ++cursor;
    }
#endif
    size_t used = 0;
    const char *p = cursor;
    while (*p) {
        while (*p == '/' || *p == '\\') ++p;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != '/' && *p != '\\') ++p;
        size_t part_len = (size_t)(p - start);
        if (part_len == 1 && start[0] == '.') continue;
        if (part_len == 2 && start[0] == '.' && start[1] == '.') {
            if (used == 0) return NULL; /* would escape the configured directory */
            while (used > 0 && scratch[used - 1] != '/') --used;
            if (used > 0) --used; /* remove the separating slash too */
            scratch[used] = '\0';
            continue;
        }
        if (part_len > scratch_size - 1 - used - (used ? 1 : 0)) return NULL;
        if (used) scratch[used++] = '/';
        memcpy(scratch + used, start, part_len);
        used += part_len;
    }
    if (used == 0) {
        snprintf(scratch, scratch_size, ".");
        return scratch;
    }
    scratch[used] = '\0';
#ifndef _WIN32
    /* Refuse an existing symlink in any path component.  A missing final
     * component is fine (create/save operations); a missing parent simply
     * makes the underlying call fail. */
    char probe[1024];
    size_t probe_len = 0;
    for (size_t i = 0; i <= used; ++i) {
        if (i == used || scratch[i] == '/') {
            if (probe_len > 0) {
                probe[probe_len] = '\0';
                struct stat link_info;
                if (lstat(probe, &link_info) != 0) break;
                if (S_ISLNK(link_info.st_mode)) return NULL;
            }
            if (i == used) break;
        }
        if (probe_len + 1 >= sizeof(probe)) return NULL;
        probe[probe_len++] = scratch[i];
    }
#endif
    return scratch;
}

int32_t my_open(const char *filename, uint32_t mode) {
    int f;
    int new_mode = 0;
    char mapped[1024];
    const char *real_path = mr_vfs_map(filename, mapped, sizeof(mapped));
    if (!real_path) return 0;

    if (mode & MR_FILE_RDONLY) new_mode = O_RDONLY;
    if (mode & MR_FILE_WRONLY) new_mode = O_WRONLY;
    if (mode & MR_FILE_RDWR) new_mode = O_RDWR;
    if (mode & MR_FILE_CREATE) new_mode |= O_CREAT;
#ifdef _WIN32
    new_mode |= O_BINARY;
#endif

    f = open((char *)real_path, new_mode, S_IRWXU | S_IRWXG | S_IRWXO);
    if (f == -1) {
        return 0;
    }

    filef_count++;
    uIntMap *obj = malloc(sizeof(uIntMap));
    obj->key = filef_count;
    obj->data = (void *)f;
    uIntMap_insert(&filef_map, obj);
    return filef_count;
}

int32_t my_close(int32_t f) {
    uIntMap *obj = uIntMap_delete(&filef_map, f);
    if (obj == NULL) {
        return MR_FAILED;
    }
    if (f == filef_count) {
        filef_count--;
    }
    int fh = (int)obj->data;
    free(obj);
    if (close(fh) != 0) {
        return MR_FAILED;
    }
    return MR_SUCCESS;
}

int32_t my_seek(int32_t f, int32_t pos, int method) {
    uIntMap *obj = uIntMap_search(&filef_map, f);
    if (obj == NULL) {
        return MR_FAILED;
    }
    off_t ret = lseek((int)obj->data, (off_t)pos, method);
    if (ret == -1) {
        return MR_FAILED;
    }
    return MR_SUCCESS;
}

int32_t my_read(int32_t f, void *p, uint32_t l) {
    uIntMap *obj = uIntMap_search(&filef_map, f);
    if (obj == NULL) {
        return MR_FAILED;
    }
    int32_t readnum = read((int)obj->data, p, (size_t)l);
    if (readnum == -1) {
        return MR_FAILED;
    }
    return readnum;
}

int32_t my_write(int32_t f, void *p, uint32_t l) {
    uIntMap *obj = uIntMap_search(&filef_map, f);
    if (obj == NULL) {
        return MR_FAILED;
    }
    int32_t writenum = write((int)obj->data, p, (size_t)l);
    if (writenum == -1) {
        return MR_FAILED;
    }
    return writenum;
}

int32_t my_rename(const char *oldname, const char *newname) {
    char old_mapped[1024], new_mapped[1024];
    const char *old_real = mr_vfs_map(oldname, old_mapped, sizeof(old_mapped));
    const char *new_real = mr_vfs_map(newname, new_mapped, sizeof(new_mapped));
    if (!old_real || !new_real) return MR_FAILED;
    int ret = rename(old_real, new_real);
    if (ret != 0) {
        return MR_FAILED;
    }
    return MR_SUCCESS;
}

int32_t my_remove(const char *filename) {
    char mapped[1024];
    const char *real_path = mr_vfs_map(filename, mapped, sizeof(mapped));
    if (!real_path) return MR_FAILED;
    int ret = remove(real_path);
    if (ret != 0) {
        return MR_FAILED;
    }
    return MR_SUCCESS;
}

int32_t my_getLen(const char *filename) {
    struct stat s1;
    char mapped[1024];
    const char *real_path = mr_vfs_map(filename, mapped, sizeof(mapped));
    if (!real_path) return -1;
    int ret = stat(real_path, &s1);
    if (ret != 0)
        return -1;
    return s1.st_size;
}

int32_t my_mkDir(const char *name) {
    int ret;
    char mapped[1024];
    const char *real_path = mr_vfs_map(name, mapped, sizeof(mapped));
    if (!real_path) return MR_FAILED;
    if (access(real_path, F_OK) == 0) {  //检测是否已存在
        goto ok;
    }
#ifdef _WIN32
    ret = mkdir(real_path);
#else
    ret = mkdir(real_path, S_IRWXU | S_IRWXG | S_IRWXO);
#endif
    if (ret != 0) {
        return MR_FAILED;
    }
ok:
    return MR_SUCCESS;
}

int32_t my_rmDir(const char *name) {
    char mapped[1024];
    const char *real_path = mr_vfs_map(name, mapped, sizeof(mapped));
    if (!real_path) return MR_FAILED;
    int ret = rmdir(real_path);
    if (ret != 0) {
        return MR_FAILED;
    }
    return MR_SUCCESS;
}

int32_t my_info(const char *filename) {
    struct stat s1;
    char mapped[1024];
    const char *real_path = mr_vfs_map(filename, mapped, sizeof(mapped));
    if (!real_path) return MR_IS_INVALID;
    int ret = stat(real_path, &s1);

    if (ret != 0) {
        return MR_IS_INVALID;
    }
    if (s1.st_mode & S_IFDIR) {
        return MR_IS_DIR;
    } else if (s1.st_mode & S_IFREG) {
        return MR_IS_FILE;
    }
    return MR_IS_INVALID;
}

int32_t my_opendir(const char *name) {
    char mapped[1024];
    const char *real_path = mr_vfs_map(name, mapped, sizeof(mapped));
    if (!real_path) return MR_FAILED;
    DIR *pDir = opendir(real_path);
    if (pDir != NULL) {
        dirf_count++;
        uIntMap *obj = malloc(sizeof(uIntMap));
        obj->key = dirf_count;
        obj->data = (void *)pDir;
        uIntMap_insert(&dirf_map, obj);
        return dirf_count;
    }
    return MR_FAILED;
}

char *my_readdir(int32_t f) {
    uIntMap *obj = uIntMap_search(&dirf_map, f);
    if (obj == NULL) {
        return NULL;
    }
    struct dirent *pDt = readdir((DIR *)obj->data); // 手册说返回的内存可能是静态分配的，不要尝试free()
    if (pDt != NULL) {
        return pDt->d_name;
    }
    return NULL;
}

int32_t my_closedir(int32_t f) {
    uIntMap *obj = uIntMap_delete(&dirf_map, f);
    if (obj == NULL) {
        return MR_FAILED;
    }
    if (f == dirf_count) {
        dirf_count--;
    }
    DIR *pDir = (DIR *)obj->data;
    free(obj);
    if (closedir(pDir) != 0) {
        return MR_FAILED;
    }
    return MR_SUCCESS;
}

void writeFile(const char *filename, void *data, uint32 length) {
    int fh = my_open(filename, MR_FILE_CREATE | MR_FILE_RDWR);
    int32_t wLen = 0;
    char *ptr = (char *)data;
    do {
        ptr += wLen;
        wLen = my_write(fh, ptr, length < 1000 ? length : 1000);
        if (wLen == MR_FAILED) {
            break;
        }
        length -= wLen;
    } while (length > 0);
    my_close(fh);
}

char *readFile(const char *filename) {
    int32_t len = my_getLen(filename);
    if (len < 0) return NULL;
    char *p = malloc(len);
    if (p == NULL) {
        return NULL;
    }
    int32_t fh = my_open(filename, MR_FILE_RDONLY);
    if (fh) {
        int32_t rLen = 0;
        char *ptr = p;
        do {
            ptr += rLen;
            rLen = my_read(fh, ptr, len);
            if (rLen == MR_FAILED) {
                free(p);
                return NULL;
            }
            len -= rLen;
        } while (len > 0);
        my_close(fh);
        return p;
    }
    return NULL;
}
