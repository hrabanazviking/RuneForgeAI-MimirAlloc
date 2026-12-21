# FIX-J006 — J-006 span validation on the Z-029 owner course (design notes)

Slice: FIX-J006 (MimirAlloc all-fixes campaign, ledger D7/test-j006).
Base: 6c7af65c11d7f7eca54184b6bff2420d308531c5.
Branch: yrsa/allfix-j006-validation. Gate: test-j006 25/0.

## The defect (DIAG-CLASSIFIED, reproduced at this base)

mimir_core_free's Z-029 owner-record course routed a same-thread
small free straight to tls_free_local with the span taken from the
owner record. No span-header validation ran on that course, so a
span whose header was corrupted after publication (magic, class,
carve/length relations) freed "successfully", its block entered
the TLS bin, and the corrupt span was re-served to the next
allocation. Replica probe at base: metadata_check=3 (the checker
flags the span), yet the corrupt free drops live_small 1 -> 0 and
the next malloc returns the same span/address. Probes 12, 13, 14,
16, 17, 18 fail on this root; 21/22 fail because bin residence
hides the in-band free list the probes corrupt; 23 hangs in an
unbounded registry walk inside the free course's settle
machinery (gdb: the hang is inside mimir_core_free, inlined
settle code; the settle judges' walks are the only unbounded
registry walks reachable there).

## Design: validate on the course, at O(1), before binning

The owner course now consults the same validators the central
course uses, applied to the owner record's span directly — no
registry walk, no lock, no shared-state writes added to the
fast path (all checks are reads of the span header, the pointer
arithmetic of the finder's per-span checks, and this thread's
own bin array):

1. span_header_is_live_for_free(span) — the Z-043 free-path
   validator, unchanged: magic/state/self-base/header-offset,
   class index<->size agreement, the Z-066 true-length check,
   usable_size == mapping_length - header, carve <= capacity.
   (Its identity half is factored out as span_identity_is_live
   and shared with the bin-hit serve check below.)
2. Position: ptr must be a carved object start of this span
   under the header's own class geometry — the finder's
   containment / stride / index < carve_count checks, minus
   the registry walk and the free-list walk. This is what
   refuses probe 14's second block (interior at the corrupted
   stride) while accepting its first, exactly as the central
   course does.
3. Free-head shape: span->free_head must be NULL or a valid
   free node of this span (span_free_node_valid). A wild head
   (probe 21) refuses the free; the head is never dereferenced.
4. Bin link-word scan (below): this thread's binned blocks of
   this span must all carry the cleared link word.

On any failure the free is REFUSED, silently, in the J-006
posture: the block stays LIVE, no counter moves, nothing is
binned, unlinked or unmapped, and the corrupt span is thereby
quarantined from re-service through this course (a later free
re-validates from the header as it then stands, so a restored
header frees cleanly — every probe's restore+free leg).

## The bin link-word invariant (probes 21/22)

A block held in a TLS bin is free stock whose in-band link
word (its first 8 bytes) no course reads: drains overwrite it
(tls_return_one_locked) and the Z-070 poison range starts past
it by design. FIX-J006 makes that word a maintained invariant:
every bin push (tls_free_local, tls_retire_locked,
tls_refill_locked) clears it to NULL. Two consumers:

- mimir_core_metadata_check now also scans the calling
  thread's bins (the only residence it could not see) and
  counts a non-NULL link word in a binned block as a
  violation. Probe 22's corrupted word — written into a
  bin-held block to close a free-list cycle — is thereby
  visible to the checker before it can reach any list.
- The owner free course's check 4 refuses a free into a span
  any of whose binned blocks carries a non-NULL link word:
  the span's free stock is provably not in its maintained
  shape, so the free is refused until the stock is clean
  (probe 22: refused while the cycle word stands, accepted
  after the probe restores it to NULL).

Under MIMIR_OOL_META the trial spans' no-block-byte invariant
owns their blocks, so the clearing and the scans are compiled
out there, exactly as the Z-070 poison is; under MIMIR_DEBUG
there are no bins and the legacy course already validates.

## The bin-hit serve check (probe 12's second half, probe 21)

A corrupt span must not be re-served. The TLS bin hit path
peeks the top block's span (owner record) before serving: if
the span's identity (check 1's identity half) fails, or its
free_head is not NULL-or-a-valid-node, the binned block is NOT
served. The allocation takes a locked slow serve through
tls_take_one_locked — which itself only serves spans passing
span_header_is_live + span_can_serve (a wild head serves by
carving, never by following the head; a magic-corrupt span is
bypassed for a fresh span) — and accounts the handout under
the lock exactly as the miss course does. Valid spans never
take this path: publication maintains both properties.
Probe 19's banked tolerance is preserved: pre-corruption bin
stock of a length-corrupt span still serves (its identity and
free_head are intact), while no refill or carve ever comes
from that span.

One refinement, probe 21's exact shape: when the identity is
intact and only the free_head is corrupt, span_can_serve's
rule is "serve by carving only". In bin residence the carve
stock is already materialised: the refill batch pre-carved
blocks sit in the bin in carve order, below any just-freed
blocks (which are the corrupted list's stock and must not
serve). tls_take_one_locked therefore reports each taken
block's source (pop vs carve) into a per-entry bin_carved
bit maintained beside bin_settled, and the hit path, on a
head-corrupt span, rotates the span's topmost carve-sourced
block to the bin top -- preserving every other entry's
order and bits -- and lets the ordinary hit serve it. The
block the probe names (the next carve in legacy order) is
exactly that stock. With no carve stock of the span in the
bin, the locked slow serve above runs instead (a genuine
carve, or a fresh span).

## Probe 23: bounded walks + a refusing judge (INC-J006-07)

The hang: with the span registry's head link self-cycled, the
free of the last live block of a span ran tls_free_local's
settle judges — settleable_effective_spans_of_class_locked /
settleable_spans_of_class_locked — whose registry walks had
no bound (INC-J006-07's named family). Two changes:

- Every span-registry walk in mimir_core.c that lacked the
  J-006 counter bound gains it: a start-captured bound of
  mimir_live_spans steps (a valid registry holds exactly
  that many nodes, and nodes only leave during a walk, so
  no valid walk is ever cut). On breach the walk stops;
  counting/search walks return what they have, which is
  the safe direction for every caller (fewer releases,
  acquire-fresh, truncated snapshot — corruption only).
- The two settleable walks return SIZE_MAX on breach, and
  tls_free_local runs them as a PRE-BINNING JUDGE whenever
  the free would settle (pending -1 making the span's
  effective live count reach 0 — the same condition that
  already took the lock for the settle tail, so no new
  lock on any path). On a corrupt verdict the pending unit
  is rolled back and the free is refused before binning:
  probe 23's free is refused (its span's registry is
  provably cyclic), and probe 24's free still faults in
  the same walk, as its grade expects — the walk reads the
  wild link's span fields, which no in-process check can
  validate without dereferencing (INC-J006-01 stands).

## What is deliberately NOT done

- No registry walk per free (the brief's constraint): the
  free course is O(1) header/position checks plus a scan of
  at most MIMIR_TLS_BIN_CAPACITY bin slots of one class.
- No change to the central courses, the Z-043 validator's
  relations, the checker relations, atfork handlers or init
  (FIX-ATFORK's territory). Locking added by this slice is
  inside the free course's own settle condition and the
  alloc slow serve, both pre-existing locked courses.
- No probe or threshold weakened; test_j006.c is untouched.
