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
        if (abnormal)      /* not yet held for warn_hold windows */
            snprintf(d->reason, sizeof d->reason, "abnormal (z %.1f), confirming",
                     d->score);
        else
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

/* ===================================================================== */
/* Profile mode: keep in step with tools/train_ggai.py                   */

#define R_WIN_MS   300000LL
#define R_MED_N    5
#define R_RISE_N   6
#define R_PF_MIN_I 0.5f
#define R_HOLD_N   3
#define R_TRIP_FRAC 0.9f

void ggai_rstate_init(ggai_rstate_t *s)
{
    memset(s, 0, sizeof *s);
}

static double median_n(const float *x, int n)
{
    float a[R_MED_N];
    for (int k = 0; k < n; k++) a[k] = x[k];
    for (int k = 1; k < n; k++)                 /* insertion sort */
        for (int j = k; j > 0 && a[j - 1] > a[j]; j--) {
            float t = a[j]; a[j] = a[j - 1]; a[j - 1] = t;
        }
    return n % 2 ? a[n / 2] : 0.5 * (a[n / 2 - 1] + a[n / 2]);
}

void ggai_reading_step(const ggai_profile_t *p, ggai_rstate_t *s,
                       long long epoch_ms, float i, float v, float pf,
                       ggai_rdecision_t *d)
{
    memset(d, 0, sizeof *d);
    int k = s->n % GGAI_R_RING;
    s->t[k] = epoch_ms; s->i[k] = i; s->v[k] = v; s->pf[k] = pf;

    /* 5-minute rolling mean of the current */
    double sum = 0; int cnt = 0;
    for (int j = 0; j < GGAI_R_RING && j <= s->n; j++) {
        int idx = (s->n - j) % GGAI_R_RING;
        if (s->t[idx] < epoch_ms - R_WIN_MS) break;
        sum += s->i[idx]; cnt++;
    }
    double mean5 = sum / cnt;
    s->mean5[k] = (float)mean5;

    /* medians of the last 5 readings (newest first is fine for a median) */
    float vb[R_MED_N], pb[R_MED_N];
    int m = s->n + 1 < R_MED_N ? s->n + 1 : R_MED_N;
    for (int j = 0; j < m; j++) {
        int idx = (s->n - j) % GGAI_R_RING;
        vb[j] = s->v[idx]; pb[j] = s->pf[idx];
    }
    double v_med = median_n(vb, m), pf_med = median_n(pb, m);

    int h = (int)(((epoch_ms + 8LL * 3600000LL) / 3600000LL) % 24);
    if (h < 0) h += 24;
    double z_i = (mean5 - p->q995_i[h]) / p->sig_i[h];
    if (z_i < 0) z_i = 0;
    double z_v = fabs(v_med - p->med_v) / p->sig_v;
    double z_pf = 0;
    if (p->med_pf > 0 && i >= R_PF_MIN_I && pf_med > 0) {
        z_pf = (p->med_pf - pf_med) / p->sig_pf;
        if (z_pf < 0) z_pf = 0;
    }
    double sc = z_i;
    const char *what = "current";
    if (z_v > sc)  { sc = z_v;  what = "voltage"; }
    if (z_pf > sc) { sc = z_pf; what = "power factor"; }

    s->run = sc >= p->warn_k ? s->run + 1 : 0;
    d->hour = h; d->score = sc; d->mean5 = mean5;
    if (s->run >= R_HOLD_N) {
        d->level = 1;
        int rising = s->n >= R_RISE_N &&
            mean5 > s->mean5[(s->n - R_RISE_N) % GGAI_R_RING] + 0.05;
        if (i >= R_TRIP_FRAC * p->rated_a && rising) {
            d->level = 2;
            snprintf(d->reason, sizeof d->reason, "unusual %s, %.1fA rising",
                     what, i);
        } else {
            snprintf(d->reason, sizeof d->reason, "unusual %s for %02d:00 (z %.0f)",
                     what, h, sc);
        }
    } else if (sc >= p->warn_k) {    /* abnormal, not yet held R_HOLD_N */
        snprintf(d->reason, sizeof d->reason, "unusual %s (z %.0f), confirming",
                 what, sc);
    } else {
        snprintf(d->reason, sizeof d->reason, "normal for %02d:00", h);
    }
    s->n++;
}
