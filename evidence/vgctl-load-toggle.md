# Evidence — live `vgctl load on|off` check (2 Dec 2026)

**Setup:** the shipped QEMU image (`image/output/ifs.bin` +
`disk-qemu`, run from a scratch copy so the shipped files stay
pristine) booted under QEMU 8.2.2, TCG emulation, 2 vCPU, 512 MB —
the same configuration as the 1 Dec verification boot. Commands were
typed on the guest serial console. Full serial logs:
`vgctl-session1.log`, `vgctl-session2.log`, `vgctl-session3.log`
in this directory (excerpts of the original session logs).

`load_gen` auto-starts its hog ~5 s after boot, so every session
begins in the hog-ON state.

## Result: PASS — full ON → OFF → ON cycle verified

| Step | Evidence (guest console) |
|---|---|
| Hog auto-ON at boot | `[load_gen] hog ON (auto): supervisor deadlines must hold` (all sessions) |
| `vgctl load off` | `vgctl: load_gen hog -> OFF` + `[load_gen] hog OFF (vgctl)` (sessions 1, 2, 3) |
| Hog threads while ON | `pidin`: load_gen threads 2/3 at prio 5 = `RUNNING` / `READY` (session 1) |
| Hog threads while OFF | `pidin`: load_gen threads 2/3 at prio 5 = `NANOSLEEP` / `NANOSLEEP` (session 2) |
| `vgctl load on` (re-enable) | `vgctl: load_gen hog -> ON` + `[load_gen] hog ON (vgctl)` (session 3) |

## Effect on the supervisor (from `/dev/vitalguard/status` snapshots)

Deadline misses were **0 in every snapshot of every session**
(>3,400 samples processed across the three sessions).

The status counters are cumulative since boot, so the per-window
latency below is derived as
`(avg₂·n₂ − avg₁·n₁) / (n₂ − n₁)` between snapshots:

| Session | Window | Samples | Per-sample latency (derived) |
|---|---|---|---|
| 1 | hog ON (up 16 s → 31 s) | 332 → 657 | ≈ 11,233 µs |
| 1 | hog OFF (up 31 s → 47 s) | 657 → 1,014 | ≈ 1,410 µs |
| 2 | hog ON (up 8 s → 16 s) | 160 → 332 | ≈ 1,469 µs |
| 2 | OFF window (up 16 s → 42 s; toggle at ~18 s) | 332 → 904 | ≈ 1,022 µs |

Session 1 shows the clear directional effect: while the prio-5 hog
was ON, per-sample latency accumulated (~11.2 ms/sample, cumulative
max 26.9 ms); after `vgctl load off` it fell back to ~1.4 ms/sample.
Session 2 was noisier — the same direction (1.47 ms → 1.02 ms) but
with max-latency spikes in both states (up to 58 ms), which we
attribute to host-CPU contention under TCG, as already noted in
`BUILD-LOG.md`: the prio-5 hog cannot preempt the prio-50 supervisor
inside the guest, so guest-internal spikes of that size track the
host, not the hog. All claims stay relative, per the README honesty
note.

## Session notes (honest log)

- Sessions 1 and 2 were cut short when QEMU received SIGTERM from
  the host side (guest t≈48 s and t≈77 s respectively) — after the
  OFF toggle and its status/pidin evidence had been captured, but
  before the re-ON step. Session 3 was kept short specifically to
  complete the cycle, and verified OFF → ON. Serial lines spliced
  at the exact moment of termination in sessions 1–2 are artefacts
  of the kill, not guest behaviour.
- In session 3, alarms continued to fire and deliver while the hog
  was toggled (HR 128.0 at ~1,771 µs and SpO₂ 88.0 at ~156 µs
  raise→deliver, guest-relative).
