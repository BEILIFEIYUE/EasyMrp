/*
 * EasyMrp network bridge for Mythroad MRPs.
 *
 * The original file routed every socket call through blocking connect/send/
 * recv helpers and ran guest DNS callbacks from detached worker threads.  A
 * network-waiting MRP therefore either stalled the only emulator thread or
 * raced the ARM runtime.  This implementation keeps the guest on the main
 * thread:
 *   - all sockets are non-blocking; send/recv never wait, they return 0 when
 *     the socket is simply not ready yet;
 *   - connect() has a bounded deadline and getSocketState() polls it cheaply;
 *   - getaddrinfo runs on a detached worker, but the result is put on a
 *     generation-tagged queue and dispatched by network_poll() on the main
 *     thread; a worker never touches the ARM runtime directly;
 *   - network_poll() wakes the SDL main loop through a tiny host callback, so
 *     a callback does not have to wait for the next input or MRP timer tick.
 *   - close/stop bumps the generation, closes sockets and discards pending
 *     callbacks so a late worker cannot call into a destroyed VM.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/select.h>

#include "./header/network.h"
#include "./header/posix_sockets.h"

#ifndef MSG_DONTWAIT
#define MSG_DONTWAIT 0
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

enum {
    MR_SOCK_STREAM,
    MR_SOCK_DGRAM
};

enum {
    MR_IPPROTO_TCP,
    MR_IPPROTO_UDP
};

enum {
    MR_SOCKET_BLOCK,
    MR_SOCKET_NONBLOCK
};

#define NET_MAX_SOCKETS 32
#define NET_CONNECT_TIMEOUT_MS 2500u
#define NET_BLOCK_WAIT_MS 180u
#define NET_DNS_CACHE_SIZE 16
#define NET_DNS_POSITIVE_MS 60000u
#define NET_DNS_NEGATIVE_MS 5000u

typedef struct NetSocket {
    int used;
    int32_t handle;
    SOCKET_T fd;
    int32_t state;       /* public state, matches original cmwap pseudo state */
    int32_t realState;   /* actual socket state (differs while cmwap proxy is pending) */
    int connecting;
    uint64_t connect_deadline_ms;
    int cmwap_proxy;     /* connect(10.0.0.172) was used in cmwap mode */
    int cmwap_dns_started;
    uint32_t cmwap_dns_token;
    char cmwap_host[256];
    uint16_t cmwap_port;
} NetSocket;

static NetSocket g_sockets[NET_MAX_SOCKETS];
static int32_t g_next_handle = 1;
static int g_is_cmwap = 0;

/* ------------------------------ main-thread clock ----------------------- */

static uint64_t net_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static NetSocket *net_find_socket(int32_t handle) {
    if (handle <= 0) return NULL;
    for (int i = 0; i < NET_MAX_SOCKETS; ++i) {
        if (g_sockets[i].used && g_sockets[i].handle == handle) return &g_sockets[i];
    }
    return NULL;
}

static int net_set_nonblocking(SOCKET_T fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return -1;
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return -1;
    return 0;
}

/* -------------------------- async result queue -------------------------- */

typedef void (*NetWakeupCallback)(void);
static NetWakeupCallback g_wakeup = NULL;

void network_set_wakeup_callback(void (*wakeup)(void)) {
    g_wakeup = wakeup;
}

enum {
    NET_ASYNC_CALLBACK = 0,  /* call guest callback with p0 */
    NET_ASYNC_CMWAP_DNS = 1  /* update a socket waiting for its HTTP host DNS */
};

typedef struct NetAsync {
    struct NetAsync *next;
    uint32_t generation;
    int kind;
    ArmRuntime *runtime;
    uint32_t callback_addr;
    int32_t p0;
    uint32_t p1;
    int32_t socket_handle;
    uint32_t token;
    uint16_t port;
} NetAsync;

static pthread_mutex_t g_async_lock = PTHREAD_MUTEX_INITIALIZER;
static NetAsync *g_async_head = NULL;
static NetAsync *g_async_tail = NULL;
static uint32_t g_async_generation = 1;

static int net_enqueue(NetAsync *item) {
    int accepted = 0;
    pthread_mutex_lock(&g_async_lock);
    if (item->generation == g_async_generation) {
        item->next = NULL;
        if (g_async_tail) g_async_tail->next = item;
        else g_async_head = item;
        g_async_tail = item;
        accepted = 1;
    }
    pthread_mutex_unlock(&g_async_lock);
    if (accepted) {
        NetWakeupCallback wake = g_wakeup;
        if (wake) wake();
    }
    return accepted;
}

static void net_discard_pending_locked(void) {
    NetAsync *item = g_async_head;
    while (item) {
        NetAsync *next = item->next;
        free(item);
        item = next;
    }
    g_async_head = g_async_tail = NULL;
}

/* ------------------------------ DNS cache -------------------------------- */

typedef struct DnsCacheEntry {
    char name[200];
    int32_t ip;          /* MR_FAILED is a cached negative result */
    uint64_t expires_ms;
} DnsCacheEntry;

static DnsCacheEntry g_dns_cache[NET_DNS_CACHE_SIZE];
static int g_dns_cache_next = 0;
static pthread_mutex_t g_dns_cache_lock = PTHREAD_MUTEX_INITIALIZER;

static int dns_cache_lookup(const char *name, int32_t *ip) {
    int found = 0;
    uint64_t now = net_now_ms();
    pthread_mutex_lock(&g_dns_cache_lock);
    for (int i = 0; i < NET_DNS_CACHE_SIZE; ++i) {
        if (g_dns_cache[i].name[0] && g_dns_cache[i].expires_ms > now &&
            strcasecmp(g_dns_cache[i].name, name) == 0) {
            *ip = g_dns_cache[i].ip;
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_dns_cache_lock);
    return found;
}

static void dns_cache_store(const char *name, int32_t ip) {
    if (!name || strlen(name) >= sizeof(g_dns_cache[0].name)) return;
    uint64_t ttl = (ip == MR_FAILED) ? NET_DNS_NEGATIVE_MS : NET_DNS_POSITIVE_MS;
    pthread_mutex_lock(&g_dns_cache_lock);
    DnsCacheEntry *entry = &g_dns_cache[g_dns_cache_next];
    g_dns_cache_next = (g_dns_cache_next + 1) % NET_DNS_CACHE_SIZE;
    snprintf(entry->name, sizeof(entry->name), "%s", name);
    entry->ip = ip;
    entry->expires_ms = net_now_ms() + ttl;
    pthread_mutex_unlock(&g_dns_cache_lock);
}

static int32_t resolve_ipv4_host(const char *name) {
    int32_t cached = MR_FAILED;
    if (dns_cache_lookup(name, &cached)) return cached;

    struct in_addr literal;
    if (inet_pton(AF_INET, name, &literal) == 1) {
        return (int32_t)ntohl(literal.s_addr);
    }

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *result = NULL;
    int32_t ip = MR_FAILED;
    int error = getaddrinfo(name, NULL, &hints, &result);
    if (error != 0) {
        dns_cache_store(name, MR_FAILED);
        return MR_FAILED;
    }
    for (struct addrinfo *res = result; res; res = res->ai_next) {
        if (res->ai_family == AF_INET && res->ai_addr) {
            struct sockaddr_in *addr = (struct sockaddr_in *)res->ai_addr;
            ip = (int32_t)ntohl(addr->sin_addr.s_addr);
            break;
        }
    }
    if (result) freeaddrinfo(result);
    dns_cache_store(name, ip);
    return ip;
}

typedef struct DnsTask {
    char *name;
    uint32_t generation;
    int kind;
    ArmRuntime *runtime;
    uint32_t callback_addr;
    uint32_t user_data;
    int32_t socket_handle;
    uint32_t token;
    uint16_t port;
} DnsTask;

static void *dns_worker(void *arg) {
    DnsTask *task = (DnsTask *)arg;
    int32_t ip = resolve_ipv4_host(task->name);

    NetAsync *item = (NetAsync *)calloc(1, sizeof(*item));
    if (item) {
        item->generation = task->generation;
        item->kind = task->kind;
        item->runtime = task->runtime;
        item->callback_addr = task->callback_addr;
        item->p0 = ip;
        item->p1 = task->user_data;
        item->socket_handle = task->socket_handle;
        item->token = task->token;
        item->port = task->port;
        if (!net_enqueue(item)) free(item);
    }
    free(task->name);
    free(task);
    return NULL;
}

static void start_dns_task(const char *name, uint32_t generation, int kind,
                           ArmRuntime *runtime, uint32_t callback_addr,
                           uint32_t user_data, int32_t socket_handle,
                           uint32_t token, uint16_t port) {
    DnsTask *task = (DnsTask *)calloc(1, sizeof(*task));
    if (!task) {
        if (kind == NET_ASYNC_CALLBACK) {
            NetAsync *item = (NetAsync *)calloc(1, sizeof(*item));
            if (item) {
                item->generation = generation;
                item->kind = kind;
                item->runtime = runtime;
                item->callback_addr = callback_addr;
                item->p0 = MR_FAILED;
                item->p1 = user_data;
                if (!net_enqueue(item)) free(item);
            }
        }
        return;
    }
    size_t length = strlen(name);
    task->name = (char *)malloc(length + 1);
    if (!task->name) { free(task); return; }
    memcpy(task->name, name, length + 1);
    task->generation = generation;
    task->kind = kind;
    task->runtime = runtime;
    task->callback_addr = callback_addr;
    task->user_data = user_data;
    task->socket_handle = socket_handle;
    task->token = token;
    task->port = port;

    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&thread, &attr, dns_worker, task);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        task->name[length] = '\0';
        free(task->name);
        int32_t ip = MR_FAILED;
        if (kind == NET_ASYNC_CALLBACK) {
            NetAsync *item = (NetAsync *)calloc(1, sizeof(*item));
            if (item) {
                item->generation = generation;
                item->kind = kind;
                item->runtime = runtime;
                item->callback_addr = callback_addr;
                item->p0 = ip;
                item->p1 = user_data;
                if (!net_enqueue(item)) free(item);
            }
        } else if (kind == NET_ASYNC_CMWAP_DNS) {
            NetAsync *item = (NetAsync *)calloc(1, sizeof(*item));
            if (item) {
                item->generation = generation;
                item->kind = kind;
                item->p0 = ip;
                item->socket_handle = socket_handle;
                item->token = token;
                item->port = port;
                if (!net_enqueue(item)) free(item);
            }
        }
        free(task);
    }
}

/* -------------------------- async result delivery ----------------------- */

static void net_begin_connect(NetSocket *sock, int32_t ip, uint16_t port);

static void apply_cmwap_dns(NetAsync *item) {
    NetSocket *sock = net_find_socket(item->socket_handle);
    if (!sock || !sock->cmwap_proxy || sock->cmwap_dns_token != item->token) return;
    if (item->p0 == MR_FAILED) {
        sock->connecting = 0;
        sock->realState = MR_FAILED;
        sock->state = MR_SUCCESS; /* cmwap pseudo state, like the original bridge */
        return;
    }
    sock->state = MR_SUCCESS;
    sock->realState = MR_WAITING;
    net_begin_connect(sock, item->p0, item->port);
}

void network_poll(void) {
    for (;;) {
        NetAsync *list = NULL;
        pthread_mutex_lock(&g_async_lock);
        list = g_async_head;
        g_async_head = g_async_tail = NULL;
        pthread_mutex_unlock(&g_async_lock);
        if (!list) break;

        while (list) {
            NetAsync *item = list;
            list = item->next;
            if (item->generation == g_async_generation) {
                if (item->kind == NET_ASYNC_CMWAP_DNS) {
                    apply_cmwap_dns(item);
                } else if (item->runtime && item->callback_addr) {
                    bridge_dsm_network_cb(item->runtime, item->callback_addr,
                                          item->p0, item->p1);
                }
            }
            free(item);
        }
    }
}

/* --------------------------- non-blocking sockets ----------------------- */

static void net_begin_connect(NetSocket *sock, int32_t ip, uint16_t port) {
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl((uint32_t)ip);

    int ret = connect(sock->fd, (struct sockaddr *)&address, sizeof(address));
    if (ret == 0) {
        sock->connecting = 0;
        sock->realState = MR_SUCCESS;
        if (!sock->cmwap_proxy) sock->state = MR_SUCCESS;
        return;
    }
    if (errno == EINPROGRESS || errno == EWOULDBLOCK || errno == EINTR) {
        sock->connecting = 1;
        sock->realState = MR_WAITING;
        if (!sock->cmwap_proxy) sock->state = MR_WAITING;
        sock->connect_deadline_ms = net_now_ms() + NET_CONNECT_TIMEOUT_MS;
        return;
    }
    sock->connecting = 0;
    sock->realState = MR_FAILED;
    if (!sock->cmwap_proxy) sock->state = MR_FAILED;
}

static void net_update_connect_state(NetSocket *sock) {
    if (!sock || !sock->connecting) return;
    uint64_t now = net_now_ms();
    if (now >= sock->connect_deadline_ms) {
        sock->connecting = 0;
        sock->realState = MR_FAILED;
        if (!sock->cmwap_proxy) sock->state = MR_FAILED;
        return;
    }
    fd_set writable;
    FD_ZERO(&writable);
    FD_SET(sock->fd, &writable);
    struct timeval timeout;
    timeout.tv_sec = 0;
    timeout.tv_usec = 0;
    int ret = select(sock->fd + 1, NULL, &writable, NULL, &timeout);
    if (ret <= 0) return;
    int error = 0;
    socklen_t length = sizeof(error);
    if (getsockopt(sock->fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0) {
        error = errno;
    }
    sock->connecting = 0;
    if (error == 0) {
        sock->realState = MR_SUCCESS;
        if (!sock->cmwap_proxy) sock->state = MR_SUCCESS;
    } else {
        sock->realState = MR_FAILED;
        if (!sock->cmwap_proxy) sock->state = MR_FAILED;
    }
}

/* Parse the host:port from the request line used by the old cmwap wrapper. */
static int net_parse_cmwap_target(const char *buf, int len, char *host,
                                  size_t host_size, uint16_t *port) {
    if (!buf || !host || !port || len <= 0) return -1;
    char line[384];
    size_t used = 0;
    int limit = len < (int)(sizeof(line) - 1) ? len : (int)(sizeof(line) - 1);
    for (int i = 0; i < limit; ++i) {
        char ch = buf[i];
        if (ch == '\r' || ch == '\n' || ch == '\0') break;
        line[used++] = ch;
    }
    line[used] = '\0';
    char *mark = strstr(line, "://");
    if (!mark) return -1;
    char *p = mark + 3;
    char *end = p;
    while (*end && *end != ':' && *end != '/') ++end;
    size_t length = (size_t)(end - p);
    if (length == 0 || length >= host_size) return -1;
    memcpy(host, p, length);
    host[length] = '\0';
    *port = 80;
    if (*end == ':') {
        ++end;
        unsigned long value = 0;
        int digits = 0;
        while (*end >= '0' && *end <= '9' && digits < 5) {
            value = value * 10 + (unsigned long)(*end - '0');
            ++end;
            ++digits;
        }
        if (digits == 0 || value == 0 || value > 65535) return -1;
        *port = (uint16_t)value;
    }
    return 0;
}

static int32_t net_socket_state(NetSocket *sock) {
    if (!sock) return MR_FAILED;
    if (sock->connecting) net_update_connect_state(sock);
    return sock->state;
}

int32_t my_socket(int32_t type, int32_t protocol) {
    int socket_type = (type == MR_SOCK_STREAM) ? SOCK_STREAM : SOCK_DGRAM;
    int socket_protocol = (protocol == MR_IPPROTO_TCP) ? IPPROTO_TCP : IPPROTO_UDP;
    SOCKET_T fd = socket(AF_INET, socket_type, socket_protocol);
    if (fd == (SOCKET_T)-1) return MR_FAILED;
    if (net_set_nonblocking(fd) != 0) {
        close(fd);
        return MR_FAILED;
    }
    if (socket_type == SOCK_STREAM) {
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    }
    for (int i = 0; i < NET_MAX_SOCKETS; ++i) {
        if (g_sockets[i].used) continue;
        NetSocket *sock = &g_sockets[i];
        memset(sock, 0, sizeof(*sock));
        sock->used = 1;
        sock->handle = g_next_handle++;
        if (g_next_handle <= 0) g_next_handle = 1;
        sock->fd = fd;
        sock->state = MR_WAITING;
        sock->realState = MR_WAITING;
        return sock->handle;
    }
    close(fd);
    return MR_FAILED;
}

int32_t my_closeSocket(int32_t handle) {
    NetSocket *sock = net_find_socket(handle);
    if (!sock) return MR_FAILED;
    SOCKET_T fd = sock->fd;
    memset(sock, 0, sizeof(*sock));
    sock->fd = (SOCKET_T)-1;
    if (fd != (SOCKET_T)-1) {
        shutdown(fd, SHUT_RDWR);
        close(fd);
    }
    return MR_SUCCESS;
}

int32_t my_closeNetwork(void) {
    pthread_mutex_lock(&g_async_lock);
    ++g_async_generation;
    if (g_async_generation == 0) g_async_generation = 1;
    net_discard_pending_locked();
    pthread_mutex_unlock(&g_async_lock);
    for (int i = 0; i < NET_MAX_SOCKETS; ++i) {
        NetSocket *sock = &g_sockets[i];
        if (!sock->used) continue;
        if (sock->fd != (SOCKET_T)-1) {
            shutdown(sock->fd, SHUT_RDWR);
            close(sock->fd);
        }
        memset(sock, 0, sizeof(*sock));
        sock->fd = (SOCKET_T)-1;
    }
    g_is_cmwap = 0;
    return MR_SUCCESS;
}

int32_t my_connect(int32_t handle, int32_t ip, uint16_t port, int32_t type) {
    NetSocket *sock = net_find_socket(handle);
    if (!sock) return MR_FAILED;

    if (g_is_cmwap && (uint32_t)ip == 0x0A0000ACu) {
        /* Carrier WAP gateway 10.0.0.172.  Keep the historic pseudo-success:
         * the real host is taken from the first HTTP request line in send(). */
        sock->cmwap_proxy = 1;
        sock->cmwap_dns_started = 0;
        sock->cmwap_dns_token = 0;
        sock->connecting = 0;
        sock->state = MR_SUCCESS;
        sock->realState = MR_WAITING;
        return MR_SUCCESS;
    }

    sock->cmwap_proxy = 0;
    net_begin_connect(sock, ip, port);

    if (type == MR_SOCKET_NONBLOCK) {
        return (sock->state == MR_FAILED) ? MR_FAILED : MR_WAITING;
    }
    if (sock->state == MR_SUCCESS || sock->state == MR_FAILED) {
        return sock->state;
    }
    /* A "blocking" connect is still bounded and never waits indefinitely.
     * The deadline above is several seconds; this short inline wait only
     * catches fast connections without hurting the main loop. */
    uint64_t until = net_now_ms() + NET_BLOCK_WAIT_MS;
    while (sock->connecting && net_now_ms() < until) {
        net_update_connect_state(sock);
        if (!sock->connecting) break;
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 5000;
        fd_set writable;
        FD_ZERO(&writable);
        FD_SET(sock->fd, &writable);
        select(sock->fd + 1, NULL, &writable, NULL, &tv);
    }
    if (sock->state == MR_SUCCESS || sock->state == MR_FAILED) return sock->state;
    return MR_WAITING;
}

int32_t my_getSocketState(int32_t handle) {
    return net_socket_state(net_find_socket(handle));
}

int32_t my_sendto(int32_t handle, const char *buf, int len, int32_t ip, uint16_t port) {
    NetSocket *sock = net_find_socket(handle);
    if (!sock || !buf || len < 0) return MR_FAILED;
    struct sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = htonl((uint32_t)ip);
    ssize_t ret = sendto(sock->fd, buf, (size_t)len, MSG_DONTWAIT | MSG_NOSIGNAL,
                         (struct sockaddr *)&to, sizeof(to));
    if (ret < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return 0;
        return MR_FAILED;
    }
    return (int32_t)ret;
}

int32_t my_send(int32_t handle, const char *buf, int len) {
    NetSocket *sock = net_find_socket(handle);
    if (!sock || !buf || len < 0) return MR_FAILED;

    if (sock->cmwap_proxy) {
        if (!sock->cmwap_dns_started) {
            if (net_parse_cmwap_target(buf, len, sock->cmwap_host,
                                       sizeof(sock->cmwap_host), &sock->cmwap_port) != 0) {
                sock->realState = MR_FAILED;
                return MR_FAILED;
            }
            sock->cmwap_dns_started = 1;
            sock->realState = MR_WAITING;
            sock->connecting = 0;
            sock->cmwap_dns_token++;
            if (sock->cmwap_dns_token == 0) sock->cmwap_dns_token = 1;
            start_dns_task(sock->cmwap_host, g_async_generation, NET_ASYNC_CMWAP_DNS,
                           NULL, 0, 0, sock->handle, sock->cmwap_dns_token,
                           sock->cmwap_port);
            return 0;
        }
        if (sock->connecting) net_update_connect_state(sock);
        if (sock->realState == MR_WAITING) return 0;
        if (sock->realState == MR_FAILED) return MR_FAILED;
    } else {
        if (sock->connecting) net_update_connect_state(sock);
        if (sock->state == MR_WAITING) return 0;
        if (sock->state != MR_SUCCESS) return MR_FAILED;
    }

    ssize_t ret = send(sock->fd, buf, (size_t)len, MSG_DONTWAIT | MSG_NOSIGNAL);
    if (ret < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return 0;
        if (sock->cmwap_proxy) sock->realState = MR_FAILED;
        else sock->state = MR_FAILED;
        return MR_FAILED;
    }
    return (int32_t)ret;
}

int32_t my_recvfrom(int32_t handle, char *buf, int len, int32_t *ip, uint16_t *port) {
    NetSocket *sock = net_find_socket(handle);
    if (!sock || !buf || len < 0) return MR_FAILED;
    struct sockaddr_in from;
    socklen_t from_length = sizeof(from);
    memset(&from, 0, sizeof(from));
    ssize_t ret = recvfrom(sock->fd, buf, (size_t)len, MSG_DONTWAIT,
                           (struct sockaddr *)&from, &from_length);
    if (ret < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return 0;
        return MR_FAILED;
    }
    if (ip) *ip = (int32_t)ntohl(from.sin_addr.s_addr);
    if (port) *port = ntohs(from.sin_port);
    return (int32_t)ret;
}

int32_t my_recv(int32_t handle, char *buf, int len) {
    NetSocket *sock = net_find_socket(handle);
    if (!sock || !buf || len < 0) return MR_FAILED;

    if (sock->cmwap_proxy) {
        if (sock->connecting) net_update_connect_state(sock);
        if (sock->realState == MR_WAITING) return 0;
        if (sock->realState == MR_FAILED) return MR_FAILED;
    } else {
        if (sock->connecting) net_update_connect_state(sock);
        if (sock->state == MR_WAITING) return 0;
        if (sock->state != MR_SUCCESS) return MR_FAILED;
    }

    ssize_t ret = recv(sock->fd, buf, (size_t)len, MSG_DONTWAIT);
    if (ret < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return 0;
        if (sock->cmwap_proxy) sock->realState = MR_FAILED;
        else sock->state = MR_FAILED;
        return MR_FAILED;
    }
    if (ret == 0) {
        /* Orderly TCP close: let the MRP leave its receive loop instead of
         * reporting "no data" forever. */
        if (sock->cmwap_proxy) sock->realState = MR_FAILED;
        else sock->state = MR_FAILED;
        return MR_FAILED;
    }
    return (int32_t)ret;
}

int32_t my_initNetwork(ArmRuntime *runtime, MR_INIT_NETWORK_CB cb,
                       const char *mode, void *userData) {
    g_is_cmwap = (mode && strncasecmp(mode, "cmwap", 5) == 0);
    if (cb != NULL) {
        NetAsync *item = (NetAsync *)calloc(1, sizeof(*item));
        if (!item) return MR_FAILED;
        item->generation = g_async_generation;
        item->kind = NET_ASYNC_CALLBACK;
        item->runtime = runtime;
        item->callback_addr = (uint32_t)(uintptr_t)cb;
        item->p0 = MR_SUCCESS;
        item->p1 = (uint32_t)(uintptr_t)userData;
        if (!net_enqueue(item)) { free(item); return MR_FAILED; }
        return MR_WAITING;
    }
    return MR_SUCCESS;
}

int32_t my_getHostByName(ArmRuntime *runtime, const char *name,
                         MR_GET_HOST_CB cb, void *userData) {
    if (!name || !*name) return MR_FAILED;
    struct in_addr literal;
    if (inet_pton(AF_INET, name, &literal) == 1) {
        int32_t ip = (int32_t)ntohl(literal.s_addr);
        if (cb != NULL) {
            NetAsync *item = (NetAsync *)calloc(1, sizeof(*item));
            if (!item) return MR_FAILED;
            item->generation = g_async_generation;
            item->kind = NET_ASYNC_CALLBACK;
            item->runtime = runtime;
            item->callback_addr = (uint32_t)(uintptr_t)cb;
            item->p0 = ip;
            item->p1 = (uint32_t)(uintptr_t)userData;
            if (!net_enqueue(item)) { free(item); return MR_FAILED; }
            return MR_WAITING;
        }
        return ip;
    }

    int32_t cached = MR_FAILED;
    if (dns_cache_lookup(name, &cached)) {
        if (cb != NULL) {
            NetAsync *item = (NetAsync *)calloc(1, sizeof(*item));
            if (!item) return MR_FAILED;
            item->generation = g_async_generation;
            item->kind = NET_ASYNC_CALLBACK;
            item->runtime = runtime;
            item->callback_addr = (uint32_t)(uintptr_t)cb;
            item->p0 = cached;
            item->p1 = (uint32_t)(uintptr_t)userData;
            if (!net_enqueue(item)) { free(item); return MR_FAILED; }
            return MR_WAITING;
        }
        return cached;
    }

    if (cb == NULL) {
        /* Never run a potentially multi-second getaddrinfo on the emulator
         * main thread.  Numeric/cached names were handled above; callback
         * form is the asynchronous Mythroad API. */
        return MR_FAILED;
    }
    start_dns_task(name, g_async_generation, NET_ASYNC_CALLBACK,
                   runtime, (uint32_t)(uintptr_t)cb, (uint32_t)(uintptr_t)userData,
                   0, 0, 0);
    return MR_WAITING;
}
