/*
 * sampler.c - the hard real-time part of GridGuard.
 *
 * A dedicated SCHED_FIFO thread is woken by a periodic kernel timer that
 * delivers a *pulse* to a private channel (QNX: timer_create() with a
 * SIGEV_PULSE event + MsgReceivePulse()). On every tick it:
 *   1. takes the newest current/voltage reading,
 *   2. runs the protection logic (instantaneous + inverse-time I^2*t),
 *   3. on a trip, pushes an alarm to every subscribed client with
 *      MsgDeliverEvent() - no polling anywhere in the alarm path.
 * It also measures its own tick jitter with ClockCycles(), so the demo can
 * show how deterministic the scheduling is, even under CPU load.
 *
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <math.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <sys/slog2.h>
#include "gg_internal.h"

#define PULSE_CODE_TICK (_PULSE_CODE_MINAVAIL + 1)
#define STALE_NS        (500ull * 1000000ull) /* 500 ms without data */

extern slog2_buffer_t gg_log;

uint64_t gg_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* Caller holds gg.lock. Clears a latched trip. */
void gg_reset_trip_locked(void)
{
    gg.st.state       = GG_STATE_NORMAL;
    gg.st.trip_reason = GG_TRIP_NONE;
    gg.thermal_a2s    = 0.0;
    gg.theta          = 0.0;
    gg.inject_a       = 0.0f;
    gg.ramp_a         = 0.0f;
}

/* Caller holds gg.lock. Latch a trip and notify every subscriber. */
static void trip_locked(gg_trip_reason_t why)
{
    if (gg.st.state == GG_STATE_TRIPPED)
        return; /* already latched */

    gg.st.trip_cycles = ClockCycles();
    gg.st.state       = GG_STATE_TRIPPED;
    gg.st.trip_reason = why;
    gg.st.trip_sample = gg.st.samples;
    gg.st.trip_count++;

    unsigned delivered = 0;
    for (int i = 0; i < GG_MAX_CLIENTS; i++) {
        gg_client_t *c = &gg.clients[i];
        if (!c->used)
            continue;
        /* Non-blocking: the kernel queues the client's pulse at the
         * priority the client chose when it built the sigevent. */
        if (MsgDeliverEvent(c->rcvid, &c->event) == -1) {
            slog2f(gg_log, 0, SLOG2_WARNING,
                   "MsgDeliverEvent to rcvid %ld failed: %s",
                   (long)c->rcvid, strerror(errno));
            c->used = false; /* client is gone */
        } else {
            delivered++;
        }
    }
    gg.st.clients_notified = delivered;
    gg_tripout_kick();   /* -T: a real relay opens too (no-op otherwise) */

    slog2f(gg_log, 0, SLOG2_CRITICAL,
           "TRIP %s at I=%.2f A, sample %llu, %u client(s) notified",
           gg_reason_str(why), gg.st.current_a,
           (unsigned long long)gg.st.samples, delivered);
}

/* Caller holds gg.lock. Trip on behalf of a client (the AI advisor).
 * A trip can only make the system safer, so this needs no limits check. */
void gg_request_trip_locked(gg_trip_reason_t why)
{
    trip_locked(why);
}

/* Caller holds gg.lock. One protection step of length dt seconds. */
static void protect_locked(double dt, uint64_t now_ns)
{
    const float i  = gg.raw_current_a;
    const float v  = gg.raw_voltage_v;
    const gg_limits_t *L = &gg.limits;

    gg.st.current_a = i;
    gg.st.voltage_v = v;
    gg.st.power_w   = i * v;
    gg.st.power_factor     = gg.raw_pf;
    gg.st.reading_seq      = gg.raw_seq;
    gg.st.reading_epoch_ms = gg.raw_epoch_ms;
    gg.st.limits    = *L;

    if (gg.st.state == GG_STATE_TRIPPED)
        return; /* latched until reset */

    /* Fail-safe: a protection device must not trust a silent sensor.
     * now_ns is read before we take the lock, so the UDP thread may have
     * stamped a reading slightly *after* it; only an older stamp can be
     * stale (unsigned subtraction would otherwise wrap and false-trip). */
    if (gg.source == GG_SRC_UDP && gg.raw_stamp_ns != 0 &&
        now_ns > gg.raw_stamp_ns && now_ns - gg.raw_stamp_ns > STALE_NS) {
        trip_locked(GG_TRIP_STALE);
        return;
    }

    /* 1) instantaneous (magnetic) trip */
    if (fabsf(i) >= L->trip_a) {
        trip_locked(GG_TRIP_SHORT);
        return;
    }

    /* 2a) optional: IEC 60947-4-1 trip-class-10-style thermal image.
     *     theta follows (I/Ie)^2 with time constant 200 s and trips at
     *     (1.05)^2, i.e. t = tau * ln(k^2 / (k^2 - 1.05^2)) from cold:
     *     4.3 s at 7.2 x Ie (class 10: 4-10 s), 17 s at 1.5 x Ie from hot
     *     (< 2 min), no trip at 1.05 x Ie - inside the class 10 limits
     *     (checked in tests/test_ggai_model.c). Used to compare the AI against a
     *     standard motor-protection curve instead of the short demo curve. */
    if (gg.curve == 1) {
        const double k = (double)i / L->rated_a, tau = 200.0, lim = 1.05 * 1.05;
        gg.theta += (k * k - gg.theta) * (dt / tau);
        gg.st.state = k > 1.0 ? GG_STATE_OVERLOAD : GG_STATE_NORMAL;
        gg.st.thermal_pct = (float)(100.0 * gg.theta / lim);
        if (gg.theta >= lim)
            trip_locked(GG_TRIP_OVERLOAD);
        return;
    }

    /* 2) inverse-time (thermal) trip: integrate I^2 above the rating,
     *    cool down exponentially (tau = 10 s) when below it. */
    const double i2 = (double)i * i, r2 = (double)L->rated_a * L->rated_a;
    if (i2 > r2) {
        gg.thermal_a2s += (i2 - r2) * dt;
        gg.st.state = GG_STATE_OVERLOAD;
    } else {
        gg.thermal_a2s -= gg.thermal_a2s * (dt / 10.0);
        if (gg.thermal_a2s < 1e-6)
            gg.thermal_a2s = 0.0;
        gg.st.state = GG_STATE_NORMAL;
    }
    gg.st.thermal_pct = (float)(100.0 * gg.thermal_a2s / L->i2t_limit);
    if (gg.thermal_a2s >= L->i2t_limit)
        trip_locked(GG_TRIP_OVERLOAD);
}

static void *sampler_thread(void *arg)
{
    (void)arg;
    pthread_setname_np(0, "gg-sampler");

    /* Private channel + self connection: the timer pulse goes here.
     * FIXED_PRIORITY: keep the SCHED_FIFO priority this thread was created
     * with (as root) instead of taking the pulse's priority. After
     * gridguardd drops to uid 520, procnto -P 20 would otherwise clamp the
     * pulse, and with it the sampler, to priority 19. */
    int chid = ChannelCreate(_NTO_CHF_FIXED_PRIORITY);
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (chid == -1 || coid == -1) {
        slog2f(gg_log, 0, SLOG2_ERROR, "channel setup: %s", strerror(errno));
        exit(EXIT_FAILURE);
    }

    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, gg.sampler_prio, PULSE_CODE_TICK, 0);

    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) {
        slog2f(gg_log, 0, SLOG2_ERROR, "timer_create: %s", strerror(errno));
        exit(EXIT_FAILURE);
    }
    struct itimerspec its = {
        .it_value    = { 0, (long)gg.period_us * 1000 },
        .it_interval = { 0, (long)gg.period_us * 1000 },
    };
    timer_settime(tid, 0, &its, NULL);

    const uint64_t cps      = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    const double   dt       = gg.period_us / 1e6;
    uint64_t       last_cyc = 0;

    for (;;) {
        struct _pulse p;
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1)
            continue;
        if (p.code != PULSE_CODE_TICK)
            continue;

        const uint64_t cyc = ClockCycles();
        const uint64_t now = gg_now_ns();

        pthread_mutex_lock(&gg.lock);

        /* jitter = |actual period - nominal period| */
        if (last_cyc != 0) {
            int64_t actual_us = (int64_t)((cyc - last_cyc) * 1000000ull / cps);
            int64_t j = actual_us - (int64_t)gg.period_us;
            if (j < 0) j = -j;
            gg.st.last_jitter_us = (uint32_t)j;
            /* ignore the first second while the system settles */
            if (gg.st.samples > 1000000u / gg.period_us) {
                if ((uint32_t)j > gg.st.max_jitter_us)
                    gg.st.max_jitter_us = (uint32_t)j;
                /* GridGuard's deadline: a tick must not be half a period late */
                if ((uint32_t)j > gg.period_us / 2)
                    gg.st.late_ticks++;
            }
        }
        last_cyc = cyc;

        if (gg.source == GG_SRC_SIM)
            gg_source_sim_step_locked(now);

        protect_locked(dt, now);
        /* keep a copy for GG_DCMD_GET_WAVE (read-only use by the AI) */
        gg.wave[gg.st.samples % GG_WAVE_LEN] = gg.raw_current_a;
        gg.st.samples++;

        pthread_mutex_unlock(&gg.lock);
    }
    return NULL;
}

int gg_sampler_start(void)
{
    pthread_attr_t attr;
    struct sched_param sp = { .sched_priority = gg.sampler_prio };

    pthread_attr_init(&attr);
    pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
    pthread_attr_setschedparam(&attr, &sp);

    pthread_t t;
    int rc = pthread_create(&t, &attr, sampler_thread, NULL);
    pthread_attr_destroy(&attr);
    return rc;
}
