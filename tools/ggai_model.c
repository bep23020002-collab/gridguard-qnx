/*
 * ggai_model.c - see ggai_model.h. Portable C99, no QNX dependencies.
 *
 * SPDX-License-Identifier: MIT
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "ggai_model.h"

/* Lower bounds for the learned spread, so a very steady load does not turn
 * every tiny wobble into a huge z-score. */
#define SIGMA_MEAN_MIN   0.05   /* A */
#define SIGMA_RIP_MIN    0.01   /* A */
#define ADAPT_ALPHA      0.002  /* slow drift tracking while normal */

void ggai_init(ggai_model_t *m)
{
    memset(m, 0, sizeof *m);
    m->learn_s     = 5.0;
    m->warn_z      = 4.0;
    m->warn_hold   = 3;
    m->trip_hold_s = 0.5;
    m->min_trend   = 0.05;
    m->trip_frac   = 0.9;
    m->warn_since  = -1.0;
}

void ggai_features(const float *x, int n, ggai_features_t *f)
{
    double sum = 0, sq = 0;
    for (int i = 0; i < n; i++) {
        sum += x[i];
        sq  += (double)x[i] * x[i];
    }
    f->mean = n ? sum / n : 0;
    double var = n ? sq / n - f->mean * f->mean : 0;
    f->ripple = var > 0 ? sqrt(var) : 0;
}

static void welford(long n, double *mean, double *m2, double x)
{
    double d = x - *mean;
    *mean += d / n;
    *m2   += d * (x - *mean);
}

/* Least-squares slope of the recent window means, in A per window. */
static double slope(const double *h, int n)
{
    if (n < 3)
        return 0;
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (int i = 0; i < n; i++) {
        sx += i; sy += h[i]; sxx += (double)i * i; sxy += i * h[i];
    }
    double den = n * sxx - sx * sx;
    return den != 0 ? (n * sxy - sx * sy) / den : 0;
}

void ggai_step(ggai_model_t *m, const ggai_features_t *f, double rated_a,
               double dt, ggai_decision_t *d)
{
    memset(d, 0, sizeof *d);
    m->t += dt;

    /* trend history (oldest first) */
    if (m->hist_n < GGAI_TREND_LEN) {
        m->hist[m->hist_n++] = f->mean;
    } else {
        memmove(m->hist, m->hist + 1, (GGAI_TREND_LEN - 1) * sizeof m->hist[0]);
        m->hist[GGAI_TREND_LEN - 1] = f->mean;
    }
    d->trend = dt > 0 ? slope(m->hist, m->hist_n) / dt : 0;
    d->eta_s = (d->trend > m->min_trend && f->mean < rated_a)
             ? (rated_a - f->mean) / d->trend : -1;

    /* 1) learning phase: what does normal look like on this circuit? */
    if (m->t < m->learn_s) {
        m->n++;
        welford(m->n, &m->m_mean, &m->s_mean, f->mean);
        welford(m->n, &m->m_rip,  &m->s_rip,  f->ripple);
        d->learning = 1;
        snprintf(d->reason, sizeof d->reason, "learning normal load %.1f/%.1fs",
                 m->t, m->learn_s);
        return;
    }

    /* 2) how unusual is this window? (one-sided for the mean: only a
     *    HIGHER current is a protection concern) */
    double sd_mean = m->n > 1 ? sqrt(m->s_mean / (m->n - 1)) : 0;
    double sd_rip  = m->n > 1 ? sqrt(m->s_rip  / (m->n - 1)) : 0;
    if (sd_mean < SIGMA_MEAN_MIN) sd_mean = SIGMA_MEAN_MIN;
    if (sd_rip  < SIGMA_RIP_MIN)  sd_rip  = SIGMA_RIP_MIN;
    double z_mean = (f->mean - m->m_mean) / sd_mean;
    double z_rip  = fabs(f->ripple - m->m_rip) / sd_rip;
    if (z_mean < 0) z_mean = 0;
    d->score = z_mean > z_rip ? z_mean : z_rip;

    int abnormal = d->score >= m->warn_z;
    m->abnormal_run = abnormal ? m->abnormal_run + 1 : 0;

    /* slowly follow normal drift, never learn from abnormal windows */
    if (d->score < 2.0) {
        m->m_mean += ADAPT_ALPHA * (f->mean   - m->m_mean);
        m->m_rip  += ADAPT_ALPHA * (f->ripple - m->m_rip);
    }

    if (m->abnormal_run >= m->warn_hold) {
        if (m->warn_since < 0)
            m->warn_since = m->t;
    } else if (!abnormal) {
        m->warn_since = -1;
    }

    if (m->warn_since < 0) {
        d->level = 0;
        snprintf(d->reason, sizeof d->reason, "normal (%.2f A)", f->mean);
        return;
    }

    /* 3) WARN: abnormal for this load. Escalate to REQUEST_TRIP only for a
     *    developing stall: abnormal for trip_hold_s, still rising, and
     *    already at >= trip_frac of the rating. Below that, an unusual load
     *    only ever gets a warning (with an estimate of when it would reach
     *    the rating). */
    d->level = 1;
    /* "still rising" needs both the 1.5 s trend and the last 0.5 s to go
     * up, so a one-off step (an appliance switching on) does not count. */
    int k = m->hist_n < 5 ? m->hist_n : 5;
    double recent = dt > 0 ? slope(m->hist + m->hist_n - k, k) / dt : 0;
    int rising = d->trend > m->min_trend && recent > m->min_trend;
    int near   = f->mean >= m->trip_frac * rated_a;
    if (m->t - m->warn_since >= m->trip_hold_s && rising && near) {
        d->level = 2;
        snprintf(d->reason, sizeof d->reason, "stall developing %.2fA +%.2fA/s",
                 f->mean, d->trend);
    } else if (rising && d->eta_s >= 0) {
        snprintf(d->reason, sizeof d->reason, "abnormal rise, rated in %.1fs",
                 d->eta_s);
    } else {
        snprintf(d->reason, sizeof d->reason, "unusual load %.2fA (z %.1f)",
                 f->mean, d->score);
    }
}
