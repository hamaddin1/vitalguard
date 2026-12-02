/*
 * vg_common.h — shared definitions for VitalGuard.
 *
 * VitalGuard is a multi-process QNX 8.0 safety supervisor for
 * infusion-pump-class medical devices. Processes:
 *
 *   supervisor  — message-passing server; validates every sensor sample
 *                 against its deadline and physiological range, keeps
 *                 latency/jitter statistics, raises alarms by pulse.
 *   sensor_sim  — simulated sensors (heart rate, SpO2, infusion flow)
 *                 publishing samples on strict timer periods.
 *   alarm_mgr   — resource manager exposing /dev/vitalguard/status and
 *                 receiving alarm pulses from the supervisor.
 *   load_gen    — toggleable low-priority CPU hog used to demonstrate
 *                 priority isolation (and, later, priority inheritance).
 *   vgctl       — tiny control client (load_gen on/off).
 *
 * Inter-process wiring uses QNX native IPC only: name_attach/name_open,
 * MsgSend/MsgReceive/MsgReply and pulses (MsgSendPulse).
 */
#ifndef VG_COMMON_H
#define VG_COMMON_H

#include <stdint.h>
#include <inttypes.h>
#include <sys/syspage.h>

/* Global names registered with the process manager (name_attach). */
#define VG_NAME_SUPERVISOR  "vitalguard/supervisor"
#define VG_NAME_ALARM_MGR   "vitalguard/alarm_mgr"
#define VG_NAME_LOAD_GEN    "vitalguard/load_gen"

/* Resource-manager path served by alarm_mgr. */
#define VG_STATUS_PATH      "/dev/vitalguard/status"

/* Message types (io-style uint16 header, values above _IO_MAX range use). */
#define VG_MSG_SAMPLE       0x0100  /* sensor_sim  -> supervisor */
#define VG_MSG_GET_STATUS   0x0101  /* alarm_mgr   -> supervisor */
#define VG_MSG_LOAD_SET     0x0102  /* vgctl       -> load_gen   */

/* Pulse codes (must be >= _PULSE_CODE_MINAVAIL). */
#define VG_PULSE_TICK       1       /* timer tick (self-pulse) */
#define VG_PULSE_ALARM      2       /* supervisor  -> alarm_mgr  */

/* Sensor identifiers. */
#define VG_SENSOR_HR        0
#define VG_SENSOR_SPO2      1
#define VG_SENSOR_FLOW      2
#define VG_NUM_SENSORS      3

/* Thread priorities (QNX: higher number = higher priority, SCHED_FIFO). */
#define VG_PRIO_SUPERVISOR  50      /* control core: highest */
#define VG_PRIO_ALARM_RX    45      /* alarm receive thread */
#define VG_PRIO_SENSOR      40      /* sensor publisher */
#define VG_PRIO_RESMGR      30      /* /dev/vitalguard/status server */
#define VG_PRIO_LOAD_CTL    10      /* load_gen control thread */
#define VG_PRIO_LOAD_SPIN   5       /* load_gen CPU hog: lowest */

/* Physiological limits, values stored x10 (e.g. 72.5 bpm -> 725). */
#define VG_HR_LOW_X10       500     /* 50.0 bpm */
#define VG_HR_HIGH_X10      1200    /* 120.0 bpm */
#define VG_SPO2_LOW_X10     900     /* 90.0 % */
#define VG_FLOW_LOW_X10     100     /* 10.0 mL/h: occlusion / stopped */
#define VG_FLOW_HIGH_X10    2000    /* 200.0 mL/h */

/* A single sensor sample, sensor_sim -> supervisor. */
typedef struct {
    uint16_t type;              /* VG_MSG_SAMPLE */
    uint8_t  sensor;            /* VG_SENSOR_* */
    uint8_t  reserved;
    uint32_t seq;               /* per-sensor sequence number */
    uint64_t release_cyc;       /* ClockCycles() at scheduled release */
    uint64_t deadline_cyc;      /* absolute deadline (release + period) */
    int32_t  value_x10;         /* measured value x10 */
} vg_sample_t;

/* Reply to a sample (and to VG_MSG_LOAD_SET). */
typedef struct {
    int32_t code;               /* 0 = ok */
} vg_reply_t;

/* Status request, alarm_mgr -> supervisor. */
typedef struct {
    uint16_t type;              /* VG_MSG_GET_STATUS */
    uint16_t reserved;
} vg_get_status_t;

/* Status snapshot, supervisor -> requester (also rendered as text by
 * alarm_mgr into /dev/vitalguard/status). */
typedef struct {
    uint64_t uptime_s;
    uint64_t samples;           /* total samples processed */
    uint64_t misses;            /* deadline misses */
    uint64_t lat_min_ns;        /* release->processed latency */
    uint64_t lat_avg_ns;
    uint64_t lat_max_ns;
    uint64_t jitter_peak_ns;    /* lat_max - lat_min */
    int32_t  last_value_x10[VG_NUM_SENSORS];
    uint32_t seen[VG_NUM_SENSORS];
    uint32_t alarms;            /* alarms raised so far */
    int32_t  last_alarm_sensor; /* -1 if none yet */
    int32_t  last_alarm_value_x10;
    uint64_t last_alarm_cyc;    /* ClockCycles() when last alarm raised */
} vg_status_t;

/* load_gen control message. */
typedef struct {
    uint16_t type;              /* VG_MSG_LOAD_SET */
    uint16_t reserved;
    int32_t  enable;            /* 0 = off, 1 = on */
} vg_load_set_t;

/* Convert a ClockCycles() delta to nanoseconds without overflow. */
static inline uint64_t vg_cyc_to_ns(uint64_t cyc)
{
    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    return (cyc / cps) * 1000000000ull + ((cyc % cps) * 1000000000ull) / cps;
}

static inline const char *vg_sensor_name(int sensor)
{
    switch (sensor) {
    case VG_SENSOR_HR:   return "HR";
    case VG_SENSOR_SPO2: return "SpO2";
    case VG_SENSOR_FLOW: return "FLOW";
    default:             return "?";
    }
}

#endif /* VG_COMMON_H */
