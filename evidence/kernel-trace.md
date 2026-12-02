# Evidence — kernel trace capture (2 Dec 2026)

**Result: PASS.** A QNX kernel trace of the running VitalGuard
system was captured in the guest with `tracelogger`, extracted to
the host, verified byte-for-byte, and rendered with the SDP's
`traceprinter`.

## Artifact

- `evidence/vg_trace.kev` — 56,186 bytes, POSIX `cksum`
  **3524232266** (matches the in-guest value exactly).
- `evidence/vg_trace.kev.gz` — the gzip form used for extraction,
  20,516 bytes, `cksum` **605450145** (also matches in-guest).
- `evidence/traceprinter-excerpt.txt` — rendering excerpt; the full
  rendering is 3,382 lines (`traceprinter -f vg_trace.kev`).

Header facts from the trace itself: QNX **8.0.0**, 2 CPUs,
`TRACE_CYCLES_PER_SEC` 1195241405, captured 2 Dec 2026 10:55:47
(guest clock), ~38 s after boot, with all VitalGuard processes up —
the process-name events include `system/bin/supervisor` and
`system/bin/alarm_mgr`, and `load_gen`'s spinner (pid 286742,
tid 2) appears in `THRUNNING`. The capture command recorded in the
header is `tracelogger -s 6 -S 64k -f /tmp/vg2.kev` (6-second timed
capture, 64 KB cap; the instrumented kernel `procnto-smp-instr` is
what the shipped image boots).

## How it was captured and extracted (and what failed first)

The guest has no working network path in this setup (stock-image
`sshd` faults at boot; the image probes for a `vtnet` interface),
so the file left the guest over the serial console:

1. **Session 4** (`trace-session4-first-capture.log`): capture
   worked immediately — a 10 s trace, 537,316 bytes
   (`cksum 2960306393`), gzipped to 190,480 bytes. The base64
   serial transfer did **not**: the emulated UART drained too
   slowly while the driver was in a fixed sleep, and only 11,248
   of ~254,000 base64 characters arrived before the session ended.
   That larger trace still exists only inside that guest run.
2. **Sessions 5/5b**: two retries launched as detached background
   processes never got past boot — the supervising shell froze the
   detached driver before it sent any command (logs show the boot
   completing and then no console input at all). No guest-side
   failure; an environment quirk, recorded here for honesty.
3. **Session 6** (`trace-session6-extraction.log`): kept short and
   in the foreground, with three fixes — a small capped trace
   (above), the VitalGuard processes slain after capture so the
   supervisor's 1 Hz dashboard could not splice lines into the
   base64 stream, and pattern-based waits (which drain the serial
   port continuously) instead of sleeps. The transfer completed in
   under a minute and both checksums matched on the first try.

Reproduce the rendering on any SDP 8.0 host:

```
source ~/qnx800/qnxsdp-env.sh
traceprinter -f evidence/vg_trace.kev | less
```
