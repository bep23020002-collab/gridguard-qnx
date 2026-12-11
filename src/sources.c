/*
 * sources.c - where current/voltage readings come from.
 *
 *  sim : built-in load model (household load + fault injection), stepped
 *        by the sampler thread itself so the timing is exact.
 *  udp : an ESP32 (the original GridGuard node, e.g. with an INA219/ACS712)
 *        sends "V,I\n" text datagrams; a receiver thread stores the newest
 *        value. If packets stop, the sampler trips with SENSOR-STALE.
 *
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/slog2.h>
#include "gg_internal.h"

extern slog2_buffer_t gg_log;

/* ---------------------------------------------------------------- sim */

void gg_source_sim_step_locked(uint64_t now_ns)
{
    const double t = now_ns / 1e9;

    /* A fridge-like base load with slow swing plus a little noise. */
    double i = 2.0 + 0.4 * sin(2.0 * M_PI * 0.2 * t)
                   + 0.05 * ((double)rand() / RAND_MAX - 0.5);
    double v = 240.0 + 2.0 * sin(2.0 * M_PI * 0.05 * t);

    /* "ramp": a load that keeps growing, like a motor slowly jamming.
     * Rises linearly to ramp_a, then stays there until reset. */
    if (gg.ramp_a != 0.0f && now_ns >= gg.ramp_start_ns) {
        double f = gg.ramp_dur_ns
                 ? (double)(now_ns - gg.ramp_start_ns) / gg.ramp_dur_ns : 1.0;
        i += gg.ramp_a * (f > 1.0 ? 1.0 : f);
    }

    if (gg.inject_a != 0.0f) {
        if (now_ns < gg.inject_until_ns)
            i += gg.inject_a;
        else
            gg.inject_a = 0.0f;
    }

    gg.raw_current_a = (float)i;
    gg.raw_voltage_v = (float)v;
    gg.raw_stamp_ns  = now_ns;
}

/* ---------------------------------------------------------------- udp */

static void *udp_thread(void *arg)
{
    (void)arg;
    pthread_setname_np(0, "gg-udp");

    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == -1) {
        slog2f(gg_log, 0, SLOG2_ERROR, "socket: %s", strerror(errno));
        return NULL;
    }
    struct sockaddr_in a = { 0 };
    a.sin_family      = AF_INET;
    a.sin_port        = htons((uint16_t)gg.udp_port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (struct sockaddr *)&a, sizeof a) == -1) {
        slog2f(gg_log, 0, SLOG2_ERROR, "bind udp %d: %s",
               gg.udp_port, strerror(errno));
        close(s);
        return NULL;
    }
    slog2f(gg_log, 0, SLOG2_INFO, "listening for sensor data on udp/%d",
           gg.udp_port);

    char buf[128];
    for (;;) {
        ssize_t n = recv(s, buf, sizeof buf - 1, 0);
        if (n <= 0)
            continue;
        buf[n] = '\0';

        /* "V,I" (ESP32 node) or "V,I,PF,epoch_ms" (tools/replay_csv.py,
         * which replays real readings exported from the GridGuard
         * dashboard). Repeated packets of the same reading keep the
         * stale-sensor watchdog fed; reading_seq only moves when the
         * epoch changes, so the AI sees each reading once. */
        float v, i, pf = 0;
        long long epoch = 0;
        int nf = sscanf(buf, "%f,%f,%f,%lld", &v, &i, &pf, &epoch);
        if (nf < 2)
            continue;

        pthread_mutex_lock(&gg.lock);
        gg.raw_voltage_v = v;
        gg.raw_current_a = i;
        gg.raw_stamp_ns  = gg_now_ns();
        if (nf >= 3)
            gg.raw_pf = pf;
        if (nf >= 4 && epoch != gg.raw_epoch_ms) {
            gg.raw_epoch_ms = epoch;
            gg.raw_seq++;
        }
        pthread_mutex_unlock(&gg.lock);
    }
    return NULL;
}

int gg_source_start(void)
{
    if (gg.source != GG_SRC_UDP)
        return 0; /* sim needs no thread */

    pthread_t t;
    return pthread_create(&t, NULL, udp_thread, NULL);
}
