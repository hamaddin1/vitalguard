# Priority inversion / priority isolation — what VitalGuard does and does not demonstrate

## Demonstrated live: priority *isolation*

The runnable demo in the existing binaries is priority isolation,
verified on 2 Dec 2026 (see `vgctl-load-toggle.md`): two CPU-hog
threads at FIFO priority 5 saturate the guest while the supervisor's
control thread at FIFO priority 50 keeps processing every sensor
sample — deadline misses stayed at **0** across >3,400 samples, and
`pidin` shows the hog threads `RUNNING`/`READY` when enabled and
`NANOSLEEP` when toggled off. QNX's strict priority scheduling, not
any application trick, is what starves the hog.

## Not demonstrated: a measured priority-*inversion* scenario — and why

A classic inversion measurement needs three threads and a lock:

1. a **low**-priority thread that **holds a lock for a long time**,
2. a **medium**-priority thread that spins (blocking the low thread
   from running and releasing the lock),
3. a **high**-priority thread that **waits on the lock**, with its
   wait time measured with inheritance on vs. off.

The existing binaries cannot produce this, for concrete structural
reasons (verified by reading the sources, not assumed):

- The only application mutex is the supervisor's state lock
  (`g_lock` in `src/supervisor.c`), created with
  `PTHREAD_PRIO_INHERIT`. It is **intra-process**: the only threads
  that ever take it are the supervisor's own receive thread
  (prio 50) and its dashboard thread. The prio-5 hog is a *separate
  process* and never touches this mutex — cross-process inversion
  would need a mutex in shared memory, which the design does not
  have.
- The lock is never held across anything slow: `process_sample()`
  holds it for a few dozen field updates and
  `fill_status()` for one struct copy. There is no code path that
  holds it across IPC, a sleep, or I/O, so there is no "long hold"
  for a medium thread to amplify.
- QNX message passing itself applies priority inheritance
  automatically (a server thread inherits the priority of the
  client it is serving), so the IPC paths have no unbounded
  inversion to measure either.

Conclusion: the `PTHREAD_PRIO_INHERIT` mutex is a *defensive design
property* (a lock holder can be priority-boosted, so the wait is
bounded by construction), and the honest, measurable claim for the
submission is **priority isolation** plus deadline accounting. A
dedicated inversion micro-benchmark (three threads + a deliberately
long-held lock, inheritance toggled via `pthread_mutexattr_setprotocol`)
would be new code written only to be measured; it was not built in
this phase, and no before/after inversion numbers are claimed.
