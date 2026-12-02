# VitalGuard — a real-time safety supervisor for infusion-pump-class medical devices

A multi-process **QNX 8.0** application that supervises simulated
patient-monitor / infusion sensors and guarantees bounded-latency alarm
response — the canonical job QNX does in real medical devices.

> Built for the QNX Global Hackathon (submission deadline 15 Dec 2026).
> Development history and verification results: `BUILD-LOG.md`;
> measured evidence: `evidence/`.

## Why

In an infusion pump or patient monitor, a missed deadline or a late
alarm is a patient-safety event. VitalGuard demonstrates, measurably,
why a microkernel RTOS with priority-based scheduling is the right
foundation for that class of device: a high-priority control loop
validates every sensor sample against its deadline and physiological
range, and keeps holding its period even while a low-priority CPU hog
saturates the machine.

## Architecture

```mermaid
flowchart LR
    subgraph sensor_sim ["sensor_sim — prio 40 FIFO"]
        T["timer_create ticks<br/>HR/flow 100 ms · SpO2 500 ms"]
    end
    subgraph supervisor ["supervisor — prio 50 FIFO (control core)"]
        V["validate sample<br/>deadline + range check"]
        S["latency / jitter /<br/>deadline-miss accounting"]
        D["dashboard thread (1 Hz)"]
    end
    subgraph alarm_mgr ["alarm_mgr — prio 45/30"]
        A["alarm receiver"]
        R["resource manager<br/>/dev/vitalguard/status"]
    end
    subgraph load_gen ["load_gen — hog prio 5 FIFO"]
        H["2 spinner threads<br/>(toggleable stressor)"]
        C["control server prio 10"]
    end
    T -->|"MsgSend · VG_MSG_SAMPLE<br/>(release + deadline stamps)"| V
    V --> S
    S -->|"MsgSendPulse · VG_PULSE_ALARM<br/>(out-of-range value)"| A
    R -->|"MsgSend · VG_MSG_GET_STATUS"| V
    U["user shell"] -->|"cat /dev/vitalguard/status"| R
    U -->|"vgctl load on|off<br/>MsgSend · VG_MSG_LOAD_SET"| C
    C -.->|"enable flag"| H
    D -->|"console status line"| U
```

| Process | Role | QNX mechanisms |
|---|---|---|
| `supervisor` | Control core: validates samples, deadline/jitter accounting, raises alarms | Native message passing (`name_attach`/`MsgReceive`), pulses (`MsgSendPulse`), `ClockCycles()`, state mutex with `PTHREAD_PRIO_INHERIT`, FIFO priority 50 |
| `sensor_sim` | Simulated HR / SpO₂ / infusion-flow sensors on strict periods, with a deterministic excursion script (HR 128, SpO₂ 88, flow occlusion) so alarms fire on cue | `timer_create` high-resolution timers, self-pulses, `MsgSend` |
| `alarm_mgr` | Alarm receiver + live status as a file | Resource manager (`resmgr_attach`) at `/dev/vitalguard/status`, alarm pulses, raise→deliver latency measurement |
| `load_gen` | Toggleable low-priority CPU hog (the stressor) | Spinner threads at FIFO priority 5, message-controlled |
| `vgctl` | Control client: `vgctl load on\|off` | `name_open` + `MsgSend` |

Try it on the running system:

```
$ cat /dev/vitalguard/status
$ pidin
$ vgctl load off        # watch the supervisor's latency stats respond
$ vgctl load on
```

## Evidence (measured, in this repo)

- `evidence/vgctl-load-toggle.md` — the live `vgctl load on|off`
  check (2 Dec 2026): full ON → OFF → ON cycle, hog thread states
  from `pidin` (`RUNNING`/`READY` → `NANOSLEEP`), deadline misses = 0
  across >3,400 samples, with the raw serial logs
  (`evidence/vgctl-session*.log`).
- `evidence/kernel-trace.md` — kernel-trace capture notes and the
  trace artifact (`evidence/vg_trace.kev`, render with
  `traceprinter` from the SDP).
- `evidence/priority-inversion-analysis.md` — an honest analysis of
  what the design does and does not demonstrate: priority
  *isolation* is measured live; a classic priority-*inversion*
  scenario cannot be constructed with these binaries, for stated
  structural reasons, so no inversion numbers are claimed.
- Boot-log excerpt — the shipped image starting all processes and
  passing its self-check (`evidence/boot-excerpt.log`); the full
  verification-boot log is `image/serial6.log` (1 Dec 2026).

## Build

Requirements: **QNX SDP 8.0** (QNX Everywhere, free for non-commercial
use), host Linux, `qcc` target `gcc_ntox86_64`.

```
source ~/qnx800/qnxsdp-env.sh     # your SDP 8.0 location
make                              # x86_64 binaries in ./bin
```

## Run (QEMU target)

The `image/` directory is an `mkqnximage` project (QEMU, x86_64).
Its `local/snippets/system_files.custom` adds the five binaries and
`local/snippets/post_start.custom` launches them at boot and runs a
short self-check (`ls /dev/vitalguard`, `cat /dev/vitalguard/status`,
`pidin arg`).

```
cd image
mkqnximage --type=qemu --arch=x86_64 --build   # produces output/ifs.bin + output/disk-qemu
qemu-system-x86_64 -machine accel=tcg -cpu max -smp 2 -m 512 \
  -kernel output/ifs.bin \
  -drive file=output/disk-qemu,if=ide,index=0,format=raw \
  -serial mon:stdio -display none \
  -netdev user,id=n0 -device e1000,netdev=n0
```

This exact command line is what all verification boots in
`BUILD-LOG.md` / `evidence/` used. The VitalGuard processes do not
depend on networking; the stock image's guest networking/`sshd` has
known quirks (the image probes for a `vtnet` interface and its
`sshd` faults at boot) — everything in this project is driven from
the serial console, which is unaffected.

## Honesty note on timing

The demo runs under QEMU with TCG emulation, so guest timings are not
hardware-true real-time measurements. VitalGuard's claim is *relative*
determinism — the high-priority control loop holds its period while
low-priority load saturates the machine — and the numbers shown are
emulation-relative. Host-CPU contention visibly moves the guest's
latency numbers; `BUILD-LOG.md` records both a clean run and a
contended run rather than cherry-picking.

## License

MIT — see `LICENSE`.
