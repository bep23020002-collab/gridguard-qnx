/*
 * ggmon.c - GridGuard monitor + "relay controller" client.
 *
 * Shows the event-driven alarm path that QNX makes cheap:
 *   - it builds a pulse sigevent aimed at its own channel,
 *   - registers it with the kernel (MsgRegisterEvent) and hands it to
 *     gridguardd with devctl(GG_DCMD_ARM_ALARM),
 *   - then simply blocks in MsgReceivePulse(). When the sampler detects a
 *     fault it calls MsgDeliverEvent() and we wake up at our own priority.
 * The time from fault detection (sampler) to relay action (here) is
 * measured with ClockCycles() and printed.
 *
 * Modes:
 *   ggmon            live status line + alarm banner (Ctrl-C to quit)
 *   ggmon -b N       benchmark: N x (reset, inject short, wait alarm)
 *                    and print min/avg/max alarm latency
 * Options: -q prio  (relay thread priority, default 60)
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
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include "gridguard.h"

#define PULSE_ALARM (_PULSE_CODE_MINAVAIL + 1)
#define PULSE_TICK  (_PULSE_CODE_MINAVAIL + 2)

static int      fd;
static uint64_t cps;

static int get_status(gg_status_t *s)
{
    int rc = devctl(fd, GG_DCMD_GET_STATUS, s, sizeof *s, NULL);
    if (rc != EOK) {
        fprintf(stderr, "devctl GET_STATUS: %s\n", strerror(rc));
        return -1;
    }
    return 0;
}

static void send_cmd(const char *cmd)
{
    if (write(fd, cmd, strlen(cmd)) == -1)
        perror("write");
}

static double cycles_to_us(uint64_t c) { return (double)c * 1e6 / (double)cps; }

int main(int argc, char **argv)
{
    int prio = 60, bench = 0, wait_s = 0, opt;
    while ((opt = getopt(argc, argv, "b:q:W:")) != -1) {
        switch (opt) {
        case 'b': bench  = atoi(optarg); break;
        case 'q': prio   = atoi(optarg); break;
        case 'W': wait_s = atoi(optarg); break;
        default:
            fprintf(stderr, "usage: %s [-b rounds] [-q prio] [-W secs]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }

    cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;

    if ((fd = open(GG_DEVICE_PATH, O_RDWR)) == -1) {
        perror("open " GG_DEVICE_PATH " (is gridguardd running?)");
        return EXIT_FAILURE;
    }

    /* Run the relay logic as a real-time thread. */
    struct sched_param sp = { .sched_priority = prio };
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != EOK)
        fprintf(stderr, "warning: could not set SCHED_FIFO %d\n", prio);

    /* Our own channel; both the alarm and the UI tick arrive here. */
    int chid = ChannelCreate(0);
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);

    struct sigevent alarm_ev;
    SIGEV_PULSE_INIT(&alarm_ev, coid, prio, PULSE_ALARM, 0);
    /* Registered events: the kernel validates that the server may only
     * deliver exactly this event to us (QNX 7.1+/8.0 security model). */
    if (MsgRegisterEvent(&alarm_ev, fd) == -1)
        fprintf(stderr, "warning: MsgRegisterEvent: %s\n", strerror(errno));

    int rc = devctl(fd, GG_DCMD_ARM_ALARM, &alarm_ev, sizeof alarm_ev, NULL);
    if (rc != EOK) {
        fprintf(stderr, "devctl ARM_ALARM: %s\n", strerror(rc));
        return EXIT_FAILURE;
    }

    /* ---------------------------------------------------- wait for a trip */
    if (wait_s > 0) {
        /* Used by the test scripts: start a scenario, then measure how long
         * until the breaker trips, and why. */
        uint64_t t0 = ClockCycles();
        struct _pulse p;
        uint64_t timeout = (uint64_t)wait_s * 1000000000ull;
        TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &timeout, NULL);
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1) {
            printf("no trip within %d s\n", wait_s);
            return 2;
        }
        uint64_t now = ClockCycles();
        gg_status_t s;
        get_status(&s);
        printf("TRIP after %.2f s: %s at I=%.2f A (detect -> relay %.1f us)\n",
               cycles_to_us(now - t0) / 1e6, gg_reason_str(s.trip_reason),
               s.current_a, cycles_to_us(now - s.trip_cycles));
        return 0;
    }

    /* ---------------------------------------------------- benchmark */
    if (bench > 0) {
        double min = 1e12, max = 0, sum = 0;
        double fmin = 1e12, fmax = 0, fsum = 0;  /* fault injected -> relay */
        int got = 0, missed = 0;
        gg_status_t s;
        printf("benchmark: %d forced short-circuit trips, relay prio %d\n",
               bench, prio);
        for (int i = 0; i < bench; i++) {
            /* drop a late alarm from a previous round, if any */
            for (;;) {
                struct _pulse old;
                uint64_t zero = 0;
                TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL,
                             &zero, NULL);
                if (MsgReceivePulse(chid, &old, sizeof old, NULL) == -1)
                    break;
            }
            send_cmd("reset");
            uint64_t t_fault = ClockCycles();
            send_cmd("inject 40 20"); /* 40 A for 20 ms -> instant trip */

            struct _pulse p;
            uint64_t timeout = 2000000000ull; /* 2 s safety timeout */
            TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL,
                         &timeout, NULL);
            if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1) {
                /* the 20 ms fault came and went without a trip */
                fprintf(stderr, "round %d: MISSED - no alarm (%s)\n", i,
                        strerror(errno));
                missed++;
                continue;
            }
            uint64_t now = ClockCycles();
            if (p.code != PULSE_ALARM || get_status(&s) != 0)
                continue;

            double us = cycles_to_us(now - s.trip_cycles);
            if (us < min) min = us;
            if (us > max) max = us;
            sum += us;
            double fus = cycles_to_us(now - t_fault);
            if (fus < fmin) fmin = fus;
            if (fus > fmax) fmax = fus;
            fsum += fus;
            got++;
            usleep(30000); /* let the injected fault end */
        }
        get_status(&s);
        if (got == 0) got = 1, min = max = fmin = fmax = 0; /* avoid /0 */
        printf("alarms received: %d of %d (%d MISSED)\n",
               bench - missed, bench, missed);
        printf("alarm latency (fault detected -> relay thread running):\n"
               "  min %.1f us   avg %.1f us   max %.1f us\n",
               min, sum / got, max);
        printf("end to end (fault injected -> relay thread running):\n"
               "  min %.1f us   avg %.1f us   max %.1f us\n",
               fmin, fsum / got, fmax);
        printf("sampler: %llu samples, max tick jitter %u us\n",
               (unsigned long long)s.samples, s.max_jitter_us);
        send_cmd("reset");
        return EXIT_SUCCESS;
    }

    /* ---------------------------------------------------- live monitor */
    struct sigevent tick_ev;
    SIGEV_PULSE_INIT(&tick_ev, coid, 10, PULSE_TICK, 0); /* low prio UI */
    timer_t tid;
    timer_create(CLOCK_MONOTONIC, &tick_ev, &tid);
    struct itimerspec its = { { 0, 200000000 }, { 0, 200000000 } }; /* 5 Hz */
    timer_settime(tid, 0, &its, NULL);

    printf("ggmon: armed on %s (relay prio %d). Ctrl-C to quit.\n",
           GG_DEVICE_PATH, prio);

    for (;;) {
        struct _pulse p;
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1)
            continue;
        uint64_t now = ClockCycles();
        gg_status_t s;
        if (get_status(&s) != 0)
            continue;

        if (p.code == PULSE_ALARM) {
            /* This is where a real system would drive the relay GPIO. */
            printf("\n\n  *** RELAY OPEN ***  %s at %.2f A  "
                   "(detect -> relay %.1f us)\n\n",
                   gg_reason_str(s.trip_reason), s.current_a,
                   cycles_to_us(now - s.trip_cycles));
            fflush(stdout);
        } else if (p.code == PULSE_TICK) {
            printf("\r%-8s I=%6.2f A  V=%6.1f V  P=%7.1f W  "
                   "heat=%5.1f%%  jitter=%3u/%3u us   ",
                   gg_state_str(s.state), s.current_a, s.voltage_v,
                   s.power_w, s.thermal_pct,
                   s.last_jitter_us, s.max_jitter_us);
            fflush(stdout);
        }
    }
}
