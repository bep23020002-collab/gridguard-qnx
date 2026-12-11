/*
 * ggai_model.h - the small on-device model used by the GridGuard AI advisor.
 *
 * Deliberately simple and explainable: an online Gaussian model of what this
 * circuit's current *normally* looks like (window mean and ripple), learned
 * on the device during the first seconds of operation, plus a short-term
 * trend. It flags a "developing stall": current that is abnormal for this
 * load and still rising towards the rating. It is not a neural network and
 * the README says so.
 *
 * Portable C (no QNX headers), so it is unit-tested on any host:
 *   make test
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef GGAI_MODEL_H
#define GGAI_MODEL_H

#define GGAI_TREND_LEN 15          /* windows used for the trend (1.5 s) */

typedef struct {
    double mean;                   /* A, window average                  */
    double ripple;                 /* A, window standard deviation       */
} ggai_features_t;

typedef struct {
    /* configuration (ggai_init sets defaults) */
    double learn_s;                /* learning time                      */
    double warn_z;                 /* score that counts as abnormal      */
    int    warn_hold;              /* consecutive abnormal windows       */
    double trip_hold_s;            /* WARN must last this long ...       */
    double min_trend;              /* ... with current rising (A/s) ...  */
    double trip_frac;              /* ... and at >= trip_frac x rating   */

    /* learned state */
    double t;                      /* model time (s)                     */
    long   n;                      /* windows learned                    */
    double m_mean, s_mean;         /* Welford: mean + M2 of window mean  */
    double m_rip,  s_rip;          /* Welford: ripple                    */

    /* runtime state */
    double hist[GGAI_TREND_LEN];   /* recent window means                */
    int    hist_n;
    int    abnormal_run;           /* consecutive abnormal windows       */
    double warn_since;             /* model time WARN started, <0 = none */
} ggai_model_t;

typedef struct {
    int    level;                  /* 0 OK, 1 WARN, 2 REQUEST_TRIP       */
    int    learning;               /* 1 while still learning             */
    double score;                  /* max z-score of the features        */
    double trend;                  /* A/s                                */
    double eta_s;                  /* seconds to rating, <0 = not rising */
    char   reason[48];
} ggai_decision_t;

void ggai_init(ggai_model_t *m);
void ggai_features(const float *x, int n, ggai_features_t *f);

/* One decision step: f = features of the newest window, dt = time since the
 * previous step (s), rated_a = the circuit's rating. */
void ggai_step(ggai_model_t *m, const ggai_features_t *f, double rated_a,
               double dt, ggai_decision_t *d);

/* ---------------------------------------------------------------------
 * Profile mode (ggai --profile): a model of NORMAL behaviour learned
 * offline from real GridGuard readings (tools/train_ggai.py), one reading
 * about every 10 s with V, I and PF. Must match train_ggai.py exactly;
 * tests/test_ggai_profile.c checks that against its test vectors.
 */
#define GGAI_R_RING 256            /* readings kept for the 5-min window */

typedef struct {
    float q995_i[24];              /* per hour (UTC+8): 99.5th pct of mean5 */
    float sig_i[24];               /* per hour: robust spread of mean5   */
    float med_v, sig_v;
    float med_pf, sig_pf;          /* med_pf 0 = PF not used             */
    float warn_k;
    float rated_a;
    const char *label;
} ggai_profile_t;

typedef struct {
    long long t[GGAI_R_RING];      /* epoch ms                           */
    float     i[GGAI_R_RING], v[GGAI_R_RING], pf[GGAI_R_RING];
    float     mean5[GGAI_R_RING];
    int       n;                   /* readings seen (ring index = n % RING) */
    int       run;                 /* abnormal readings in a row         */
} ggai_rstate_t;

typedef struct {
    int    level;                  /* 0 OK, 1 WARN, 2 REQUEST_TRIP       */
    int    hour;
    double score, mean5;
    char   reason[48];
} ggai_rdecision_t;

void ggai_rstate_init(ggai_rstate_t *s);
void ggai_reading_step(const ggai_profile_t *p, ggai_rstate_t *s,
                       long long epoch_ms, float i, float v, float pf,
                       ggai_rdecision_t *d);

#endif
