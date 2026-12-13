/*
 * ggweb.c - tiny web panel for GridGuard, served from the QNX target.
 *
 *   GET  /          the panel (web/index.html, embedded at build time)
 *   GET  /status    JSON snapshot of /dev/gridguard (GG_DCMD_GET_STATUS)
 *   POST /cmd/jam   simulator: "ramp 4 10000" (a wheel jams, +4 A over 10 s)
 *   POST /cmd/short simulator: "inject 40 50" (short circuit)
 *   POST /cmd/reset "reset" (clear a latched trip)
 *
 * The buttons write exactly the text commands a technician would `echo`
 * into /dev/gridguard, so gridguardd's own rules apply: they are refused if
 * ggweb were started as the AI's uid. Single-threaded, one request per
 * connection, no files served from disk. Meant for a lab / host-only
 * network, not the internet.
 *
 *   ggweb [-p port] [-U uid:gid] [-t "title"]
 *
 * SPDX-License-Identifier: MIT
 */
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <netinet/in.h>
#include <sys/procmgr.h>
#include <sys/socket.h>
#include "gridguard.h"
#include "ggweb_page.h"   /* generated from web/index.html by scripts/embed_web.py */

static int gg_fd = -1;

static int gg_open(void)
{
    if (gg_fd < 0)
        gg_fd = open(GG_DEVICE_PATH, O_RDWR);
    return gg_fd;
}

static void send_all(int c, const char *p, size_t n)
{
    while (n > 0) {
        ssize_t w = send(c, p, n, 0);
        if (w <= 0)
            return;
        p += w;
        n -= (size_t)w;
    }
}

static void reply(int c, const char *status, const char *type,
                  const char *body, size_t len)
{
    char h[256];
    int hn = snprintf(h, sizeof h,
        "HTTP/1.0 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
        status, type, len);
    send_all(c, h, (size_t)hn);
    send_all(c, body, len);
}

/* JSON string escape for the AI's reason text */
static void jstr(char *out, size_t n, const char *in)
{
    size_t o = 0;
    for (; *in && o + 7 < n; in++) {
        unsigned char ch = (unsigned char)*in;
        if (ch == '"' || ch == '\\') { out[o++] = '\\'; out[o++] = (char)ch; }
        else if (ch < 0x20)          { o += (size_t)snprintf(out + o, n - o, "\\u%04x", ch); }
        else                          out[o++] = (char)ch;
    }
    out[o] = '\0';
}

static const char *advice_word(uint32_t l)
{
    return l == GG_ADVICE_REQUEST_TRIP ? "REQUEST TRIP" :
           l == GG_ADVICE_WARN ? "WARN" : "ok";
}

static void do_status(int c)
{
    gg_status_t s;
    if (gg_open() < 0 || devctl(gg_fd, GG_DCMD_GET_STATUS, &s, sizeof s, NULL) != EOK) {
        if (gg_fd >= 0) { close(gg_fd); gg_fd = -1; }   /* driver restarted */
        const char *e = "{\"error\":\"/dev/gridguard not available\"}";
        reply(c, "503 Service Unavailable", "application/json", e, strlen(e));
        return;
    }
    char reason[sizeof s.ai_reason * 6 + 1], body[1024];
    jstr(reason, sizeof reason, s.ai_reason);
    int n = snprintf(body, sizeof body,
        "{\"state\":\"%s\",\"trip_reason\":\"%s\",\"current_a\":%.3f,"
        "\"voltage_v\":%.2f,\"thermal_pct\":%.2f,\"rated_a\":%.3f,"
        "\"trip_a\":%.2f,\"samples\":%llu,\"trip_count\":%u,"
        "\"ai_online\":%s,\"ai_advice\":\"%s\",\"ai_score\":%.2f,"
        "\"ai_reason\":\"%s\",\"ai_denied\":%u,\"source\":\"%s\",\"tripout\":%s}",
        gg_state_str(s.state), gg_reason_str(s.trip_reason), s.current_a,
        s.voltage_v, s.thermal_pct, s.limits.rated_a, s.limits.trip_a,
        (unsigned long long)s.samples, s.trip_count,
        s.ai_online ? "true" : "false", advice_word(s.ai_level), s.ai_score,
        reason, s.ai_denied, s.source ? "udp" : "sim",
        s.tripout ? "true" : "false");
    reply(c, "200 OK", "application/json", body, (size_t)n);
}

static void do_cmd(int c, const char *what)
{
    const char *cmd = !strcmp(what, "jam")   ? "ramp 4 10000\n" :
                      !strcmp(what, "short") ? "inject 40 50\n"  :
                      !strcmp(what, "reset") ? "reset\n"         : NULL;
    if (!cmd) {
        reply(c, "404 Not Found", "text/plain", "unknown command", 15);
        return;
    }
    if (gg_open() < 0 || write(gg_fd, cmd, strlen(cmd)) < 0) {
        int e = errno;
        if (gg_fd >= 0 && e != EPERM) { close(gg_fd); gg_fd = -1; }
        char msg[96];
        int n = snprintf(msg, sizeof msg, "{\"ok\":false,\"error\":\"%s\"}", strerror(e));
        reply(c, e == EPERM ? "403 Forbidden" : "503 Service Unavailable",
              "application/json", msg, (size_t)n);
        return;
    }
    reply(c, "200 OK", "application/json", "{\"ok\":true}", 11);
}

static void drop_privileges(const char *ug)
{
    unsigned uid = 522, gid = 522;
    if (ug && sscanf(ug, "%u:%u", &uid, &gid) != 2) {
        fprintf(stderr, "ggweb: -U wants uid:gid\n");
        exit(EXIT_FAILURE);
    }
    if (getuid() == 0) {
        gid_t g = (gid_t)gid;
        if (setgroups(1, &g) == -1 || setgid(g) == -1 || setuid((uid_t)uid) == -1) {
            perror("ggweb: drop privileges");
            exit(EXIT_FAILURE);
        }
    }
    procmgr_ability(0,
        PROCMGR_ADN_ROOT    | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL,
        PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL);
}

int main(int argc, char **argv)
{
    int port = 8080, opt;
    const char *ug = NULL;
    while ((opt = getopt(argc, argv, "p:U:")) != -1) {
        switch (opt) {
        case 'p': port = atoi(optarg); break;
        case 'U': ug = optarg; break;
        default:
            fprintf(stderr, "usage: %s [-p port] [-U uid:gid]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }

    int s = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) == -1 || listen(s, 8) == -1) {
        perror("ggweb: listen");
        return EXIT_FAILURE;
    }
    drop_privileges(ug);   /* after binding; the port is > 1023 anyway */
    printf("ggweb: serving the GridGuard panel on port %d as uid %d\n",
           port, (int)getuid());
    fflush(stdout);

    for (;;) {
        int c = accept(s, NULL, NULL);
        if (c < 0)
            continue;
        char req[2048];
        ssize_t n = recv(c, req, sizeof req - 1, 0);
        if (n > 0) {
            req[n] = '\0';
            char method[8] = "", path[128] = "";
            sscanf(req, "%7s %127s", method, path);
            if (!strcmp(method, "GET") && (!strcmp(path, "/") || !strcmp(path, "/index.html")))
                reply(c, "200 OK", "text/html; charset=utf-8",
                      ggweb_page, sizeof ggweb_page - 1);
            else if (!strcmp(method, "GET") && !strcmp(path, "/status"))
                do_status(c);
            else if (!strcmp(method, "POST") && !strncmp(path, "/cmd/", 5))
                do_cmd(c, path + 5);
            else
                reply(c, "404 Not Found", "text/plain", "not found", 9);
        }
        close(c);
    }
}
