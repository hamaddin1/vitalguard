/*
 * alarm_mgr.c — VitalGuard alarm manager and status resource manager.
 *
 * Single-dispatch design: ONE dispatch_t carries everything this
 * process serves, and one thread runs the dispatch loop:
 *
 *   - a true QNX resource manager (resmgr_attach on the dispatch)
 *     serving /dev/vitalguard/status. Reading the file asks the
 *     supervisor for a fresh status snapshot (MsgSend VG_MSG_GET_STATUS)
 *     and renders it as text — so `cat /dev/vitalguard/status` always
 *     shows live vitals, latency/jitter statistics and the
 *     deadline-miss counter.
 *
 *   - the "vitalguard/alarm_mgr" name (name_attach on the same
 *     dispatch), whose channel receives alarm pulses from the
 *     supervisor (MsgSendPulse); a pulse_attach handler timestamps
 *     receipt, fetches the supervisor's status to learn when the alarm
 *     was raised, and logs the raise->deliver latency.
 *
 * Debugging note (cost us several boots): the QNX 8 dispatch loop
 * must call dispatch_block() to receive and dispatch_handler() to
 * dispatch — the pre-7.1 pattern of calling dispatch_handler() alone
 * never receives anything, so clients block in SEND state forever
 * while the handler fails instantly on an empty context. With the
 * block/handler pairing, reads and alarm pulses both flow.
 *
 * Note: the dispatch loop is single-threaded, so the static text buffer
 * below is only ever touched by that one thread.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <sys/neutrino.h>
#include <sys/iofunc.h>     /* sets RESMGR_OCB_T to struct _iofunc_ocb */
#include <sys/dispatch.h>
#include <sys/resmgr.h>

#include "vg_common.h"

static int g_sup_coid = -1;

static int supervisor_connect(void)
{
    if (g_sup_coid < 0)
        g_sup_coid = name_open(VG_NAME_SUPERVISOR, 0);
    return g_sup_coid;
}

static int fetch_status(vg_status_t *st)
{
    vg_get_status_t req;
    int coid = supervisor_connect();
    if (coid < 0)
        return -1;
    memset(&req, 0, sizeof(req));
    req.type = VG_MSG_GET_STATUS;
    if (MsgSend(coid, &req, sizeof(req), st, sizeof(*st)) < 0) {
        g_sup_coid = -1;    /* supervisor may have restarted */
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Resource manager: /dev/vitalguard/status                            */
/* ------------------------------------------------------------------ */

static char g_text[1024];
static int  g_text_len;

static void regenerate_text(void)
{
    vg_status_t st;
    if (fetch_status(&st) < 0) {
        g_text_len = snprintf(g_text, sizeof(g_text),
            "VitalGuard status: supervisor not available\n");
        return;
    }
    g_text_len = snprintf(g_text, sizeof(g_text),
        "VitalGuard status\n"
        "uptime_s:        %" PRIu64 "\n"
        "samples:         %" PRIu64 "\n"
        "deadline_misses: %" PRIu64 "\n"
        "latency_ns:      min=%" PRIu64 " avg=%" PRIu64 " max=%" PRIu64 "\n"
        "jitter_peak_ns:  %" PRIu64 "\n"
        "HR_bpm:          %d.%d\n"
        "SpO2_pct:        %d.%d\n"
        "FLOW_mL_per_h:   %d.%d\n"
        "alarms:          %" PRIu32 "\n"
        "last_alarm:      %s %d.%d\n",
        st.uptime_s, st.samples, st.misses,
        st.lat_min_ns, st.lat_avg_ns, st.lat_max_ns, st.jitter_peak_ns,
        st.last_value_x10[VG_SENSOR_HR] / 10,
        abs(st.last_value_x10[VG_SENSOR_HR]) % 10,
        st.last_value_x10[VG_SENSOR_SPO2] / 10,
        abs(st.last_value_x10[VG_SENSOR_SPO2]) % 10,
        st.last_value_x10[VG_SENSOR_FLOW] / 10,
        abs(st.last_value_x10[VG_SENSOR_FLOW]) % 10,
        st.alarms,
        st.last_alarm_sensor >= 0 ? vg_sensor_name(st.last_alarm_sensor) : "none",
        st.last_alarm_value_x10 / 10, abs(st.last_alarm_value_x10) % 10);
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status, n;
    off_t offset = ocb->offset;     /* position is tracked in the OCB */

    status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    if (offset == 0)
        regenerate_text();

    if (offset >= g_text_len) {
        _IO_SET_READ_NBYTES(ctp, 0);
        return _RESMGR_NPARTS(0);
    }
    n = (int)(g_text_len - offset);
    if (n > (int)msg->i.nbytes)
        n = (int)msg->i.nbytes;
    _IO_SET_READ_NBYTES(ctp, n);
    SETIOV(ctp->iov, g_text + offset, n);
    ocb->offset += n;
    return _RESMGR_NPARTS(1);
}

/* ------------------------------------------------------------------ */
/* Alarm pulse handler (runs in the dispatch thread)                   */
/* ------------------------------------------------------------------ */

static int alarm_pulse_handler(message_context_t *ctp, int code,
                               unsigned flags, void *handle)
{
    uint64_t recv_cyc = ClockCycles();
    int sensor = ctp->msg->pulse.value.sival_int;
    vg_status_t st;

    (void)code; (void)flags; (void)handle;
    if (fetch_status(&st) == 0 && st.last_alarm_cyc != 0) {
        uint64_t lat_us = vg_cyc_to_ns(recv_cyc - st.last_alarm_cyc) / 1000;
        printf("[alarm_mgr] ALARM %s value=%d.%d  raise->deliver ~%" PRIu64
               " us  (alarm #%" PRIu32 ")\n",
               vg_sensor_name(sensor),
               st.last_alarm_value_x10 / 10,
               abs(st.last_alarm_value_x10) % 10,
               lat_us, st.alarms);
    } else {
        printf("[alarm_mgr] ALARM %s (status unavailable)\n",
               vg_sensor_name(sensor));
    }
    fflush(stdout);
    return 0;
}

/* ------------------------------------------------------------------ */

int main(void)
{
    dispatch_t *dpp;
    name_attach_t *nattach;
    resmgr_attr_t attr;
    resmgr_connect_funcs_t connect_funcs;
    resmgr_io_funcs_t io_funcs;
    iofunc_attr_t io_attr;
    dispatch_context_t *ctp;
    struct sched_param sp;
    int nfail = 0;

    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = VG_PRIO_ALARM_RX;
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0)
        fprintf(stderr, "[alarm_mgr] warning: could not set priority\n");

    dpp = dispatch_create();
    if (dpp == NULL) {
        fprintf(stderr, "[alarm_mgr] dispatch_create failed: %s\n",
                strerror(errno));
        return EXIT_FAILURE;
    }

    /* Resource manager on the shared dispatch. */
    memset(&attr, 0, sizeof(attr));
    attr.nparts_max = 1;
    attr.msg_max_size = 2048;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs,
                     _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = io_read;
    iofunc_attr_init(&io_attr, S_IFREG | 0444, NULL, NULL);
    if (resmgr_attach(dpp, &attr, VG_STATUS_PATH, _FTYPE_ANY, 0,
                      &connect_funcs, &io_funcs, &io_attr) < 0) {
        fprintf(stderr, "[alarm_mgr] resmgr_attach(%s) failed: %s\n",
                VG_STATUS_PATH, strerror(errno));
        return EXIT_FAILURE;
    }

    /* Alarm name on the SAME dispatch; pulses land in the same loop. */
    nattach = name_attach(dpp, VG_NAME_ALARM_MGR, 0);
    if (nattach == NULL) {
        fprintf(stderr, "[alarm_mgr] name_attach failed: %s\n",
                strerror(errno));
        return EXIT_FAILURE;
    }
    if (pulse_attach(dpp, 0, VG_PULSE_ALARM, alarm_pulse_handler, NULL) < 0) {
        fprintf(stderr, "[alarm_mgr] pulse_attach failed: %s\n",
                strerror(errno));
        return EXIT_FAILURE;
    }

    printf("[alarm_mgr] up: resmgr %s + alarm name=%s on one dispatch, prio=%d\n",
           VG_STATUS_PATH, VG_NAME_ALARM_MGR, VG_PRIO_ALARM_RX);
    fflush(stdout);

    /* QNX 8 dispatch loop: dispatch_block() performs the receive and
     * returns the context; dispatch_handler() then dispatches the
     * message/pulse it contains. (Calling dispatch_handler() alone —
     * the pre-7.1 pattern — never receives anything: it fails
     * instantly on an empty context and clients block forever.) */
    ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if ((ctp = dispatch_block(ctp)) == NULL) {
            if (nfail < 8)
                fprintf(stderr, "[alarm_mgr] dispatch_block error: %s\n",
                        strerror(errno));
            nfail++;
            continue;
        }
        dispatch_handler(ctp);
    }
    return EXIT_SUCCESS;
}
