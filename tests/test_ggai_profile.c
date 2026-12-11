/*
 * test_ggai_profile.c - checks that the C profile model (used by ggai on
 * QNX) gives the same scores and decisions as tools/train_ggai.py, using
 * the vectors the training script wrote (tests/profile_vectors.csv:
 * held-out data with a SYNTHETIC overload ramp).
 *
 *   make test
 *
 * SPDX-License-Identifier: MIT
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../tools/ggai_profile.h"

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "tests/profile_vectors.csv";
    FILE *f = fopen(path, "r");
    if (!f) { perror(path); return 1; }
    char line[256];
    if (!fgets(line, sizeof line, f)) return 1;            /* header */

    ggai_rstate_t st;
    ggai_rstate_init(&st);
    long n = 0, score_bad = 0, level_bad = 0, warn = 0, trip = 0;
    double worst = 0;
    while (fgets(line, sizeof line, f)) {
        long long t; float i, v, pf; double score; int level;
        if (sscanf(line, "%lld,%f,%f,%f,%lf,%d", &t, &i, &v, &pf, &score, &level) != 6)
            continue;
        ggai_rdecision_t d;
        ggai_reading_step(&GGAI_PROFILE, &st, t, i, v, pf, &d);
        double err = fabs(d.score - score);
        double tol = 1e-3 + 1e-3 * fabs(score);            /* float vs double */
        if (err > worst) worst = err;
        if (err > tol) score_bad++;
        /* a decision may only differ where the score sits on the threshold */
        if (d.level != level && fabs(score - GGAI_PROFILE.warn_k) > 0.01)
            level_bad++;
        warn += d.level >= 1; trip += d.level == 2;
        n++;
    }
    fclose(f);
    printf("profile '%s': %ld vectors, worst score diff %.2g, "
           "%ld score / %ld decision mismatches, %ld warn, %ld trip-request readings\n",
           GGAI_PROFILE.label, n, worst, score_bad, level_bad, warn, trip);
    int ok = n > 100 && score_bad == 0 && level_bad == 0 && trip > 0;
    printf("%s\n", ok ? "C MODEL MATCHES PYTHON" : "MISMATCH");
    return ok ? 0 : 1;
}
