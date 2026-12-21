# Z-043 mrq lost push - mechanism notes (FIX-Z043-MRQ)

## Symptom (Z043-DIAG, re-measured by this slice)

test-z043 S4 intermittently ends a run with exactly one block leaked:
the test-side pushed_ok total exceeds the drained-and-freed total by
1 and live_small sits at baseline + 1, while every queue's own mrq
counters are self-consistent (pushed == drained, pending == 0) and
every slot is clean at quiescence. This slice re-measured the rate
with the unmodified binary at 6c7af65c: 4 failures / 120 runs = 3.3%,
identical signature (diag: 2/60 at 6c7af65c, 1/30 at 0585c5cd).

## Where the loss actually sits - NOT the claim/publish window

Counters added inside a copy of the header (claims = head-CAS wins,
okret = MRQ_PUSH_OK returns) plus a per-queue post-join dump in a copy
of the test show, in failing runs, queues whose producer counted OK
returns the queue never recorded at all - in the limiting case a
queue with claims == okret == pushed == drained == 0 whose producer
counted pred_ok == 1. On every queue in every failing run,
claims == okret == pushed == drained: the in-queue claim/publish
protocol (CAS claim, pointer store, release stamp store; acquire
stamp load in drain) never lost an entry.

The lost OKs were executed against queue storage whose mrq_init had
not yet run (or was still running), and the subsequent mrq_init wiped
every trace of them (head, pushed, slot stamp, ptr), leaving the
queue's books perfectly consistent and the block leaked.

Trigger: the S4 setup loop in test_z043_free_storm.c (phase_owners32)
performs, in a single loop iteration t, mrq_init(&queues[t]), job
setup, and pthread_create(owner t). Owner t pushes into
queues[(t+1) % 32] - storage the loop only initializes in iteration
t+1. Between the create and that init, the target queue is still
zeroed static storage, and a zeroed mrq_t is indistinguishable from
an initialized empty queue at slot 0 (head == 0, slots[0].seq == 0
== head), so the first push into it claims, publishes, returns
MRQ_PUSH_OK and surrenders the block - and the pending mrq_init then
resets the queue to empty, erasing the entry. Pushes landing while
mrq_init itself executes can lose further entries the same way (its
memset / stamp writes overwrite in-flight state), which is how
gaps of +2..+4 per queue appear when the window is widened.

Decisive experiments (Mimir, aarch64, instrumented builds):
- Window widened (delay inserted between pthread_create and the
  next iteration's mrq_init): 10/10 runs FAIL, multiple queues per
  run, pred_ok exceeding okret by 1-4 per affected queue, including
  all-zero queues with pred_ok >= 1.
- Window removed (setup split: init all queues, then create all
  threads; no other change): 300/300 runs PASS (p ~= 3e-5 under the
  old 3.3% rate).
- Micro-test (one producer given a 50 ms head start against zeroed
  storage, then mrq_init): original header - first push returns
  MRQ_PUSH_OK (head=1, pushed=1, seq0=1, ptr set); after mrq_init,
  pushed=0, drained=0, pending=0: the entry is gone and the books
  are clean. Fixed header - every pre-init push returns
  MRQ_PUSH_FULL and nothing is recorded.
- Init-race stress (producer pushes continuously into zeroed
  storage while main inits mid-stream; every OK sentinel must be
  drained exactly once): original header FAILS 20/20 rounds, losing
  exactly one push per round (ok=257 vs drained=256, or the wiped
  pre-init claim at mrq.pushed=0). Fixed header PASSES 20/20 rounds
  (pre-init pushes all report FULL; the caller keeps its blocks).

Every other mrq user in the tree initializes before the creates that
use the queue (test_z030 phases; S3 in the same file - mrq_init at
line 511 precedes the producer creates at line 520; probes z030 and
z043), and none of them exhibits the failure. S3, with correct setup
order in the same binary, never failed in any sample.

## The fix (this header)

Pushing into storage whose initialization has not been published is
a publication-ordering defect at the queue's boundary: mrq_init
wrote the queue's fields with no ordering guarantee, and mrq_push
accepted the storage as a live queue based on stamps that are
bit-identical before and after initialization at slot 0. The fix
completes the queue's publication discipline:

- mrq_init finishes by release-storing a new `ready` flag, AFTER
  every field and slot stamp has been initialized. Initialization
  is now a publication, with the same release discipline the header
  already uses for slot publication.
- mrq_push acquire-loads `ready` before anything else. If the flag
  is not set, the push returns MRQ_PUSH_FULL - the caller keeps its
  block and frees it itself (the counted bypass outcome the design
  already specifies for a full queue). This path touches no counter:
  init may still be writing them, and nothing the push does may be
  lost by, or lost to, the concurrent init.
- A push that observes ready == 1 is ordered after the whole
  initialization (release/acquire pair on `ready`), so the head and
  stamp state it claims against is fully initialized. The existing
  claim/publish window is unchanged.

Re-initializing a queue that is already live (ready == 1, producers
pushing) remains a caller error, exactly as the header has always
specified for retiring live storage; the fix defines only the
first-init boundary, which is where the loss occurred.

## Memory ordering / architecture note

The mechanism is not an ARM weak-ordering effect and would occur on
x86 TSO as well: it is a logical race (use-before-publication of
the queue object), not a reordering of stores within a correctly
synchronized protocol. No store in the push or drain path needed
strengthening. What was missing was ordering at the object's birth:
initialization had no release publication and first use had no
acquire check. With the flag, the release/acquire pair on `ready`
provides the happens-before edge init -> first push on any
architecture.

## Proof with the fix (test file untouched)

- test-z043 serial loop: 100/100 runs, all 42 checks / 0 failures
  (pre-fix rate 3.3%: 100 clean runs is p ~= 0.035 under the old
  rate; combined with the 300/300 reordered-setup runs and the
  stress pair above, the window is closed).
- Init-race stress: 20/20 rounds PASS (original header: 20/20 FAIL).
- Pure-queue stress (init-first geometries A ring32 and B 16->1):
  PASS, normal path unchanged.
- Neighbours: test-z030 86/0 PASS; run_z030.sh red path (lossy
  mutant) still FAILS as required; run_z043.sh PASS 42/0 with both
  mutants (lossy queue, drop-free) still FAILING as required;
  probe_z030 and probe_z043 build and run via their runners.
- No assertion or check in any test is modified; test_z043's file
  is untouched. The library is untouched (mrq is test-only).

*FIX-Z043-MRQ, MimirAlloc all-fixes campaign, 2026-12-21.*
