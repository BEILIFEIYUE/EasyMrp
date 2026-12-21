#include "./header/utils.h"

#include <sys/time.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "./header/fileLib.h"
#include "./header/memory.h"
#include "./header/vmrp.h"

/*
将字符串看成是split分隔的数组，多个连续的split会看成一个，返回的内存需要free
"dump,,,a.bin,0x2b3e16,,0xff"
*/
char *getSplitStr(char *str, char split, int n) {
    char *start = str;
    char *end, *ret, *mem;
    int count = 0;

    if (!start) return NULL;
    if (n == 0) goto retResult;
    while (*start) {
        if (*start != split) {
            start++;
            continue;
        }
        count++;
        while (*start && (*start == split)) start++;
        if (count == n) {
            goto retResult;
        }
    }
    return NULL;
retResult:
    end = start;
    while (*end && (*end != split)) end++;
    ret = malloc(end - start + 1);
    mem = ret;
    while (start < end) {
        *mem = *start;
        mem++;
        start++;
    }
    *mem = '\0';
    return ret;
}

int wstrlen(char *txt) {
    int i = 0;
    if (txt) {
        while (txt[i] || txt[i + 1]) i += 2;
    }
    return i;
}

uint32_t copyWstrToMrp(char *str) {
    if (!str) return 0;
    int len = wstrlen(str) + 2;
    void *p = my_mallocExt(len);
    memcpy(p, str, len);
    return toMrpMemAddr(p);
}

uint32_t copyStrToMrp(char *str) {
    if (!str) return 0;
    uint32_t len = strlen(str) + 1;
    void *p = my_mallocExt(len);
    memcpy(p, str, len);
    return toMrpMemAddr(p);
}

int64_t get_uptime_ms(void) {
#ifdef _WIN32
    return (int64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + (ts.tv_nsec / 1000000);
#endif
}

int64_t get_time_ms(void) {
    struct timeval tv;
    if (-1 == gettimeofday(&tv, NULL)) {
        return -1;
    }
    return (int64_t)tv.tv_sec * 1000 + (tv.tv_usec / 1000);
}

int32_t getDatetime(mr_datetime *datetime) {
    if (!datetime)
        return MR_FAILED;

    time_t now;
    struct tm *t;

    time(&now);
    t = localtime(&now);

    datetime->year = t->tm_year + 1900;
    datetime->month = t->tm_mon + 1;
    datetime->day = t->tm_mday;
    datetime->hour = t->tm_hour;
    datetime->minute = t->tm_min;
    datetime->second = t->tm_sec;

    return MR_SUCCESS;
}

//////////////////////////////////////////////////////////////////////////////

uIntMap *uIntMap_search(struct rb_root *root, uint32_t key) {
    struct rb_node *n = root->rb_node;
    uIntMap *obj;
    int cmp;

    while (n) {
        obj = rb_entry(n, uIntMap, node);

        cmp = key - obj->key;
        if (cmp < 0) {
            n = n->rb_left;
        } else if (cmp > 0) {
            n = n->rb_right;
        } else {
            return obj;
        }
    }
    return NULL;
}

int uIntMap_insert(struct rb_root *root, uIntMap *obj) {
    struct rb_node **p = &(root->rb_node);
    struct rb_node *parent = NULL;
    uIntMap *cur;
    int cmp;

    while (*p) {
        parent = *p;
        cur = rb_entry(parent, uIntMap, node);
        cmp = obj->key - cur->key;
        if (cmp < 0) {
            p = &(*p)->rb_left;
        } else if (cmp > 0) {
            p = &(*p)->rb_right;
        } else {
            return -1;
        }
    }
    rb_link_node(&obj->node, parent, p);
    rb_insert_color(&obj->node, root);
    return 0;
}

uIntMap *uIntMap_delete(struct rb_root *root, uint32_t key) {
    uIntMap *obj = uIntMap_search(root, key);
    if (!obj) {
        return NULL;
    }
    rb_erase(&obj->node, root);
    return obj;
}
