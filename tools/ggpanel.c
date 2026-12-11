/*
 * ggpanel.c - full-screen breaker panel for GridGuard (read-only).
 *
 * Shows at a glance: relay closed/open, current and thermal budget bars,
 * protection state, the AI advisor's status and advice, how many privileged
 * requests the AI was refused, and the last trip. It only reads
 * /dev/gridguard (GG_DCMD_GET_STATUS) and needs no privileges.
 *
 *   ggpanel [-t "title"] [-n] [-r hz]
 *     -t  title line (default "Delivery robot drive motor (simulated)")
 *     -n  no colours
 *     -r  refresh rate, default 10 Hz
 *
 * Uses only cursor-home / clear / SGR colour escapes, so it renders in any
 * VT100-style terminal.
 *
 * SPDX-License-Identifier: MIT
 */
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "gridguard.h"

#define W 72                       /* panel width in columns */

static int color = 1;
static const char *C(const char *code) { return color ? code : ""; }
#define RST   C("\033[0m")
#define BOLD  C("\033[1m")
#define DIM   C("\033[2m")
#define RED   C("\033[1;31m")
#define GRN   C("\033[1;32m")
#define YEL   C("\033[1;33m")
#define BLU   C("\033[1;36m")
#define INV_R C("\033[1;37;41m")
#define INV_G C("\033[1;30;42m")

static void rule(const char *label)
{
    int n = label ? (int)strlen(label) + 3 : 0;
    printf("%s", DIM);
    if (label)
        printf("── %s ", label);
    for (int i = n; i < W; i++)
        printf("─");
    printf("%s\033[K\n", RST);
}

/* bar of `width` cells for value v in [0, full]; mark at `mark` */
static void bar(double v, double full, double mark, int width, const char *col)
{
    int fill = full > 0 ? (int)(v / full * width + 0.5) : 0;
    int m = full > 0 ? (int)(mark / full * width + 0.5) : -1;
    if (fill > width) fill = width;
    if (fill < 0) fill = 0;
    printf("[%s", col);
    for (int i = 0; i < width; i++) {
        if (i == m && i >= fill)
            printf("%s|%s", RST, col);
        else
            printf(i < fill ? "█" : (i == m ? "|" : "·"));
    }
    printf("%s]", RST);
}

static const char *advice_word(uint32_t l)
{
    return l == GG_ADVICE_REQUEST_TRIP ? "REQUEST TRIP" :
           l == GG_ADVICE_WARN ? "WARN" : "ok";
}

int main(int argc, char **argv)
{
    const char *title = "Delivery robot drive motor (simulated)";
    int hz = 10, opt;
    while ((opt = getopt(argc, argv, "t:nr:")) != -1) {
        switch (opt) {
        case 't': title = optarg; break;
        case 'n': color = 0; break;
        case 'r': hz = atoi(optarg); if (hz < 1) hz = 1; break;
        default:
            fprintf(stderr, "usage: %s [-t title] [-n] [-r hz]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }
    int fd = open(GG_DEVICE_PATH, O_RDONLY);   /* retried in the loop */

    uint32_t seen_trips = 0;
    char last_trip[64] = "none yet";
    printf("\033[2J");
    for (;;) {
        gg_status_t s;
        if (fd < 0 || devctl(fd, GG_DCMD_GET_STATUS, &s, sizeof s, NULL) != EOK) {
            /* the driver was restarted: reconnect */
            if (fd >= 0)
                close(fd);
            fd = open(GG_DEVICE_PATH, O_RDONLY);
            printf("\033[H\033[2J GRIDGUARD  waiting for /dev/gridguard ...\n");
            fflush(stdout);
            struct timespec w = { 0, 300000000 };
            nanosleep(&w, NULL);
            seen_trips = 0;
            continue;
        }
        if (s.trip_count != seen_trips && s.state == GG_STATE_TRIPPED) {
            snprintf(last_trip, sizeof last_trip, "%s at %.2f A",
                     gg_reason_str(s.trip_reason), s.current_a);
            seen_trips = s.trip_count;
        }
        int tripped = s.state == GG_STATE_TRIPPED;
        const char *scol = tripped ? RED :
                           s.state == GG_STATE_OVERLOAD ? YEL : GRN;
        double rated = s.limits.rated_a > 0 ? s.limits.rated_a : 1;

        printf("\033[H");
        printf("%s GRIDGUARD %s  on QNX 8.0%*s\033[K\n", BOLD, RST, W - 22, "");
        printf(" %s%-*s%s\033[K\n", BLU, W - 1, title, RST);
        rule(NULL);
        if (tripped)
            printf(" RELAY   %s  OPEN - POWER CUT  %s  %-*s\033[K\n", INV_R, RST,
                   W - 30, gg_reason_str(s.trip_reason));
        else
            printf(" RELAY   %s  CLOSED - POWER ON %s  %-*s\033[K\n", INV_G, RST,
                   W - 30, "");
        printf("\033[K\n");
        printf(" Current %6.2f A  ", s.current_a);
        bar(s.current_a, rated * 2, rated, 36,
            s.current_a > rated ? RED : s.current_a > 0.9 * rated ? YEL : GRN);
        printf(" rated %.0f A \033[K\n", rated);
        printf(" Heat    %6.1f %%  ", s.thermal_pct);
        bar(s.thermal_pct, 100, -1, 36,
            s.thermal_pct > 70 ? RED : s.thermal_pct > 30 ? YEL : GRN);
        printf(" I2t budget  \033[K\n");
        printf(" State   %s%-10s%s   trip limit %.0f A, instant\033[K\n", scol,
               gg_state_str(s.state), RST, s.limits.trip_a);
        printf("\033[K\n");
        rule("AI advisor  (uid 521, priority 8, advise-only)");
        const char *acol = !s.ai_online ? RED :
                           s.ai_level == GG_ADVICE_REQUEST_TRIP ? RED :
                           s.ai_level == GG_ADVICE_WARN ? YEL : GRN;
        printf(" Status  %s%-8s%s  advice %s%-12s%s  score %5.1f   \033[K\n",
               s.ai_online ? GRN : RED, s.ai_online ? "online" : "OFFLINE",
               RST, acol, s.ai_online ? advice_word(s.ai_level) : "-", RST,
               s.ai_score);
        printf(" Says    %-*.*s\033[K\n", W - 10, W - 10,
               s.ai_online ? s.ai_reason : "- (fixed protection curves only)");
        printf(" Refused %s%u%s privileged request(s) from the AI (EPERM)%*s\033[K\n",
               s.ai_denied ? YEL : "", s.ai_denied, RST, 12, "");
        printf("\033[K\n");
        rule("Protection");
        printf(" Trips   %-4u last: %-*s\033[K\n", s.trip_count, W - 20, last_trip);
        printf(" Sampler %llu samples at %u Hz%*s\033[K\n",
               (unsigned long long)s.samples,
               s.period_us ? 1000000u / s.period_us : 0, 20, "");
        printf(" Source  %-*s\033[K\n", W - 10,
               s.source ? "UDP sensor feed" : "built-in simulator");
        fflush(stdout);

        struct timespec ts = { 0, 1000000000L / hz };
        nanosleep(&ts, NULL);
    }
}
