/*
 * gridguard.h - public interface of the GridGuard resource manager.
 *
 * Clients talk to /dev/gridguard in three ways:
 *   1. read()   -> human readable status text (works with `cat`)
 *   2. write()  -> text commands (works with `echo "reset" > /dev/gridguard`)
 *   3. devctl() -> binary API defined below (status, limits, alarm events,
 *                  waveform, AI advice)
 *
 * Privilege split: the AI advisor's uid (gridguardd -A, default 521) may
 * only read, arm alarms and ADVISE. SET_LIMITS, RESET and write() commands
 * from that uid are refused with EPERM.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef GRIDGUARD_H
#define GRIDGUARD_H

#include <stdint.h>
#include <devctl.h>
#include <sys/siginfo.h>

#define GG_DEVICE_PATH "/dev/gridguard"

/* Protection state machine */
typedef enum {
    GG_STATE_NORMAL   = 0, /* current below rated value                    */
    GG_STATE_OVERLOAD = 1, /* above rated, thermal (I^2*t) budget filling  */
    GG_STATE_TRIPPED  = 2, /* latched: load must be disconnected           */
} gg_state_t;

typedef enum {
    GG_TRIP_NONE     = 0,
    GG_TRIP_SHORT    = 1, /* instantaneous: I > trip_a                     */
    GG_TRIP_OVERLOAD = 2, /* inverse-time: I^2*t budget exhausted          */
    GG_TRIP_STALE    = 3, /* sensor stopped sending data (fail-safe)       */
    GG_TRIP_AI       = 4, /* the AI advisor asked for a trip (it may only
                           * make the breaker trip EARLIER, never later)  */
} gg_trip_reason_t;

/* Advice levels a (restricted) AI advisor may send with GG_DCMD_ADVISE. */
typedef enum {
    GG_ADVICE_OK           = 0,
    GG_ADVICE_WARN         = 1,
    GG_ADVICE_REQUEST_TRIP = 2,
} gg_advice_level_t;

typedef struct {
    float rated_a;    /* continuous current rating (A)                     */
    float trip_a;     /* instantaneous trip level (A)                      */
    float i2t_limit;  /* thermal budget above rating (A^2*s)               */
} gg_limits_t;

typedef struct {
    /* latest sample */
    float    current_a;
    float    voltage_v;
    float    power_w;
    float    thermal_pct;      /* 0..100 % of i2t_limit used               */
    uint32_t state;            /* gg_state_t                               */
    uint32_t trip_reason;      /* gg_trip_reason_t                         */
    gg_limits_t limits;

    /* timing / determinism statistics of the sampler thread */
    uint64_t samples;
    uint32_t period_us;
    uint32_t max_jitter_us;    /* worst |actual - expected| tick period    */
    uint32_t last_jitter_us;

    /* trip bookkeeping */
    uint32_t trip_count;
    uint64_t trip_cycles;      /* ClockCycles() when trip was detected     */
    uint64_t trip_sample;      /* sample index that caused the trip        */
    uint32_t clients_notified; /* alarm events delivered for last trip     */
    uint32_t source;           /* 0 = sim, 1 = udp                         */

    /* AI advisor (see tools/ggai.c); appended, older clients ignore it */
    uint32_t ai_online;        /* advisor connected and advising           */
    uint32_t ai_level;         /* last gg_advice_level_t received          */
    float    ai_score;         /* advisor's anomaly score (unitless)       */
    uint32_t ai_age_ms;        /* time since the last advice               */
    uint32_t ai_advice_count;  /* advices received                         */
    uint32_t ai_denied;        /* privileged requests refused with EPERM   */
    char     ai_reason[48];    /* advisor's short explanation              */

    /* extra fields of the newest UDP reading (0 when not sent) */
    float    power_factor;     /* PF from the meter (PZEM) if sent         */
    uint32_t reading_seq;      /* increments on every UDP reading         */
    int64_t  reading_epoch_ms; /* timestamp of the reading at its source   */

    /* GridGuard's own sampling deadline: ticks that started more than half
     * a period late (counted after the first second) */
    uint32_t late_ticks;

    /* which thermal curve is active: 0 = short demo I2t, 1 = IEC 60947-4-1
     * trip-class-10-style thermal image (see src/sampler.c) */
    uint32_t curve;

    /* 1 = gridguardd -T: a trip also sends OPEN to a real relay over UDP */
    uint32_t tripout;
} gg_status_t;

/* Last GG_WAVE_LEN current samples, oldest first (1 sample per period). */
#define GG_WAVE_LEN 256
typedef struct {
    uint64_t last_sample;      /* index of the newest sample               */
    uint32_t count;            /* valid samples (< GG_WAVE_LEN at start)   */
    uint32_t period_us;
    float    current_a[GG_WAVE_LEN];
} gg_wave_t;

typedef struct {
    uint32_t level;            /* gg_advice_level_t                        */
    float    score;
    char     reason[48];
} gg_advice_t;

/*
 * devctl commands. _DCMD_MISC is the class reserved for custom drivers.
 *   __DIOF: data flows From the driver to the client
 *   __DIOT: data flows To the driver
 *   __DION: no data
 */
#define GG_DCMD_GET_STATUS  __DIOF(_DCMD_MISC, 0x47, gg_status_t)
#define GG_DCMD_SET_LIMITS  __DIOT(_DCMD_MISC, 0x48, gg_limits_t)
#define GG_DCMD_ARM_ALARM   __DIOT(_DCMD_MISC, 0x49, struct sigevent)
#define GG_DCMD_RESET       __DION(_DCMD_MISC, 0x4A)
#define GG_DCMD_GET_WAVE    __DIOF(_DCMD_MISC, 0x4B, gg_wave_t)
#define GG_DCMD_ADVISE      __DIOT(_DCMD_MISC, 0x4C, gg_advice_t)

static inline const char *gg_state_str(uint32_t s)
{
    switch (s) {
    case GG_STATE_NORMAL:   return "NORMAL";
    case GG_STATE_OVERLOAD: return "OVERLOAD";
    case GG_STATE_TRIPPED:  return "TRIPPED";
    default:                return "?";
    }
}

static inline const char *gg_reason_str(uint32_t r)
{
    switch (r) {
    case GG_TRIP_NONE:     return "-";
    case GG_TRIP_SHORT:    return "SHORT-CIRCUIT";
    case GG_TRIP_OVERLOAD: return "THERMAL-OVERLOAD";
    case GG_TRIP_STALE:    return "SENSOR-STALE";
    case GG_TRIP_AI:       return "AI-REQUESTED";
    default:               return "?";
    }
}

#endif /* GRIDGUARD_H */
