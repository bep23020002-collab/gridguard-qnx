/*
 * test_ggai_model.c - host unit tests for the AI advisor's model.
 *
 * Replays the same load the gridguardd simulator produces (src/sources.c:
 * 2.0 A + 0.4 A sine at 0.2 Hz + noise, 1 kHz), feeds it to ggai_model in
 * 256-sample windows every 100 ms exactly like tools/ggai.c, and runs the
 * driver's own I2t rule (src/sampler.c) alongside, so we can check that the
 * advisor only ever makes the breaker trip EARLIER, and never on normal load.
 *
 *   make test        (builds with the host compiler and runs)
 *
 * SPDX-License-Identifier: MIT
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../tools/ggai_model.h"

#define FS        1000.0      /* sampler rate */
#define WIN       256         /* GG_WAVE_LEN  */
#define STEP      100         /* ggai polls every 100 ms */
#define RATED     5.0
#define TRIP_A    15.0
#define I2T_LIMIT 50.0

typedef double (*extra_fn)(double t);

typedef struct {
    double ai_trip_t;    /* first REQUEST_TRIP, -1 = never        */
    double ai_warn_t;    /* first WARN, -1 = never                */
    double i2t_trip_t;   /* driver's own trip (I2t/instant), -1   */
    double max_score;
} result_t;

static int failures;
#define CHECK(cond, ...) do { if (cond) { printf("  ok   "); } \
    else { printf("  FAIL "); failures++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static unsigned rng = 12345;
static double noise(void)
{
    rng = rng * 1103515245u + 12345u;
    return ((rng >> 8) & 0xffff) / 65535.0 - 0.5;
}

/* run `secs` seconds of load = base + extra(t) */
static result_t run(double secs, extra_fn extra)
{
    static float ring[WIN];
    ggai_model_t m;
    ggai_init(&m);
    result_t r = { -1, -1, -1, 0 };
    double thermal = 0;
    long n = (long)(secs * FS);

    for (long k = 0; k < n; k++) {
        double t = k / FS;
        double i = 2.0 + 0.4 * sin(2 * M_PI * 0.2 * t) + 0.05 * noise();
        if (extra) i += extra(t);
        ring[k % WIN] = (float)i;

        /* the driver's protection (same rule as protect_locked) */
        if (r.i2t_trip_t < 0) {
            if (fabs(i) >= TRIP_A) {
                r.i2t_trip_t = t;
            } else {
                double i2 = i * i, r2 = RATED * RATED;
                if (i2 > r2) thermal += (i2 - r2) / FS;
                else         thermal -= thermal * (1.0 / FS / 10.0);
                if (thermal >= I2T_LIMIT) r.i2t_trip_t = t;
            }
        }

        /* the advisor, every 100 ms, on the newest 256 samples */
        if (k >= WIN && k % STEP == 0) {
            float w[WIN];
            for (int j = 0; j < WIN; j++)
                w[j] = ring[(k + 1 + j) % WIN];
            ggai_features_t f;
            ggai_decision_t d;
            ggai_features(w, WIN, &f);
            ggai_step(&m, &f, RATED, STEP / FS, &d);
            if (!d.learning && d.score > r.max_score) r.max_score = d.score;
            if (d.level >= 1 && r.ai_warn_t < 0) r.ai_warn_t = t;
            if (d.level == 2 && r.ai_trip_t < 0) r.ai_trip_t = t;
        }
    }
    return r;
}

static double none(double t)   { (void)t; return 0; }
static double ramp(double t)   { return t < 20 ? 0 : 4.0 * fmin(1.0, (t - 20) / 10.0); }
static double slow_ramp(double t) { return t < 20 ? 0 : 4.0 * fmin(1.0, (t - 20) / 30.0); }
static double step35(double t) { return t >= 20 ? 1.5 : 0; }   /* -> ~3.5 A */
static double step40(double t) { return t >= 20 ? 2.0 : 0; }   /* -> ~4.0 A */
static double step47(double t) { return t >= 20 ? 2.7 : 0; }   /* -> ~4.7 A */
static double spike(double t)  { return (t >= 20 && t < 20.05) ? 20.0 : 0; }
static double inrush(double t) { return (t >= 20 && t < 20.2) ? 6.0 : 0; }

int main(void)
{
    result_t r;

    printf("normal load, 10 minutes\n");
    r = run(600, none);
    CHECK(r.ai_warn_t < 0, "no warning on normal load (max score %.2f)", r.max_score);
    CHECK(r.ai_trip_t < 0, "no AI trip on normal load");
    CHECK(r.i2t_trip_t < 0, "driver does not trip on normal load");

    printf("motor jamming: +4 A over 10 s (ends near 6 A on a 5 A circuit)\n");
    r = run(60, ramp);
    printf("       AI warn %.2f s, AI trip %.2f s, I2t trip %.2f s\n",
           r.ai_warn_t, r.ai_trip_t, r.i2t_trip_t);
    CHECK(r.ai_trip_t > 20, "AI trip happens after the jam starts");
    CHECK(r.i2t_trip_t > 0, "fixed I2t curve also trips (fallback works)");
    CHECK(r.ai_trip_t > 0 && r.ai_trip_t < r.i2t_trip_t - 3.0,
          "AI asks for the trip >3 s before I2t (%.1f s earlier)",
          r.i2t_trip_t - r.ai_trip_t);
    CHECK(r.ai_warn_t > 0 && r.ai_warn_t < r.ai_trip_t, "AI warns before it asks to trip");

    printf("slow jam: +4 A over 30 s\n");
    r = run(90, slow_ramp);
    printf("       AI trip %.2f s, I2t trip %.2f s\n", r.ai_trip_t, r.i2t_trip_t);
    CHECK(r.ai_trip_t > 0 && r.ai_trip_t < r.i2t_trip_t, "AI still earlier than I2t");

    printf("an appliance switches on: step to ~3.5 A and stays\n");
    r = run(60, step35);
    CHECK(r.ai_trip_t < 0, "steady higher load: no AI trip (warn at %.2f s is fine)", r.ai_warn_t);

    printf("step to ~4.0 A (80%% of rating) and stays\n");
    r = run(60, step40);
    CHECK(r.ai_warn_t > 0, "AI warns about the unusual load (%.2f s)", r.ai_warn_t);
    CHECK(r.ai_trip_t < 0, "below 90%% of rating: warning only, no AI trip");

    printf("sudden jump from ~2 A to ~4.7 A (94%% of rating) - jam signature\n");
    r = run(60, step47);
    CHECK(r.i2t_trip_t < 0, "fixed curves never trip (still below the rating)");
    CHECK(r.ai_trip_t > 20 && r.ai_trip_t < 26,
          "by design the AI trips: abnormal, at >=90%% of rating, rising (%.2f s)",
          r.ai_trip_t);

    printf("50 ms 20 A spike (short circuit)\n");
    r = run(40, spike);
    CHECK(r.i2t_trip_t > 0 && r.i2t_trip_t < 20.01, "driver trips instantly (%.3f s)", r.i2t_trip_t);
    CHECK(r.ai_trip_t < 0, "AI does not need to act: the hard limit already did");

    printf("200 ms motor inrush (+6 A)\n");
    r = run(40, inrush);
    CHECK(r.ai_trip_t < 0, "inrush transient: no AI trip");
    CHECK(r.i2t_trip_t < 0, "inrush transient: no driver trip either");

    printf("the class-10 style thermal image meets the IEC 60947-4-1 trip class 10 limits\n");
    {
        /* 7.2 x Ie from cold: 4 s < t <= 10 s; 1.5 x Ie from hot (after
         * running at Ie): t < 2 min; 1.05 x Ie from cold: no trip within 2 h */
        double k_tests[3] = { 7.2, 1.5, 1.05 }, start[3] = { 0, 1.0, 0 };
        double tt[3];
        for (int n = 0; n < 3; n++) {
            double theta = start[n], t = 0, k = k_tests[n];
            while (t < 7200.0 && theta < 1.05 * 1.05) { theta += (k * k - theta) * (0.001 / 200.0); t += 0.001; }
            tt[n] = t;
        }
        CHECK(tt[0] > 4.0 && tt[0] <= 10.0, "7.2 x Ie (cold) trips in %.1f s (class 10: 4-10 s)", tt[0]);
        CHECK(tt[1] < 120.0, "1.5 x Ie (hot) trips in %.1f s (class 10: < 2 min)", tt[1]);
        CHECK(tt[2] >= 7200.0, "1.05 x Ie (cold) does not trip within 2 h");
    }
    printf("same jam, compared with an IEC class-10 style thermal image (tau 200 s)\n");
    {
        double theta = 0, t_c10 = -1;
        for (long k = 0; k < (long)(900 * FS); k++) {
            double t = k / FS;
            double i = 2.0 + 0.4 * sin(2 * M_PI * 0.2 * t) + ramp(t);
            double x = i / RATED;
            theta += (x * x - theta) * (1.0 / FS / 200.0);
            if (theta >= 1.05 * 1.05) { t_c10 = t; break; }
        }
        r = run(60, ramp);
        printf("       AI trip %.2f s after the jam, class-10 trip %.1f s after the jam\n",
               r.ai_trip_t - 20, t_c10 - 20);
        CHECK(t_c10 > 0 && r.ai_trip_t > 0 && t_c10 - r.ai_trip_t > 60,
              "AI is more than a minute ahead of a standard class-10 curve (%.0f s)",
              t_c10 - r.ai_trip_t);
    }

    printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED",
           failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
