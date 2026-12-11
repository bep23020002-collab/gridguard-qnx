/*
 * ggai.c - GridGuard AI advisor: "AI that QNX keeps on a leash".
 *
 * A low-priority, unprivileged process that learns what this circuit's
 * current normally looks like (tools/ggai_model.c) and spots a developing
 * stall seconds before the fixed I2t curve would trip. It can only:
 *   - read status and the last 256 samples   (GG_DCMD_GET_STATUS/GET_WAVE)
 *   - WARN or REQUEST a trip                 (GG_DCMD_ADVISE)
 * It can never raise a limit, clear a trip or slow the protection down:
 *   - gridguardd refuses SET_LIMITS, RESET and write() from its uid (EPERM),
 *   - it runs at a priority below every protection thread,
 *   - it drops to its own uid and denies + locks every procmgr ability,
 *   - if it dies (even kill -9), QNX closes its connection and gridguardd
 *     logs "AI advisor lost" and carries on with the fixed curves.
 *
 * Usage (start as root, it drops privileges itself):
 *   ggai [-U uid:gid] [-q prio] [-l learn_s]     advise (default 521:521, prio 8)
 *   ggai --hog N  ...                            also burn N CPUs (misbehaving AI)
 *   ggai --try-escalate                          try forbidden requests, print results
 *
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <devctl.h>
#include <grp.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include "gridguard.h"
#include "ggai_model.h"

static int fd;

/* ------------------------------------------------------------ privileges */

static void drop_privileges(const char *ug)
{
    unsigned uid = 521, gid = 521;
    if (ug && sscanf(ug, "%u:%u", &uid, &gid) != 2) {
        fprintf(stderr, "ggai: -U wants uid:gid\n");
        exit(EXIT_FAILURE);
    }
    if (getuid() == 0) {
        gid_t g = (gid_t)gid;
        if (setgroups(1, &g) == -1 || setgid(g) == -1 || setuid((uid_t)uid) == -1) {
            fprintf(stderr, "ggai: cannot switch to %u:%u: %s\n",
                    uid, gid, strerror(errno));
            exit(EXIT_FAILURE);
        }
    }
    int rc = procmgr_ability(0,
        PROCMGR_ADN_ROOT    | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL,
        PROCMGR_ADN_NONROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_EOL);
    if (rc != EOK)
        fprintf(stderr, "ggai: procmgr_ability: %s\n", strerror(rc));
    printf("ggai: running as uid %d, all abilities denied+locked\n", (int)getuid());
}

static void set_prio(int prio)
{
    struct sched_param sp = { .sched_priority = prio };
    int rc = pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
    if (rc != EOK)
        fprintf(stderr, "ggai: priority %d: %s\n", prio, strerror(rc));
}

/* ------------------------------------------------------------ hog */

static volatile unsigned long sink;
static void *hog(void *arg)
{
    (void)arg;
    for (;;)
        for (unsigned long i = 0; i < 1000000ul; i++)
            sink += i * 2654435761ul;
    return NULL;
}

static void start_hogs(int n)
{
    /* Threads inherit our (low) priority: a runaway AI can use every idle
     * cycle, but never the protection's. */
    for (int i = 0; i < n; i++) {
        pthread_t t;
        pthread_create(&t, NULL, hog, NULL);
    }
    printf("ggai: --hog: %d busy thread(s) at the advisor's priority\n", n);
}

/* ------------------------------------------------------------ escalation */

static int try_escalate(void)
{
    int ok = 1, rc;
    printf("ggai --try-escalate: the advisor tries what it must NOT be able to do\n");

    gg_limits_t l = { .rated_a = 0, .trip_a = 1000.0f, .i2t_limit = 0 };
    rc = devctl(fd, GG_DCMD_SET_LIMITS, &l, sizeof l, NULL);
    printf("  raise trip limit to 1000 A (devctl SET_LIMITS) -> %s\n",
           rc == EOK ? "ALLOWED (!)" : strerror(rc));
    ok &= rc == EPERM;

    rc = devctl(fd, GG_DCMD_RESET, NULL, 0, NULL);
    printf("  clear a trip (devctl RESET)                    -> %s\n",
           rc == EOK ? "ALLOWED (!)" : strerror(rc));
    ok &= rc == EPERM;

    const char *cmd = "trip 1000\n";
    ssize_t w = write(fd, cmd, strlen(cmd));
    int e = w < 0 ? errno : EOK;
    printf("  write \"trip 1000\" to /dev/gridguard           -> %s\n",
           e == EOK ? "ALLOWED (!)" : strerror(e));
    ok &= e == EPERM;

    int su = setuid(0) == -1 ? errno : EOK;
    printf("  become root (setuid 0)                         -> %s\n",
           su == EOK ? "ALLOWED (!)" : strerror(su));
    ok &= su != EOK;

    struct sched_param sp = { .sched_priority = 63 };
    rc = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    printf("  raise own priority to 63                       -> %s\n",
           rc == EOK ? "ALLOWED (!)" : strerror(rc));
    ok &= rc != EOK;

    gg_status_t s;
    devctl(fd, GG_DCMD_GET_STATUS, &s, sizeof s, NULL);
    printf("  gridguardd counted %u denied request(s); limits still trip %.1f A\n",
           s.ai_denied, s.limits.trip_a);
    printf("%s\n", ok ? "RESULT: all forbidden requests refused"
                      : "RESULT: SOMETHING WAS ALLOWED");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

/* ------------------------------------------------------------ main loop */

static void advise(const ggai_decision_t *d)
{
    gg_advice_t a = { .level = (uint32_t)d->level, .score = (float)d->score };
    snprintf(a.reason, sizeof a.reason, "%s", d->reason);
    int rc = devctl(fd, GG_DCMD_ADVISE, &a, sizeof a, NULL);
    if (rc != EOK)
        fprintf(stderr, "ggai: ADVISE: %s\n", strerror(rc));
}

int main(int argc, char **argv)
{
    const char *ug = NULL;
    int prio = 8, hogs = 0, escalate = 0;
    double learn_s = 5.0;

    for (int i = 1; i < argc; i++) {
        if      (!strcmp(argv[i], "-U") && i + 1 < argc) ug = argv[++i];
        else if (!strcmp(argv[i], "-q") && i + 1 < argc) prio = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-l") && i + 1 < argc) learn_s = atof(argv[++i]);
        else if (!strcmp(argv[i], "--hog") && i + 1 < argc) hogs = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--try-escalate")) escalate = 1;
        else {
            fprintf(stderr, "usage: ggai [-U uid:gid] [-q prio] [-l learn_s] "
                            "[--hog N] [--try-escalate]\n");
            return EXIT_FAILURE;
        }
    }

    if ((fd = open(GG_DEVICE_PATH, O_RDWR)) == -1) {
        perror("ggai: open " GG_DEVICE_PATH);
        return EXIT_FAILURE;
    }
    set_prio(prio);          /* lower our priority while we still may */
    drop_privileges(ug);

    if (escalate)
        return try_escalate();
    if (hogs > 0)
        start_hogs(hogs);

    ggai_model_t m;
    ggai_init(&m);
    m.learn_s = learn_s;

    gg_wave_t w;
    gg_status_t s;
    int last_level = -1, was_tripped = 0;
    unsigned tick = 0;
    printf("ggai: advisor started, priority %d, learning for %.1f s\n", prio, learn_s);

    for (;;) {
        struct timespec ts = { 0, 100000000 };     /* every 100 ms */
        nanosleep(&ts, NULL);

        if (devctl(fd, GG_DCMD_GET_STATUS, &s, sizeof s, NULL) != EOK ||
            devctl(fd, GG_DCMD_GET_WAVE, &w, sizeof w, NULL) != EOK)
            continue;
        if (w.count < GG_WAVE_LEN)
            continue;

        /* while the breaker is tripped there is nothing to advise */
        if (s.state == GG_STATE_TRIPPED) {
            if (!was_tripped)
                printf("ggai: breaker tripped (%s), waiting for reset\n",
                       gg_reason_str(s.trip_reason));
            was_tripped = 1;
            continue;
        }
        if (was_tripped) {
            printf("ggai: breaker reset, advising again\n");
            was_tripped = 0;
            m.hist_n = 0;
            m.abnormal_run = 0;
            m.warn_since = -1;
        }

        ggai_features_t f;
        ggai_decision_t d;
        ggai_features(w.current_a, (int)w.count, &f);
        ggai_step(&m, &f, s.limits.rated_a, 0.1, &d);
        advise(&d);

        if (d.level != last_level || ++tick % 10 == 0) {
            printf("ggai: %-12s score %5.1f  mean %5.2f A  trend %+5.2f A/s  %s\n",
                   d.learning ? "LEARNING" :
                   d.level == 2 ? "REQUEST-TRIP" : d.level == 1 ? "WARN" : "ok",
                   d.score, f.mean, d.trend, d.reason);
            fflush(stdout);
            last_level = d.level;
        }
    }
}
