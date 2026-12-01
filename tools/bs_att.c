/* Raw ATT client for 1.0 base stations' Bluetooth chip, for the WICED OTA upgrade: sees every
 * response, notification and indication (BlueZ hides them when the station answers a CCCD write
 * with an error, as HTC's app does) and confirms indications itself.
 *
 * build: cc -O2 -o tools/bs_att tools/bs_att.c
 * usage: bs_att ADDRESS probe              CCCD on, prepare, download(1024), abort: writes nothing
 *        bs_att ADDRESS ota IMAGE.ota.bin  upload, verify; the station switches once it verifies
 * The address is public (HTC's chips). No root needed.
 */
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define AF_BT 31
#define BTPROTO_L2CAP 0
#define ATT_CID 4
#define BDADDR_LE_PUBLIC 1
#define SOL_BLUETOOTH 274
#define BT_SECURITY 4

struct sockaddr_l2 {
    unsigned short l2_family;
    unsigned short l2_psm;
    uint8_t l2_bdaddr[6];
    unsigned short l2_cid;
    uint8_t l2_bdaddr_type;
};

#define H_CONTROL 0xff02
#define H_CCCD    0xff03
#define H_DATA    0xff05
#define H_APPINFO 0xff07

static int fd;
static int last_status = -1;   /* last status byte notified/indicated on the control point */
static int indicated;

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static const char *status_name(int s)
{
    static const char *n[] = {"ok", "unsupported command", "illegal state", "verification failed", "invalid image",
                              "invalid image size", "more data", "invalid app id", "invalid version", "continue"};
    return s >= 0 && s <= 9 ? n[s] : "?";
}

/* one PDU from the station, handling notifications/indications; returns its length, 0 on timeout */
static int receive(uint8_t *buf, int timeout_ms)
{
    struct pollfd p = {fd, POLLIN, 0};
    if (poll(&p, 1, timeout_ms) <= 0) return 0;
    int n = (int)read(fd, buf, 512);
    if (n <= 0) { printf("link closed (%s)\n", n < 0 ? strerror(errno) : "eof"); exit(n < 0 && errno == ECONNRESET ? 3 : 2); }
    if (buf[0] == 0x1b || buf[0] == 0x1d) {        /* notification / indication */
        int h = buf[1] | buf[2] << 8;
        if (buf[0] == 0x1d) { uint8_t c = 0x1e; if (write(fd, &c, 1) != 1) perror("confirm"); indicated = 1; }
        if (h == H_CONTROL && n >= 4) {
            last_status = buf[3];
            if (buf[3] != 9) printf("  %s from the station: status %d (%s)\n", buf[0] == 0x1d ? "indication" : "notification", buf[3], status_name(buf[3]));
        } else {
            printf("  %s on 0x%04x:", buf[0] == 0x1d ? "indication" : "notification", h);
            for (int i = 3; i < n; i++) printf(" %02x", buf[i]);
            printf("\n");
        }
    } else if (buf[0] == 0x02) {                   /* MTU request from the station */
        uint8_t r[3] = {0x03, 23, 0};
        if (write(fd, r, 3) != 3) perror("mtu");
    }
    return n;
}

/* write request; returns 0 for a write response, else the ATT error code */
static int write_req(int handle, const uint8_t *v, int len)
{
    uint8_t b[64];
    b[0] = 0x12; b[1] = handle & 0xff; b[2] = handle >> 8;
    memcpy(b + 3, v, (size_t)len);
    if (write(fd, b, (size_t)(3 + len)) != 3 + len) { perror("write"); exit(2); }
    double until = now() + 5;
    uint8_t r[512];
    while (now() < until) {
        int n = receive(r, 200);
        if (n <= 0) continue;
        if (r[0] == 0x13) return 0;
        if (r[0] == 0x01 && n >= 5 && r[1] == 0x12) return r[4];
    }
    printf("no answer to the write to 0x%04x\n", handle);
    exit(2);
}

static int read_req(int handle, uint8_t *out)
{
    uint8_t b[3] = {0x0a, (uint8_t)(handle & 0xff), (uint8_t)(handle >> 8)}, r[512];
    if (write(fd, b, 3) != 3) { perror("write"); exit(2); }
    double until = now() + 5;
    while (now() < until) {
        int n = receive(r, 200);
        if (n <= 0) continue;
        if (r[0] == 0x0b) { memcpy(out, r + 1, (size_t)(n - 1)); return n - 1; }
        if (r[0] == 0x01 && r[1] == 0x0a) return -r[4];
    }
    return -0x100;
}

static void drain(int ms)
{
    uint8_t r[512];
    double until = now() + ms / 1000.0;
    while (now() < until) receive(r, 50);
}

static int cmd(const char *what, const uint8_t *v, int len)
{
    last_status = -1;
    int e = write_req(H_CONTROL, v, len);
    drain(300);
    printf("%s: write %s, status %s\n", what, e ? (e == 1 ? "answered error 1" : "answered an error") : "ok",
           last_status < 0 ? "none" : status_name(last_status));
    return last_status;
}

static uint32_t crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xffffffffu;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xedb88320u & -(c & 1)); }
    return ~c;
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: %s ADDRESS probe | ota IMAGE\n", argv[0]); return 1; }
    struct sockaddr_l2 a = {0};
    unsigned v[6];
    if (sscanf(argv[1], "%x:%x:%x:%x:%x:%x", &v[5], &v[4], &v[3], &v[2], &v[1], &v[0]) != 6) return 1;
    fd = socket(AF_BT, SOCK_SEQPACKET, BTPROTO_L2CAP);
    a.l2_family = AF_BT; a.l2_cid = ATT_CID; a.l2_bdaddr_type = 0;
    if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0) { perror("bind"); return 2; }
    for (int i = 0; i < 6; i++) a.l2_bdaddr[i] = (uint8_t)v[i];
    a.l2_bdaddr_type = BDADDR_LE_PUBLIC;
    if (connect(fd, (struct sockaddr *)&a, sizeof a) < 0) { perror("connect"); return 2; }
    printf("connected\n");

    uint8_t info[64];
    int n = read_req(H_APPINFO, info);
    if (n >= 4) printf("app info %02x %02x %02x %02x (version %d.%d)\n", info[0], info[1], info[2], info[3], info[2], info[3]);

    uint8_t on[2] = {0x03, 0x00};
    int e = write_req(H_CCCD, on, 2);
    printf("notifications on: write %s\n", e ? (e == 1 ? "answered error 1" : "answered an error") : "ok");
    n = read_req(H_CCCD, info);
    if (n >= 2) printf("cccd reads %02x %02x\n", info[0], info[1]);

    uint8_t c1 = 1;
    cmd("prepare", &c1, 1);

    uint8_t *img = NULL;
    size_t size = 1024;
    int ota = !strcmp(argv[2], "ota") && argc >= 4;
    if (ota) {
        FILE *f = fopen(argv[3], "rb");
        if (!f) { perror(argv[3]); return 1; }
        img = malloc(64 * 1024);
        size = fread(img, 1, 64 * 1024, f);
        fclose(f);
    }
    uint8_t dl[5] = {2, (uint8_t)size, (uint8_t)(size >> 8), (uint8_t)(size >> 16), (uint8_t)(size >> 24)};
    cmd("download", dl, 5);

    if (!ota) {
        uint8_t ab = 7;
        cmd("abort", &ab, 1);
        printf("probe done, nothing written\n");
        return 0;
    }

    double t0 = now();
    int errors = 0;
    for (size_t off = 0; off < size; off += 20) {
        int len = size - off < 20 ? (int)(size - off) : 20;
        if (write_req(H_DATA, img + off, len)) errors++;
        if (off % 2000 == 0) { printf("\r%6zu/%zu", off, size); fflush(stdout); }
    }
    printf("\r%6zu/%zu bytes in %.0f s (%d writes answered an error)\n", size, size, now() - t0, errors);

    uint32_t crc = crc32(img, size);
    uint8_t vf[5] = {3, (uint8_t)crc, (uint8_t)(crc >> 8), (uint8_t)(crc >> 16), (uint8_t)(crc >> 24)};
    printf("verify crc %08x\n", crc);
    indicated = 0;
    cmd("verify", vf, 5);
    printf("waiting for the station to switch (15 s)\n");
    drain(15000);
    printf("still connected after 15 s%s\n", indicated ? " (indication was confirmed)" : ", no indication");
    return 1;
}
