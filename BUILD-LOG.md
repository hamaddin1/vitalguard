# VitalGuard — Build Log

## Phase 2, first build — 1 Dec 2026

**Status: COMPLETE.** All five programs compile clean and the full
system boots in QEMU and passes its boot self-check, including a live
read of the resource manager at `/dev/vitalguard/status`.

## What was built

Project tree at `~/workspace/qnx-hackathon/vitalguard/`:

- `src/vg_common.h` — shared names, message/pulse codes, priorities,
  sensor limits, status struct, `ClockCycles()`→ns helper.
- `src/supervisor.c` — name_attach message server (prio 50 FIFO),
  sample validation, per-sample latency + deadline-miss + jitter
  accounting, status snapshots, alarm pulses to the alarm manager,
  1 Hz console dashboard.
- `src/sensor_sim.c` — timer-driven publisher (HR/flow every 100 ms,
  SpO₂ every 500 ms), samples stamped with their *scheduled* release
  time (timer overruns accounted), deterministic excursion script
  (HR 128.0, SpO₂ 88.0, flow 0.0 occlusion) so alarms fire on cue.
- `src/alarm_mgr.c` — one dispatch carrying both a true resource
  manager (`/dev/vitalguard/status`, rendered live from the
  supervisor on every read) and the `vitalguard/alarm_mgr` name with
  a pulse handler that logs raise→deliver latency.
- `src/load_gen.c` — two prio-5 spinner threads + control server;
  hog auto-starts 5 s after boot, toggleable at runtime.
- `src/vgctl.c` — `vgctl load on|off` client.
- `Makefile`, `README.md`, `LICENSE` (MIT, © 2026 Umer Ali).
- `image/` — mkqnximage project; `local/snippets/system_files.custom`
  adds the five binaries, `local/snippets/post_start.custom` launches
  them and runs the boot self-check.

## Compile result

`qcc -Vgcc_ntox86_64 -Wall -Wextra -O2` — **zero errors, zero warnings**,
all five binaries (`supervisor`, `sensor_sim`, `alarm_mgr`, `load_gen`,
`vgctl`).

API lessons hit during the build (now encoded in the sources):
- In a resmgr `io_read`, the file offset lives in the OCB
  (`ocb->offset`), not in the message.
- `<sys/iofunc.h>` must be included before `<sys/resmgr.h>` /
  `<sys/dispatch.h>` so `RESMGR_OCB_T` resolves to `iofunc_ocb_t`.
- The QNX 8 dispatch loop must pair `dispatch_block()` (receive) with
  `dispatch_handler()` (dispatch). Calling `dispatch_handler()` alone
  — the pre-7.1 pattern — never receives: clients stayed SEND-blocked
  and the handler failed instantly on an empty context. This was the
  single hard bug of the phase; several boots went into isolating it.

## Boot result (QEMU 8.2.2, TCG, 2 vCPU, 512 MB)

Image: `mkqnximage --type=qemu --arch=x86_64` + our two snippets;
outputs `image/output/ifs.bin` (~10.9 MB) and `image/output/disk-qemu`.
Full logs: `image/serial6.log` (cleanest run) and
`image/serial-final.log` (shipped configuration).

Key lines from the verification boot (`serial6.log`):

```
[supervisor] up: name=vitalguard/supervisor prio=50 (FIFO)
[alarm_mgr] up: resmgr /dev/vitalguard/status + alarm name=vitalguard/alarm_mgr on one dispatch, prio=45
-r--r--r--  1 root root 0 2026-12-01 16:36 status        (ls /dev/vitalguard)
VitalGuard status                                        (cat /dev/vitalguard/status)
uptime_s:        12
samples:         264
deadline_misses: 0
HR_bpm:          73.1
[alarm_mgr] ALARM SpO2 value=88.0  raise->deliver ~196 us  (alarm #2)
[alarm_mgr] ALARM FLOW value=0.0  raise->deliver ~278 us  (alarm #3)
[supervisor] t=95s samples=2096 miss=0 lat avg=4569us max=49520us jit=48500us ... alarms=10
```

Verified end-to-end: all four processes start; ~22 samples/s flow over
native message passing; all three scripted excursions raise alarms
that arrive by pulse with measured sub-millisecond-to-few-ms delivery;
the hog runs from t≈5 s without breaking the (guest-relative)
deadlines in the clean run; `ls`/`cat`/`pidin arg` self-check passes.

Honest caveat, observed directly: TCG timing varies with **host** CPU
contention. In the final confirmation run (busier host) the supervisor
counted deadline misses (avg latency rose, misses were detected and
reported — the accounting doing its job), while a less contended run
held 0 misses across 2,096 samples. All timing claims for the
submission must stay relative, exactly as the README states. The stock
image's sshd also crashes at boot ("Memory fault (core dumped)") —
the known stock-image quirk from the plan; SSH is not needed yet.

## Phase 2, wrap-up session — 2 Dec 2026

**Status: all Muse-doable items from the next-steps list are done**
(items 1, 3, 4, 6, 7 below; item 2 sshd left as optional, item 5
config file left as a nice-to-have). Full write-ups in `evidence/`.

### 1. Live `vgctl load on|off` check — PASS (`evidence/vgctl-load-toggle.md`)

Three serial-console sessions against a scratch copy of the shipped
image (same QEMU config as the verification boot):

- Full **ON → OFF → ON** cycle verified: `vgctl` replies plus
  `[load_gen] hog OFF/ON (vgctl)` log lines in all three sessions.
- Hog thread states from `pidin`: prio-5 spinners `RUNNING`/`READY`
  while ON, `NANOSLEEP`/`NANOSLEEP` while OFF.
- Deadline misses **0 in every snapshot** (>3,400 samples total).
  Derived per-sample latency, session 1: ≈11,233 µs in the hog-ON
  window vs ≈1,410 µs after `vgctl load off`. Session 2 was noisier
  (1,469 µs → 1,022 µs) with max-latency spikes in both states —
  host/TCG contention, as before; claims stay relative.
- Honest session notes: sessions 1–2 were cut short by a host-side
  SIGTERM to QEMU (guest t≈48 s / t≈77 s) after the OFF evidence was
  captured; the short session 3 completed the re-ON step. Serial
  lines spliced at the kill instants are artefacts, not guest bugs.

### 2. Priority inversion — documented, not demonstrated (`evidence/priority-inversion-analysis.md`)

Priority *isolation* is what the binaries demonstrate (item 1). A
measured inversion scenario is **not constructible with the existing
binaries**: the only mutex (`g_lock`, `PTHREAD_PRIO_INHERIT`) is
intra-process to the supervisor, held only for short field updates /
one struct copy, never across IPC/sleep/IO; the prio-5 hog is a
separate process and never takes it; QNX message passing applies
inheritance automatically. No inversion numbers are claimed; the
write-up gives the full structural reasoning.

### 3. Kernel trace — PASS (`evidence/kernel-trace.md`)

`tracelogger -s 6 -S 64k` in the guest → `evidence/vg_trace.kev`
(56,186 bytes). Extracted over the serial console as
gzip+base64 after slaying the VitalGuard processes (so the 1 Hz
dashboard could not splice the stream); **byte count and POSIX
cksum match the in-guest values exactly** (kev 3524232266, gz
605450145). Renders with SDP `traceprinter` (3,382 lines; header:
QNX 8.0.0, 2 CPUs; supervisor/alarm_mgr process events and the
load_gen spinner in `THRUNNING` are visible). Two honest failures
preceded the success and are documented in the evidence file: a
537 KB trace whose base64 transfer truncated (UART drain during a
fixed sleep), and two detached-driver retries that never sent input.

### 4. README + repo prep — DONE

- `README.md` rewritten: Mermaid architecture diagram, evidence
  section, exact verified QEMU command line, build/run instructions
  (SDP 8.0, x86_64 QEMU target), honesty note kept.
- `evidence/boot-excerpt.log` added (verification-boot excerpt).
- `.gitignore` added. **Security-relevant:** the mkqnximage tree's
  `image/local/misc_files/` contains generated SSH host keys, a qtd
  keypair and a shadow file — it (and `image/local/ssh-ident`,
  `image/output/`, `bin/`, `work/`, ad-hoc serial logs) is excluded.
  A secret scan over the staged tree is clean.
- `git init` (branch `main`) done in this directory; **36 files,
  356 KB staged** — sources, image snippets, README, LICENSE,
  BUILD-LOG, evidence. Not committed (no git identity configured
  in this VM) and **not pushed** — see remaining user steps.
- Rebuild sanity check after all changes: `make clean && make`
  reproduces all five binaries with zero errors/warnings.

### Remaining steps that only the user can do

1. **GitHub:** create the empty public repo, then push this tree
   (or set a git identity here and Muse commits/pushes with his
   go-ahead). The repo **must** keep the MIT `LICENSE` at root —
   the rules require a license detectable on the repo page.
2. **Devpost:** Join the QNX Global Hackathon on qnx.devpost.com
   with the Devpost account (pone0473@gmail.com).
3. **Demo video:** <3 min, public on YouTube; Muse prepares the
   script/timed run, the user records and uploads.
4. **Submit by 14 Dec 2026** (deadline 16 Dec 2026 00:00 PKT):
   Muse prepares every Devpost field; the user pastes and submits.

## Exact next steps (superseded by the 2 Dec entry above)

1. **Live control check**: exercise `vgctl load off/on` in the guest
   (via serial console or after the sshd fix) and confirm the latency
   profile changes; capture for the demo.
2. **sshd fix** (optional, for interactive demos): apply the documented
   sshd-auth snippet fix + `UsePAM no` so the guest is reachable at
   `ssh root@localhost -p 2222`.
3. **Priority-inversion demo** (plan §4): a measured scenario showing
   priority inheritance on the supervisor state mutex vs. disabled.
4. **Kernel trace artifact**: one `tracelogger` capture of an alarm
   firing, rendered with `traceprinter`, for the repo/demo.
5. **Config file** for thresholds/periods (nice-to-have; values are
   currently compile-time in `vg_common.h`).
6. **README polish**: architecture diagram + boot-log screenshots.
7. **Public GitHub repo** (user creates it or confirms Muse may —
   ~2 min), push this tree including build/run instructions.
8. **Devpost**: Join the QNX hackathon on qnx.devpost.com (needs the
   restored Devpost account), prepare all submission fields.
9. **Demo video** (<3 min, public YouTube): Muse prepares the script
   and a timed demo run; user records/uploads (~15–20 min).
10. **Submit by 14 Dec 2026** (deadline 16 Dec 2026 00:00 PKT).
