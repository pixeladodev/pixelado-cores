/* Lifecycle bench harness: drives one gpSP core through libretro's API, with the netpacket session controlled from
 * stdin (start as host/guest, stop, run frames, query link hooks and save-RAM counters). Packets go over a TCP
 * connection to lifecycle/run.py's relay, framed as [u32 to][u32 len][bytes] to the relay and
 * [u32 from][u32 len][bytes] from it.
 *   harness SERVER:PORT SERIAL_MODE ROM SRAM_ROLE SRAM_MODE
 * GPL-3.0-or-later like the rest of this repository. */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <libretro.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

extern int pixelado_core_link_in_use(void);
extern int pixelado_core_link_can_change(void);
extern int write_siocnt(unsigned short value);

static const struct retro_netpacket_callback *g_iface;
static const char *g_serial_mode;
static uint8_t *g_save;
static size_t g_save_size;
static int g_sock = -1;
static uint8_t g_in[131072];
static size_t g_inlen;
static uint8_t g_sendbuf[70000];
static long long g_next_us;
static int g_pace = 1;

static long long now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}

static void sleep_until(long long t)
{
    long long d = t - now_us();
    if (d > 0) {
        struct timespec ts;
        ts.tv_sec = (time_t)(d / 1000000);
        ts.tv_nsec = (long)((d % 1000000) * 1000);
        nanosleep(&ts, NULL);
    }
}

static void put32be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static uint32_t get32be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void sock_write(const uint8_t *p, size_t n)
{
    size_t off = 0;
    while (off < n && g_sock >= 0) {
        ssize_t w = send(g_sock, p + off, n - off, MSG_NOSIGNAL);
        if (w > 0) {
            off += (size_t)w;
            continue;
        }
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd pf = { g_sock, POLLOUT, 0 };
            poll(&pf, 1, 100);
            continue;
        }
        break;
    }
}

static void RETRO_CALLCONV np_send(int flags, const void *buf, size_t len, uint16_t to)
{
    (void)flags;
    if (g_sock < 0 || !buf || !len)
        return;
    if (len > 65000)
        len = 65000;
    put32be(g_sendbuf, to);
    put32be(g_sendbuf + 4, (uint32_t)len);
    memcpy(g_sendbuf + 8, buf, len);
    sock_write(g_sendbuf, 8 + len);
}

static void drain_net(void)
{
    if (g_sock < 0)
        return;
    for (;;) {
        ssize_t r = recv(g_sock, g_in + g_inlen, sizeof(g_in) - g_inlen, 0);
        if (r > 0) {
            g_inlen += (size_t)r;
            continue;
        }
        if (r == 0) {
            close(g_sock);
            g_sock = -1;
            return;
        }
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            break;
        if (r < 0 && errno == EINTR)
            continue;
        close(g_sock);
        g_sock = -1;
        return;
    }
    while (g_inlen >= 8) {
        uint32_t from = get32be(g_in);
        uint32_t len = get32be(g_in + 4);
        if (len > sizeof(g_in)) {
            g_inlen = 0;
            return;
        }
        if (g_inlen < 8 + (size_t)len)
            break;
        if (g_iface && g_iface->receive)
            g_iface->receive(g_in + 8, len, (uint16_t)from);
        memmove(g_in, g_in + 8 + len, g_inlen - 8 - len);
        g_inlen -= 8 + len;
    }
}

static void RETRO_CALLCONV np_poll_receive(void)
{
    drain_net();
}

/* ---- libretro callbacks ---- */
static void RETRO_CALLCONV log_cb(enum retro_log_level level, const char *fmt, ...)
{
    va_list ap;
    (void)level;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

static bool RETRO_CALLCONV env_cb(unsigned cmd, void *data)
{
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)data)->log = log_cb;
        return true;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        *(const char **)data = "/tmp";
        return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        *(const char **)data = NULL;
        return false;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
        const enum retro_pixel_format f = *(const enum retro_pixel_format *)data;
        return f == RETRO_PIXEL_FORMAT_RGB565;
    }
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
        *(unsigned *)data = 0;
        return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = data;
        if (v && v->key && !strcmp(v->key, "gpsp_serial")) {
            v->value = g_serial_mode;
            return true;
        }
        if (v && v->key && !strcmp(v->key, "gpsp_sound_rate")) {
            v->value = "32768";
            return true;
        }
        return false;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *(bool *)data = false;
        return true;
    case RETRO_ENVIRONMENT_SET_NETPACKET_INTERFACE:
        g_iface = data;
        return true;
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
        return false;
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
    case RETRO_ENVIRONMENT_SET_MINIMUM_AUDIO_LATENCY:
    case RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL:
        return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        *(bool *)data = true;
        return true;
    case RETRO_ENVIRONMENT_SET_MESSAGE:
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
        return true;
    }
    return false;
}

static void RETRO_CALLCONV video_cb(const void *data, unsigned w, unsigned h, size_t pitch)
{
    (void)data; (void)w; (void)h; (void)pitch;
}
static void RETRO_CALLCONV audio_cb(int16_t l, int16_t r) { (void)l; (void)r; }
static size_t RETRO_CALLCONV audio_batch_cb(const int16_t *d, size_t frames) { (void)d; return frames; }
static void RETRO_CALLCONV input_poll_cb(void) {}
static int16_t RETRO_CALLCONV input_state_cb(unsigned p, unsigned d, unsigned i, unsigned id)
{
    (void)p; (void)d; (void)i; (void)id;
    return 0;
}

static int connect_relay(const char *spec, int id)
{
    char host[128];
    const char *colon = strrchr(spec, ':');
    int port;
    struct sockaddr_in a;
    int fd, one = 1;
    uint8_t hello[5] = { 'L', 'B', 'K', '1', (uint8_t)id };
    if (!colon)
        return -1;
    snprintf(host, sizeof host, "%.*s", (int)(colon - spec), spec);
    port = atoi(colon + 1);
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, host, &a.sin_addr);
    if (connect(fd, (struct sockaddr *)&a, sizeof a)) {
        close(fd);
        return -1;
    }
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    g_sock = fd;
    g_inlen = 0;
    sock_write(hello, sizeof hello);
    return 0;
}

static void do_stop(void)
{
    if (g_iface && g_iface->stop && g_sock >= 0)
        g_iface->stop();
    if (g_sock >= 0) {
        close(g_sock);
        g_sock = -1;
    }
    g_inlen = 0;
}

static void do_start(int id)
{
    if (g_iface && g_iface->stop && g_sock >= 0)
        do_stop();
    if (connect_relay(getenv("LIFEBENCH_RELAY") ? getenv("LIFEBENCH_RELAY") : "127.0.0.1:17700", id)) {
        printf("ERR connect\n");
        fflush(stdout);
        return;
    }
    g_iface->start((uint16_t)id, np_send, np_poll_receive);
    printf("STARTED %d\n", id);
    fflush(stdout);
}

static void do_restart(int id)
{
    /* Start a session without the frontend's stop: the core must end the old one. */
    if (g_sock >= 0) {
        close(g_sock);
        g_sock = -1;
    }
    g_inlen = 0;
    if (connect_relay(getenv("LIFEBENCH_RELAY") ? getenv("LIFEBENCH_RELAY") : "127.0.0.1:17700", id)) {
        printf("ERR connect\n");
        fflush(stdout);
        return;
    }
    g_iface->start((uint16_t)id, np_send, np_poll_receive);
    printf("STARTED %d\n", id);
    fflush(stdout);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int main(int argc, char **argv)
{
    struct retro_game_info gi;
    char line[256];

    if (argc != 6) {
        fprintf(stderr, "usage: harness SERVER:PORT SERIAL_MODE ROM SRAM_ROLE SRAM_MODE\n");
        return 2;
    }
    g_serial_mode = argv[2];
    retro_set_environment(env_cb);
    retro_set_video_refresh(video_cb);
    retro_set_audio_sample(audio_cb);
    retro_set_audio_sample_batch(audio_batch_cb);
    retro_set_input_poll(input_poll_cb);
    retro_set_input_state(input_state_cb);
    retro_init();
    memset(&gi, 0, sizeof gi);
    gi.path = argv[3];
    if (!retro_load_game(&gi)) {
        fprintf(stderr, "load failed\n");
        return 3;
    }
    retro_set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
    if (!g_iface) {
        fprintf(stderr, "no netpacket interface\n");
        return 4;
    }
    g_save = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    g_save_size = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    if (!g_save || g_save_size < 64) {
        fprintf(stderr, "no save RAM\n");
        return 5;
    }
    memset(g_save, 0, g_save_size);
    g_save[0] = (uint8_t)argv[4][0];
    g_save[3] = '2';
    g_save[4] = (uint8_t)argv[5][0];

    g_next_us = now_us();
    printf("READY\n");
    fflush(stdout);
    while (fgets(line, sizeof line, stdin)) {
        char cmd[32];
        if (sscanf(line, "%31s", cmd) != 1)
            continue;
        if (!strcmp(cmd, "RUN")) {
            int n = 0, pace = g_pace;
            sscanf(line, "%*s %d %d", &n, &pace);
            for (int i = 0; i < n; i++) {
                if (pace) {
                    g_next_us += 16743;
                    long long now = now_us();
                    if (g_next_us < now - 100000)
                        g_next_us = now;
                }
                if (g_sock >= 0)
                    drain_net();
                retro_run();
                if (pace) {
                    sleep_until(g_next_us);
                    if (g_sock >= 0)
                        drain_net();
                }
            }
            printf("DONE %d\n", n);
            fflush(stdout);
        } else if (!strcmp(cmd, "START")) {
            int id = 0;
            sscanf(line, "%*s %d", &id);
            do_start(id);
        } else if (!strcmp(cmd, "STOP")) {
            do_stop();
            printf("STOPPED\n");
            fflush(stdout);
        } else if (!strcmp(cmd, "RESTART")) {
            int id = 0;
            sscanf(line, "%*s %d", &id);
            do_restart(id);
        } else if (!strcmp(cmd, "SIOCNT")) {
            unsigned v = 0;
            sscanf(line, "%*s %x", &v);
            write_siocnt((unsigned short)v);
            printf("OK\n");
            fflush(stdout);
        } else if (!strcmp(cmd, "PEER")) {
            int id = 0;
            sscanf(line, "%*s %d", &id);
            if (g_iface && g_iface->connected)
                g_iface->connected((uint16_t)id);
            printf("OK\n");
            fflush(stdout);
        } else if (!strcmp(cmd, "STATUS")) {
            printf("STATUS in_use=%d can_change=%d active=%d\n",
                   pixelado_core_link_in_use(), pixelado_core_link_can_change(), g_sock >= 0);
            fflush(stdout);
        } else if (!strcmp(cmd, "STATS")) {
            printf("STATS transfers=%u irqs=%u wait=%u lost=%u stuck=%u roles=%u conn=%u frames=%u child=%u words=%u alive=%c dbg=%02x%02x%02x%02x%02x%02x\n",
                   rd32(g_save + 8), rd32(g_save + 12), rd32(g_save + 16), rd32(g_save + 20),
                   rd32(g_save + 24), rd32(g_save + 28), rd32(g_save + 32), rd32(g_save + 36),
                   rd32(g_save + 40), rd32(g_save + 44), g_save[1] ? (char)g_save[1] : '?',
                   g_save[48], g_save[49], g_save[50], g_save[51], g_save[52], g_save[53]);
            fflush(stdout);
        } else if (!strcmp(cmd, "SRAM")) {
            unsigned off = 0, val = 0;
            sscanf(line, "%*s %u %u", &off, &val);
            if (off < g_save_size)
                g_save[off] = (uint8_t)val;
            printf("OK\n");
            fflush(stdout);
        } else if (!strcmp(cmd, "PACE")) {
            sscanf(line, "%*s %d", &g_pace);
            printf("OK\n");
            fflush(stdout);
        } else if (!strcmp(cmd, "QUIT")) {
            do_stop();
            retro_unload_game();
            retro_deinit();
            printf("BYE\n");
            fflush(stdout);
            break;
        } else {
            printf("ERR unknown\n");
            fflush(stdout);
        }
    }
    return 0;
}
