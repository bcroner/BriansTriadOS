/* The only program inside the test guest. It reports what the guest really sees into the shared
 * folder, and speaks the SPICE vdagent clipboard protocol like spice-vdagent does. */
#include <dirent.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static char slug[16];
static char path[128];
static const char *file(const char *ext) { snprintf(path, sizeof path, "/mnt/%s.%s", slug, ext); return path; }
static void append(const char *ext, const char *s) {
    FILE *f = fopen(file(ext), "a");
    if (f) { fputs(s, f); fclose(f); }
}

static int port = -1;
static void put(const void *p, size_t n) { while (n) { ssize_t r = write(port, p, n); if (r <= 0) return; p = (const char *)p + r; n -= (size_t)r; } }
static void message(uint32_t type, const void *data, uint32_t n) {
    uint32_t h[7] = {1, 20 + n, 1, type, 0, 0, n};
    put(h, sizeof h);
    put(data, n);
}
static char copy[4096];

static void on_message(uint32_t type, const uint8_t *d, uint32_t n) {
    if (type == 7) { /* the host has something: ask for it */
        uint32_t b[2] = {0, 1};
        message(8, b, 8);
    } else if (type == 4 && n >= 8) {
        FILE *f = fopen(file("pasted"), "w");
        if (f) { fwrite(d + 8, 1, n - 8, f); fclose(f); }
    } else if (type == 8) { /* the host wants what we copied */
        uint8_t b[8 + sizeof copy] = {0};
        b[4] = 1;
        memcpy(b + 8, copy, strlen(copy));
        message(4, b, 8 + (uint32_t)strlen(copy));
    }
}

static uint8_t in[1 << 20], msg[1 << 20];
static size_t in_n, msg_n;
static void on_port(void) {
    ssize_t r = read(port, in + in_n, sizeof in - in_n);
    if (r <= 0) { usleep(100000); return; }
    in_n += (size_t)r;
    for (;;) {
        uint32_t h[2];
        if (in_n < 8) return;
        memcpy(h, in, 8);
        if (h[1] > sizeof msg - msg_n) { in_n = msg_n = 0; return; }
        if (in_n < 8 + h[1]) return;
        memcpy(msg + msg_n, in + 8, h[1]);
        msg_n += h[1];
        memmove(in, in + 8 + h[1], in_n -= 8 + h[1]);
        uint32_t m[5];
        if (msg_n < 20) continue;
        memcpy(m, msg, 20);
        if (msg_n < 20 + m[4]) continue;
        on_message(m[1], msg + 20, m[4]);
        msg_n = 0;
    }
}

static void paint(uint32_t color) {
    int fd = open("/dev/fb0", O_RDWR);
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo f;
    if (fd < 0 || ioctl(fd, FBIOGET_VSCREENINFO, &v) || ioctl(fd, FBIOGET_FSCREENINFO, &f)) { append("log", "no framebuffer\n"); return; }
    int tty = open("/dev/tty0", O_RDWR);
    if (tty >= 0) ioctl(tty, KDSETMODE, KD_GRAPHICS); /* keep the text console from drawing over us */
    v.activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE; /* nothing has taken the display over yet */
    ioctl(fd, FBIOPUT_VSCREENINFO, &v);
    ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK);
    char s[96];
    snprintf(s, sizeof s, "screen %ux%u %ubpp\n", v.xres, v.yres, v.bits_per_pixel);
    append("log", s);
    uint8_t *p = mmap(0, f.line_length * v.yres, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) return;
    for (uint32_t y = 0; y < v.yres; ++y)
        for (uint32_t x = 0; x < v.xres; ++x) ((uint32_t *)(p + y * f.line_length))[x] = color;
}

int main(int c, char **a) {
    if (c < 3) return 1;
    snprintf(slug, sizeof slug, "%s", a[1]);
    paint((uint32_t)strtoul(a[2], 0, 16));
    struct pollfd p[32];
    nfds_t n = 1;
    port = open("/dev/spice", O_RDWR);
    p[0] = (struct pollfd){port, POLLIN, 0};
    uint32_t caps[2] = {1, 1u << 5 | 1u << 6};
    if (port >= 0) message(6, caps, 8);
    for (int i = 0; i < 31; ++i) {
        char d[32];
        snprintf(d, sizeof d, "/dev/input/event%d", i);
        int fd = open(d, O_RDONLY);
        if (fd >= 0) p[n++] = (struct pollfd){fd, POLLIN, 0};
    }
    append("log", port >= 0 ? "agent ready\n" : "no clipboard port\n");
    for (;;) {
        poll(p, n, 300);
        if (p[0].revents & POLLIN) on_port();
        for (nfds_t i = 1; i < n; ++i) {
            struct input_event e[32];
            if (!(p[i].revents & POLLIN)) continue;
            ssize_t r = read(p[i].fd, e, sizeof e);
            for (size_t k = 0; r > 0 && k < (size_t)r / sizeof *e; ++k) {
                char s[48];
                if (e[k].type == EV_KEY && e[k].code == KEY_POWER) { append("log", "power button\n"); sync(); return 0; }
                if (e[k].type == EV_KEY) snprintf(s, sizeof s, "key %d %d\n", e[k].code, e[k].value);
                else if (e[k].type == EV_ABS) snprintf(s, sizeof s, "abs %d %d\n", e[k].code, e[k].value);
                else continue;
                append("input", s);
            }
        }
        FILE *f = fopen(file("copy"), "r");
        if (f) {
            size_t k = fread(copy, 1, sizeof copy - 1, f);
            copy[k] = 0;
            fclose(f);
            unlink(file("copy"));
            uint32_t g[2] = {0, 1};
            message(7, g, 8);
        }
    }
}
