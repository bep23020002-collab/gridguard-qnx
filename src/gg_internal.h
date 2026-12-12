/*
 * gg_internal.h - state shared between the sampler thread, the data
 * sources and the resource-manager handlers inside gridguardd.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef GG_INTERNAL_H
#define GG_INTERNAL_H

#include <pthread.h>
#include <stdbool.h>
#include <sys/neutrino.h>
#include <sys/iofunc.h>
#include "gridguard.h"

#define GG_MAX_CLIENTS 8

enum { GG_SRC_SIM = 0, GG_SRC_UDP = 1 };

/* One registered alarm subscriber (a client that sent GG_DCMD_ARM_ALARM). */
typedef struct {
    bool            used;
    rcvid_t         rcvid;   /* identifies the client for MsgDeliverEvent() */
    iofunc_ocb_t   *ocb;     /* so we can drop it when the client closes   */
    struct sigevent event;   /* registered pulse supplied by the client    */
} gg_client_t;

typedef struct {
    pthread_mutex_t lock;    /* QNX mutexes use priority inheritance        */

    /* configuration */
    int      source;
    unsigned period_us;
    int      sampler_prio;
    int      udp_port;
    int      tripout;        /* -T: send OPEN to a real relay on trip   */
    gg_limits_t limits;

    /* live values written by the sampler */
    gg_status_t st;
    double      thermal_a2s; /* accumulated I^2*t above rating (A^2*s)      */
    int         curve;       /* 0 demo I2t, 1 class-10 thermal image       */
    double      theta;       /* class 10: thermal image, (I/rated)^2 units */

    /* latest raw reading from the active source */
    float    raw_current_a;
    float    raw_voltage_v;
    uint64_t raw_stamp_ns;   /* CLOCK_MONOTONIC time of the raw reading    */
    float    raw_pf;         /* optional extra UDP fields                  */
    int64_t  raw_epoch_ms;
    uint32_t raw_seq;

    /* simulator fault injection */
    float    inject_a;
    uint64_t inject_until_ns;
    float    ramp_a;          /* slowly growing extra load ("motor jamming") */
    uint64_t ramp_start_ns;
    uint64_t ramp_dur_ns;

    /* waveform ring buffer for GG_DCMD_GET_WAVE (written by the sampler) */
    float    wave[GG_WAVE_LEN];

    /* AI advisor bookkeeping (advise-only, see io_devctl) */
    int           ai_uid;     /* uid that is restricted to advise-only     */
    int           ctl_uid[8]; /* non-root uids allowed to send commands (-C) */
    int           n_ctl;
    iofunc_ocb_t *ai_ocb;     /* connection of the current advisor         */
    uint64_t      ai_last_ns; /* time of its last advice                   */

    gg_client_t clients[GG_MAX_CLIENTS];
} gg_ctx_t;

extern gg_ctx_t gg;

/* sampler.c */
int  gg_sampler_start(void);
void gg_reset_trip_locked(void);
void gg_request_trip_locked(gg_trip_reason_t why);

/* sources.c */
int  gg_source_start(void);
void gg_source_sim_step_locked(uint64_t now_ns);

/* tripout.c (optional, -T) */
int  gg_tripout_parse(const char *arg);
int  gg_tripout_start(void);
void gg_tripout_kick(void);

/* time helper */
uint64_t gg_now_ns(void);

#endif /* GG_INTERNAL_H */
