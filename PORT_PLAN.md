# MimirAlloc — x86-64 Port Plan (MA2 / W15)

- Repo: hrabanazviking/RuneForgeAI-MimirAlloc
- Base (governing): remote main 6e327086500ea8aa1cd0850d82373f3cd6ffab7b
  (verified by `git fetch origin` + `git ls-remote origin refs/heads/main`
  on Mimir, 2026-12-18; local main in ~/mimiralloc-forge was 336 commits
  behind and was NOT used as the base — this plan's worktree was created
  directly from origin/main.)
- Author slice: MA2-W15, branch yrsa/ma2-port-plan, worktree ~/mimiralloc-ma2-w15
- Status of this document: PLAN ONLY. It implements nothing, changes no
  code, and claims no x86-64 support. Implementation happens slice by
  slice below, each banked separately and integrated only by MA10.
- Reconciliation: MA1's campaign staging had not been appended to the
  swarm state when this plan was written. This plan stands on the repo
  at the governing base above plus the MA2 audit design in the W15
  brief. When MA1 staging lands, MA10 reconciles names/numbering:
  slice IDs P-01..P-15 here are stable identifiers — renumbering, if
  needed, is a mapping table appended by MA10, never a silent rewrite
  of banked slice records.

## 1. Ground facts from the repo at the governing base

- Verified platform today is exactly one: Linux AArch64, glibc, 16 KiB
  pages — VERIFIED-RUN in docs/SUPPORTED_PLATFORMS.md, full suite
  recorded as `CHECKS: 4590 run, 0 failed`, dynamic ABI exactly the
  four symbols mimir_malloc / mimir_free / mimir_calloc / mimir_realloc
  in that document's baseline wording (the public header at this base
  declares the wider namespaced surface built since: aligned_alloc,
  posix_memalign, usable_size, stats, trim, reallocarray, memalign
  family — P-10 must enumerate the surface from the header and the
  .map files at its own base, not from this paragraph).
- x86-64 in docs/SUPPORTED_PLATFORMS.md: Status OWED. Verbatim sense:
  nothing was run; the x86-64 run of the portable suite is owed in
  full; Phase 3 exit is UNMET for exactly this reason. Any x86-64 use
  today is untested, not merely unbenchmarked.
- Port surface (the ONLY files implementation slices may touch,
  per-slice lists below narrow this further):
  include/mimir_alloc.h, src/api/* (mimir_alloc.c, mimir_alloc.map,
  mimir_interpose.c, mimir_interpose.map), src/core/* (mimir_core.c,
  mimir_core.h), src/platform/* (mimir_platform.c, mimir_platform.h),
  Makefile, tests/*, plus the two named docs in P-13/P-14.
  Anything outside this surface is out of scope for the port and
  needs a new slice approved by MA10 / the coordinator.
- Existing seam that the port builds on (do not reinvent it):
  src/platform/mimir_platform.h is the ONLY layer permitted
  platform-specific code; it exposes runtime page-size discovery
  (sysconf(_SC_PAGESIZE), checked, never a fixed constant), mapping
  acquire/release/grow, and the one global lock. Upper layers consume
  it and must never name an OS facility directly.
  docs/PAGE_SIZE_PORTABILITY.md (D-003) already proved: no production
  source uses a fixed page-size constant; core derives every page
  quantity from mimir_platform_page_size(); x86-64 hosts normally
  report 4096, the AArch64 host reports 16384 — both are host facts
  discovered at runtime, never assumptions in code.
- Atomics already in tree use GCC __atomic_* builtins with explicit
  orderings (e.g. __ATOMIC_RELAXED contention/shard counters in
  src/platform/mimir_platform.c). x86-64's stronger hardware memory
  model (TSO) must never be used as a reason to weaken a stated
  ordering — see Never-Do rules.

## 2. The audit wave this plan consumes

Twelve audits run in parallel on branches yrsa/ma2-port-audit-* and
 yrsa/ma2-port-*. Every implementation slice below names the audit(s)
it feeds from. Universal entry rule, stated once and repeated per
slice: a slice may start only when (a) its named audit(s) are BANKED
on the remote (branch pushed, ls-remote verified, MA10 aware), AND
(b) every severity-1 finding in those audits is TRIAGED — fixed,
converted into an explicit task inside that slice, or formally
accepted in writing by MA10 with a reason. Severity-1 = would break
correctness, ABI, memory safety, or a public claim on x86-64.
Severity-2/3 findings do not block entry; they are listed in the
slice's opening note and either taken or explicitly deferred.
A slice that discovers a new severity-1 issue mid-flight stops,
files it against the owning audit, and does not paper over it.

| Audit key | Branch pattern (as briefed) | Feeds slices |
|---|---|---|
| core | yrsa/ma2-port-audit-core | P-06, P-11 |
| platform | yrsa/ma2-port-audit-platform | P-01, P-03 |
| ABI | yrsa/ma2-port-audit-abi | P-09, P-10, P-13 |
| build | yrsa/ma2-port-audit-build | P-02 |
| tests | yrsa/ma2-port-audit-tests | P-11, P-15 |
| claims | yrsa/ma2-port-audit-claims | P-12, P-14 |
| page-size | yrsa/ma2-port-pagesize | P-01 |
| atomics | yrsa/ma2-port-atomics | P-04 |
| geometry | yrsa/ma2-port-geometry | P-05 |
| seams | yrsa/ma2-port-* (seams audit) | P-03, P-09 |
| runtime | yrsa/ma2-port-* (runtime audit) | P-07 |
| threads | yrsa/ma2-port-* (threads audit) | P-08 |

If an audit branch name on the remote differs from the pattern,
MA10 records the exact banked branch + commit in the slice's opening
note; the audit KEY above, not the branch string, is the dependency.

## 3. Universal banking rule (every slice, no exceptions)

1. One worker, one worktree, one branch per slice:
   yrsa/ma2-port-pNN-<short-name>, created from the then-current
   remote main (fetch + remote-diff BEFORE branching and again
   before pushing).
2. Commit on that branch only. Push with an explicit refspec:
   git push origin HEAD:refs/heads/yrsa/ma2-port-pNN-<short-name>
3. Verify the push moved: git ls-remote origin refs/heads/<branch>
   must show the exact commit hash in the slice's bank report.
   A push without an ls-remote line is not banked.
4. Do NOT merge to main. MA10 integrates, in plan order, after the
   slice's battery is green. Conflicts at integration are MA10's
   to resolve or bounce back — slices never rebase main themselves.
5. Never touch README.md. Docs changes are limited to the files a
   slice explicitly lists (P-13, P-14 only for docs/).
6. Every slice report carries: base hash, branch, commit hash,
   ls-remote line, battery command(s) + real output tally, and the
   list of files changed (git diff --stat against its base).
   Proof = real build + real run on a real host. No mock mode.

## 4. Universal purpleraider gates (any slice running there)

purpleraider (the x86-64 Z13) is shared, heavy iron. A slice may
start a run there only when ALL hold, checked in the same command
that launches the run and recorded in the slice's evidence:
uptime >= 30 minutes; machine calm (no competing heavy job the
worker started or can see running); MemAvailable > 100 GiB
(from /proc/meminfo, value quoted in the evidence). Runs are
serialised with flock (a named lock file per battery, e.g.
/tmp/mimiralloc-ma2-<slice>.lock — flock -n, fail = wait/report,
never kill a holder). No massive test on a just-booted machine.
No permanent service, watchdog, or timer is installed by any slice.

## 5. Ordered slice list — P-01 .. P-15

Order rationale: page-size/platform seam first (everything else
stands on discovered geometry and mappings), then build, then the
platform seam completed, atomics and geometry (the two places x86-64
silently differs from AArch64), then core, runtime, threads, API,
then ABI verification, tests, claims, docs, and only finally the
full suite on purpleraider. A later slice never compensates for an
earlier slice skipped: if P-01..P-05 are not all banked, core work
(P-06) does not start.

---

### P-01 — Page-size seam on x86-64: runtime discovery proven at 4 KiB
- Goal: Prove the existing runtime page-size discovery and all
  page-derived arithmetic behave correctly on an x86-64 host whose
  page size is 4096, with no fixed constant introduced anywhere.
- Files it may touch: src/platform/mimir_platform.c,
  src/platform/mimir_platform.h, tests/platform/*,
  tests/core/test_core.c (page-derived cases only). No other files.
- Entry condition: page-size audit banked + its severity-1 findings
  triaged; AND platform audit banked + its severity-1 findings
  triaged.
- Battery: existing — tests/platform test (test_platform),
  test_core, test_b007, test_c005, test_c006 page-boundary cases on
  AArch64 (regression) AND on x86-64. New proof — a small probe under
  tests/platform/ that prints sysconf(_SC_PAGESIZE), asserts it is
  a power of two, asserts usable_offset == page_size and every
  mapped length is a whole number of pages, run on purpleraider
  under the Section 4 gates; grep evidence that no literal 4096 /
  16384 / 0x1000 page assumption was added (diff-scoped grep in the
  bank report).
- Banking rule: Section 3, branch yrsa/ma2-port-p01-pagesize.
- MA3 need served: MA3 page-geometry battery — the differential
  4 KiB vs 16 KiB comparison is meaningless until discovery is
  proven on the 4 KiB side first.

### P-02 — Build on x86-64: Makefile, compiler, and flags without drift
- Goal: Make the shipped Makefile build the library and the portable
  test set cleanly on x86-64 Linux/glibc with no AArch64-only flag,
  assumption, or warning waived away.
- Files it may touch: Makefile only, plus build-probe scripts under
  tests/* if the build audit names one. No source files.
- Entry condition: build audit banked + its severity-1 findings
  triaged. May run in parallel with P-01 (disjoint files).
- Battery: existing — `make`, `make lib`, `make static-lib` and the
  default `make test` target set on x86-64; the same on AArch64 as
  regression (no target lost, no flag changed for AArch64). New
  proof — a recorded clean-tree build log on purpleraider (Section 4
  gates) with compiler name/version, `uname -m`, and zero new
  warnings; any -march/-mcpu style flag must be shown absent or
  explicitly gated per-arch in the Makefile diff.
- Banking rule: Section 3, branch yrsa/ma2-port-p02-build.
- MA3 need served: MA3 harness reproducibility — every later MA3
  run must be buildable from a clean tree by the harness alone.

### P-03 — Platform seam completed for x86-64: mappings, mremap, lock
- Goal: Close every platform-seam gap the audits found (map
  acquire/release, map_grow/mremap behaviour, global lock init)
  inside src/platform only, keeping the published seam interface
  unchanged in shape.
- Files it may touch: src/platform/mimir_platform.c,
  src/platform/mimir_platform.h (comment/contract clarification
  only; no signature change without P-10 review), tests/platform/*,
  tests/core/test for mremap (test_z052) only.
- Entry condition: platform audit banked + severity-1 triaged; AND
  seams audit banked + its severity-1 findings triaged; AND P-01
  and P-02 banked.
- Battery: existing — test_platform, test_z052_mremap, test_d003 /
  test_d005 platform targets, on both arches. New proof — an x86-64
  recorded run showing map_grow both outcomes handled (extended in
  place and relocated) or, if the host only produces one outcome,
  the evidence says so plainly and the other path stays covered by
  the AArch64 record; lock acquire/release stress from the existing
  platform tests with the contention tally read out.
- Banking rule: Section 3, branch yrsa/ma2-port-p03-platform.
- MA3 need served: MA3 platform battery — mapping lifecycle and
  grow/shrink differentials between AArch64 and x86-64.

### P-04 — Atomics and memory ordering: prove, never weaken
- Goal: Audit-driven verification that every atomic operation and
  ordering in the tree is correct on x86-64 TSO and remains exactly
  as strong as on AArch64 — changing code only where the atomics
  audit proves a real defect.
- Files it may touch: src/platform/mimir_platform.c,
  src/core/mimir_core.c (atomic sites only), tests/concurrency/*.
  No ordering may be relaxed in this slice (see Never-Do).
- Entry condition: atomics audit banked + its severity-1 findings
  triaged; AND P-03 banked.
- Battery: existing — test_d004, test_z030_remote_queue,
  test_z043_free_storm, test_e008_threads on both arches. New
  proof — a per-site ordering table (in the slice doc/recorded run,
  not a new public doc) listing every __atomic_* site, its ordering,
  and why that ordering is required on AArch64; the x86-64 proof is
  that the same source passes the concurrency set under load on
  purpleraider (Section 4 gates), plus a diff assertion: no
  __ATOMIC_* constant was weakened anywhere in the slice diff.
- Banking rule: Section 3, branch yrsa/ma2-port-p04-atomics.
- MA3 need served: MA3 concurrency/ordering battery — MA3 stresses
  exactly these sites; P-04 gives MA3 the site table to aim at.

### P-05 — Geometry: size classes, alignment, descriptor layout on x86-64
- Goal: Prove allocator geometry — size classes, fundamental
  alignment, the 96-byte descriptor layout and its offsets, cache-
  line padding rules — is identical or correctly derived on x86-64,
  where natural alignment and cache-line size are the classic traps.
- Files it may touch: src/core/mimir_core.c, src/core/mimir_core.h,
  tests/core/*, tests/contract/test_z073_aligned_contract.c and
  aligned/usable tests under tests/abi/* (test files only where a
  test itself encoded an AArch64 assumption).
- Entry condition: geometry audit banked + its severity-1 findings
  triaged; AND P-01 banked (geometry derives from discovered page
  size).
- Battery: existing — test_core, test_b007, test_c006 (descriptor
  expectations), test_z073 aligned contract, test_e006 aligned
  surface, on both arches. New proof — an x86-64 probe printing
  sizeof/offsetof for the descriptor, max_align_t, and the returned-
  pointer alignment for every size class, diffed against the
  AArch64 record; any difference must be either (a) proven derived
  from a runtime value, or (b) filed as severity-1 — never silently
  accepted.
- Banking rule: Section 3, branch yrsa/ma2-port-p05-geometry.
- MA3 need served: MA3 geometry/alignment battery and the
  AArch64-vs-x86-64 differential record MA3 publishes.

### P-06 — Core allocator on x86-64: the portable core, unmodified in contract
- Goal: Bring src/core to a full passing run on x86-64, fixing only
  what the core audit proves is arch-dependent, with every contract
  case (zero-size D-013 posture, calloc overflow, realloc failure
  preservation, errno-not-promised) behaving identically.
- Files it may touch: src/core/mimir_core.c, src/core/mimir_core.h,
  tests/core/*, tests/contract/*.
- Entry condition: core audit banked + its severity-1 findings
  triaged; AND P-01, P-03, P-04, P-05 all banked.
- Battery: existing — the full core/contract set: test_smoke,
  test_core, test_b007, test_c005, test_c006, test_c007, test_c008,
  test_g003..test_g008, test_h001, test_z048, test_z050, on x86-64
  and as AArch64 regression. New proof — the recorded x86-64 run
  file for this slice under tests/core/ following the repo's
  recorded_run_* convention, with CHECKS tally quoted; a tally
  lower than the AArch64 set must name every missing check and why.
- Banking rule: Section 3, branch yrsa/ma2-port-p06-core.
- MA3 need served: MA3 core correctness battery — this is the main
  body of evidence MA3 re-runs independently.

### P-07 — Runtime: initialisation, startup ownership, teardown on x86-64
- Goal: Prove allocator runtime behaviour — first-call init, no
  constructor dependency, startup ownership (E-008 cases), load /
  unload and drain behaviour — is identical on x86-64.
- Files it may touch: src/core/mimir_core.c (init/teardown paths
  only), src/api/mimir_alloc.c, tests/abi/test_e008_*,
  tests/core/* drain/unload tests (test_h001, test_g008).
- Entry condition: runtime audit banked + its severity-1 findings
  triaged; AND P-06 banked.
- Battery: existing — test_e008 (first/threads/mixed), test_h001,
  test_g008 load/unload, on both arches. New proof — an x86-64
  dlopen/dlclose cycle record (repeated cycles, no growth — the
  H-001 measurement form) run on purpleraider under Section 4
  gates, recorded in the slice's recorded_run file.
- Banking rule: Section 3, branch yrsa/ma2-port-p07-runtime.
- MA3 need served: MA3 lifecycle battery (init, dlopen cycles,
  unload drain) in the independent proof run.

### P-08 — Threads: TLS, thread exit, remote free, free-storm on x86-64
- Goal: Prove the threading behaviour — TLS caches, thread-exit
  handling, cross-thread (remote) free, shard/global lock order —
  under real multithreaded load on x86-64.
- Files it may touch: src/core/mimir_core.c, src/platform/
  mimir_platform.c (lock/TLS sites only), tests/concurrency/*,
  tests/contract/test_z028_tls_contract.c.
- Entry condition: threads audit banked + its severity-1 findings
  triaged; AND P-04 and P-06 banked.
- Battery: existing — test_d004, test_z028_tls_contract,
  test_z030_remote_queue, test_z043_free_storm, test_e008_threads,
  test_g006 thread-exit, on both arches. New proof — a sustained
  x86-64 free-storm + remote-queue run on purpleraider (Section 4
  gates, flock-serialised) with thread counts and check tallies
  recorded; no ordering weakened to make it pass (P-04 table is
  the reference; a failure here goes back to P-04, it is not
  patched locally by relaxing an ordering).
- Banking rule: Section 3, branch yrsa/ma2-port-p08-threads.
- MA3 need served: MA3 multithread battery and soak pre-condition —
  MA3's long soak assumes P-08's storm proof exists.

### P-09 — API layer and interposition surface on x86-64
- Goal: Bring the L1 API layer (and, only as far as the seams audit
  scopes it, the interposition translation unit) to a verified
  x86-64 build and run, with symbol visibility exactly as the .map
  files state.
- Files it may touch: src/api/mimir_alloc.c, src/api/
  mimir_alloc.map, src/api/mimir_interpose.c, src/api/
  mimir_interpose.map, tests/abi/* (link/binding tests only).
- Entry condition: seams audit banked + its severity-1 findings
  triaged; AND ABI audit banked + its severity-1 findings triaged
  (visibility is an ABI question); AND P-06, P-07 banked.
- Battery: existing — test_e002, test_e003_static, test_e004,
  test_e005 (+dyn), test_f003, test_f005, lib and static-lib
  targets, on both arches. New proof — `nm -D --defined-only` dump
  of the x86-64 shared object in the slice's recorded run, diffed
  symbol-for-symbol against the AArch64 dump at the same base;
  the diff must be empty, or every differing symbol is severity-1.
  No global interposition is claimed by this slice (the Phase 13
  exit posture stands until MA3 + a separate decision change it).
- Banking rule: Section 3, branch yrsa/ma2-port-p09-api.
- MA3 need served: MA3 ABI/link battery — MA3 starts from this
  symbol dump as the expected set.

### P-10 — ABI verification on x86-64: header, symbols, calling convention
- Goal: Verify the public ABI surface on x86-64 as a whole: header
  compilable as C and C++, every declared entry point present with
  the documented signature/behaviour, struct-free surface confirmed
  (no layout promise smuggled in), version-script honoured.
- Files it may touch: include/mimir_alloc.h (only if the ABI audit
  proves a header defect; any such change is listed line-by-line in
  the bank report for MA10), tests/abi/*, src/api/*.map (only on a
  proven mismatch, likewise listed). No core/platform changes.
- Entry condition: ABI audit banked + its severity-1 findings
  triaged; AND P-09 banked.
- Battery: existing — the full tests/abi set: test_e002..test_e008,
  header_only_* C and C++ probes, test_z074..test_z083 surface
  tests, test_z088, test_z089, probe_z104 / test_z105 line, on
  x86-64 and as AArch64 regression. New proof — the ABI inspection
  record for x86-64 under tests/abi/ following the recorded_run_*
  convention, including nm output, header-only C and C++ compile
  results, and the zero-size/errno cases (Z-078/D-013) re-run and
  quoted. This slice VERIFIES the ABI; it does not extend it.
- Banking rule: Section 3, branch yrsa/ma2-port-p10-abi.
- MA3 need served: MA3 ABI battery — P-10's inspection record is
  the checklist MA3 re-executes independently on purpleraider.

### P-11 — Test-suite port: every test that should run on x86-64, running
- Goal: Reconcile the whole existing suite against x86-64: each test
  is run, fixed where the test itself encoded an AArch64/host
  assumption (the D-003 INC-D003-01 pattern), or explicitly listed
  as not-applicable with a reason — none silently skipped.
- Files it may touch: tests/* (all test dirs), Makefile (test
  targets only). No production source — a production failure found
  here is filed back to its owning slice (P-01/P-03/P-05/P-06).
- Entry condition: tests audit banked + its severity-1 findings
  triaged; AND core audit banked + severity-1 triaged (test
  expectations lean on it); AND P-06..P-10 banked.
- Battery: existing — the entire Makefile test target list plus
  every tests/*/run_*.sh, enumerated in the slice record with a
  per-test verdict: PASS / FIXED-IN-TEST / NOT-APPLICABLE+reason.
  New proof — the enumeration table itself, checked by counting:
  targets in the Makefile == rows in the table; AArch64 full-suite
  regression run in the same slice (the 4590-check baseline form).
- Banking rule: Section 3, branch yrsa/ma2-port-p11-tests.
- MA3 need served: MA3 full-battery definition — MA3 runs exactly
  the set P-11 enumerates; anything not in the table is out of
  MA3's scope by definition, which is why the table must be complete.

### P-12 — Claims reconciliation: nothing said that was not run
- Goal: Walk every public claim (docs, header comments, SECURITY.md
  posture, limitations register) against the new x86-64 evidence and
  downgrade or correct any claim the evidence does not carry —
  before any platform-support wording is proposed in P-14.
- Files it may touch: no code. A findings document under docs/
  named in the slice's opening note, plus proposed correction text
  (as a proposal list, applied by MA10). It does NOT edit
  docs/SUPPORTED_PLATFORMS.md (that is P-14) and never README.
- Entry condition: claims audit banked + its severity-1 findings
  triaged; AND P-11 banked.
- Battery: existing — no test run; the battery is documentary:
  every claim row cites the banked recorded_run or doc that carries
  it, and every x86-64 row cites P-slice evidence or is marked
  OWED. New proof — the claims table itself, with a count: claims
  checked == claims in the claims audit's inventory.
- Banking rule: Section 3, branch yrsa/ma2-port-p12-claims.
- MA3 need served: MA3 claims gate — MA3's verdict wording may not
  exceed P-12's reconciled claim set.

### P-13 — ABI notes for x86-64: docs/ABI_NOTES_X86_64.md
- Goal: Write the standing x86-64 ABI notes document: the verified
  symbol set, calling-convention facts actually checked, alignment
  guarantees as proven in P-05/P-10, zero-size and errno posture,
  symbol-versioning status, and every deliberate non-promise.
- Files it may touch: docs/ABI_NOTES_X86_64.md (new file, this
  slice only) and nothing else.
- Entry condition: ABI audit banked + severity-1 triaged; AND
  P-10 banked (the notes record P-10's verification, they do not
  anticipate it). This slice may run in parallel with P-11/P-12.
- Battery: existing — no new test run; every factual line in the
  document must cite a banked P-slice recorded run or the AArch64
  ABI inspection (docs/AARCH64_ELF_ABI_INSPECTION.md) as its
  counterpart. New proof — a citation check in the bank report:
  lines with an evidence citation == total factual lines, and an
  explicit `nm` symbol list in the doc that matches P-09's dump.
  The document must state, in its first section, that the header
  itself says the surface is not a stable ABI (U-03 posture) unless
  and until a separate decision changes that — the notes describe
  what was verified, they do not promote the ABI to stable.
- Banking rule: Section 3, branch yrsa/ma2-port-p13-abi-notes.
- MA3 need served: MA3 ABI battery's reference document — the
  checklist and expected values MA3 verifies against.

### P-14 — SUPPORTED_PLATFORMS update: hand-edit proposals for MA10
- Goal: Prepare the exact hand-edit proposals that would move the
  x86-64 row of docs/SUPPORTED_PLATFORMS.md from OWED to the grade
  the evidence actually carries, for MA10 to apply by hand.
- Files it may touch: this slice delivers PROPOSAL TEXT ONLY — a
  proposal file under docs/ named in its opening note (e.g.
  docs/SUPPORTED_PLATFORMS_X86_64_PROPOSAL.md) containing the
  verbatim replacement block for the x86-64 section, the evidence
  citations for every sentence, and the grade justification in the
  M-006 taxonomy (VERIFIED-RUN only if P-15 has banked a full pass;
  otherwise PARTIAL-RUN with the owed remainder named). The slice
  does NOT edit docs/SUPPORTED_PLATFORMS.md itself: MA10 applies
  the hand-edit, so the shipped document never changes inside a
  worker slice. Never README, never SUPPORTED_TARGETS.md.
- Entry condition: claims audit banked + severity-1 triaged; AND
  P-12 banked. The VERIFIED-RUN form of the proposal additionally
  requires P-15 banked; a PARTIAL-RUN proposal may bank earlier.
- Battery: existing — none (documentary slice). New proof — the
  proposal's internal check: every sentence in the proposed block
  carries a citation to a banked recorded run; the proposed grade
  is the LOWEST grade any cited battery supports; the consumer
  sentence matches the grade (no `expect the recorded suite
  result` wording unless P-15's full pass is the citation).
- Banking rule: Section 3, branch yrsa/ma2-port-p14-platforms-doc.
- MA3 need served: MA3 exit wording — MA3's final verdict and the
  shipped platform document must say the same thing; P-14 is the
  single place that wording is drafted.

### P-15 — Full x86-64 suite on purpleraider: the gate run
- Goal: One complete, recorded, flock-gated run of the entire
  P-11-enumerated suite on purpleraider against the integrated
  tree (all prior slices integrated by MA10), producing the
  evidence packet MA3's independent battery is based on.
- Files it may touch: tests/abi/recorded_run_* (the run record for
  this gate, following repo convention) and the run's evidence
  files under tests/* only. NO source, Makefile, header, or doc
  changes: any failure is filed back to its owning P-slice and
  P-15 re-runs after that slice re-banks and MA10 re-integrates.
- Entry condition: tests audit banked + severity-1 triaged; AND
  P-01..P-14 banked and integrated by MA10 (P-14 may bank in its
  PARTIAL-RUN form before this slice; its VERIFIED-RUN form, if
  any, follows this slice). AND the Section 4 purpleraider gates
  verified at launch: up >= 30 min, calm, MemAvailable > 100 GiB,
  flock held for the whole run.
- Battery: existing — the complete suite: default make test set,
  all per-slice targets (platform, core, contract, concurrency,
  abi, fuzz PASS line as in the Phase 13 record form), plus the
  soak form from Phase 13 M-005 if MA10 scopes it in. New proof —
  the recorded run packet itself: host facts (uname -a, getconf
  PAGESIZE, compiler version, MemAvailable at launch, uptime),
  per-target tallies, a total CHECKS tally directly comparable to
  the AArch64 4590/0 baseline, nm symbol dump, and wall time.
  PASS means: zero failed checks, or every failure matched to a
  pre-existing known-failure record that also fails on AArch64
  (named, e.g. the g008 known line in the Phase 13 record) — a
  failure unique to x86-64 is a FAIL of this gate, full stop.
- Banking rule: Section 3, branch yrsa/ma2-port-p15-gate-run.
- MA3 need served: this IS MA3's input packet — MA3 re-runs the
  battery independently; P-15 proves the battery is runnable and
  green once, MA3 proves it was not a fluke or a friendly run.

## 6. What the port must NEVER do

1. Never change the public ABI silently. Any change to
   include/mimir_alloc.h, a .map file, the exported symbol set, a
   signature, or a documented behaviour requires: the ABI audit or
   P-10 to name it, the change listed line-by-line in the slice's
   bank report, and MA10's explicit integration decision. A symbol
   appearing or disappearing without that trail is severity-1.
2. Never weaken an ordering to make x86 pass. No __ATOMIC_* ordering
   may be relaxed, no lock removed or narrowed, no fence dropped,
   on the grounds that x86-64 TSO does not need it. The source must
   stay correct on AArch64's weaker model; an x86-only pass bought
   by weakening is a defect, and P-04/P-08 must bounce it.
3. Never claim support before MA3's battery runs. No slice —
   including P-14's proposal and P-15's green gate run — may state
   or imply that x86-64 is supported, verified, or stable. The
   strongest wording available before MA3 is the graded taxonomy
   language tied to cited evidence (PARTIAL-RUN / a recorded gate
   pass), and docs/SUPPORTED_PLATFORMS.md changes only by MA10's
   hand after MA3. Likewise: no global interposition claim, no
   stable-ABI claim, no benchmark-superiority claim — the Phase 13
   limitations posture stands until separately re-graded.
4. Never introduce a fixed page-size constant, an arch #ifdef in
   core/api code (platform differences live in src/platform only),
   a hardcoded address/IP, or a Docker-based build/test step.
5. Never delete or skip a failing test to reach green, never widen
   a tolerance band after seeing results, and never present a
   partial run as a full run. `Not done yet` is honest; a dressed-
   up pass is an error.
6. Never merge to main from a worker slice, never touch README,
   and never install a permanent service/watchdog/timer as part of
   any run (purpleraider runs are plain flock-gated processes).

## 7. Dependency summary (entry gates at a glance)

P-01 (page-size+platform) and P-02 (build) start the port, in
parallel. P-03 needs P-01+P-02. P-04 needs P-03. P-05 needs P-01.
P-06 needs P-01+P-03+P-04+P-05. P-07 needs P-06. P-08 needs
P-04+P-06. P-09 needs P-06+P-07. P-10 needs P-09. P-11 needs
P-06..P-10. P-12 needs P-11. P-13 needs P-10 (parallel with
P-11/P-12). P-14 needs P-12 (VERIFIED-RUN form also needs P-15).
P-15 needs P-01..P-14 integrated by MA10 + purpleraider gates.
MA3's independent battery starts from P-15's packet; support is
claimed only after MA3, by MA10's hand, in P-14's final form.

## 8. This plan's own verification

Written in worktree ~/mimiralloc-ma2-w15 from origin/main at the
governing hash in the header. Files changed by this slice:
PORT_PLAN.md only (new). No code, no Makefile, no README, no
existing doc touched. Slice count: 15 (P-01..P-15).
