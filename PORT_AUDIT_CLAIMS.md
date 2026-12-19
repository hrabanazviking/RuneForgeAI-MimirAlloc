# PORT_AUDIT_CLAIMS.md — MA2 W6: Portability Audit of the Platform Claims

Crew MA2 (MimirAlloc x86-64 port), worker W6. Seat: Mimir (purpleviking1).
Base audited: remote main 6e327086500ea8aa1cd0850d82373f3cd6ffab7b
(fetch + git ls-remote verified before reading; all quotes below are
`git show origin/main:<path>` at that commit, line numbers are that tree).
Execution-risk flag on the repo data was raised by the runtime during
this audit and is noted here per Household Law 15; the ordered audit
continued on Volmarr's own data. Reading only on the Pi; no build run.

## 0. Headline verdict

- Claim count: **41 distinct architecture claims** inventoried in the
  in-scope files (12 in SUPPORTED_PLATFORMS, 13 in SUPPORTED_TARGETS,
  4 in LIMITATIONS_AND_KNOWN_DEFECTS, 4 in SBOM.md/sbom.json,
  3 in REPRODUCIBLE_BUILD, 5 in the Roadmap). See §1.
- **x86-64 status: neither claimed, excluded, nor silent — it is claimed
  in three inconsistent grades at once.** OWED / "nothing run"
  (M-008 section of SUPPORTED_PLATFORMS), PARTIAL-RUN (M-006 refresh of
  SUPPORTED_TARGETS), and VERIFIED-RUN scoped to exactly one host
  (Z-106 addenda in both files). Generic x86-64 — any machine other
  than the named Z13 host — is still **unclaimed and unverified**.
- **5 doc contradictions flagged as defects** (§3, C-1..C-5), plus
  2 staleness defects (C-6, C-7). The M-008/M-006 reconciliation
  discrepancy the brief suspected is real and is already recorded in
  the tree as INC-M008-01; the Z-106 addenda layered a third,
  conflicting grade on top of it without rewriting the M-008 body.

## 1. Claim inventory (quoted, file:line at 6e32708)

### 1.1 docs/SUPPORTED_PLATFORMS.md (M-008 body + Z-106 addendum)
1. L20-25, L25: "Linux, AArch64, glibc, 16 KiB pages" — "Status: VERIFIED-RUN" (4590/0, 4 symbols, L26-30).
2. L40-43, L43: "Linux, AArch64, glibc, 4 KiB pages" — "Status: OWED."
3. L51-55: "Linux, x86-64, glibc" — "Status: OWED." L56-60: "What was actually run: nothing." / "no x86-64 result exists today; any x86-64 use is untested".
4. L62-66: "Linux, AArch64, musl" — "Status: OWED."
5. L72-77: "Android, ARM64, bionic" — "Status: BLOCKED."
6. L87-92: "Termux on Android" — "Status: ANALOGY-ONLY."
7. L99-103: "Linux userland in Android proot" — "Status: OWED."
8. L111-115: "Samsung SM-X400" — "Status: BLOCKED."
9. L122-124: "macOS ARM64" — "Status: NOT-A-TARGET."
10. L129-131: "Windows ARM64" — "Status: NOT-A-TARGET."
11. L133-135: "RISC-V Linux (RV64) and Microcontroller / RTOS" — "Status: NOT-A-TARGET (research only)."
12. L143-165 (Z13 addendum): "Linux, x86-64, glibc, 4 KiB pages (purpleraider)" — "Status: VERIFIED-RUN, scoped to this host and this tree" (4988/0/77, 13 default / 20 interpose symbols, L169-180); L166-168: "This discharges the OWED grade of the x86-64 section above for this scope only"; L204-206: "It does not verify any other x86-64 machine, kernel or glibc".

### 1.2 docs/SUPPORTED_TARGETS.md (A-003, refreshed M-006, + §8 Z-106)
13. L28-33 (§1 headline): "Exactly one target is supported today" — AArch64/glibc/16 KiB Pi only; "no other target carries a run".
14. L83: AArch64+glibc 16 KiB — VERIFIED-RUN (4590/0, exactly 4 symbols).
15. L84: AArch64+glibc 4 KiB — "OWED (run); ANALOGY-ONLY (design support)".
16. L85: "Linux x86-64 + glibc" — "PARTIAL-RUN (freestanding + API-TU legs); OWED (hosted suite)"; emulated Box64 probe PASS, hosted suite not run, "no x86-64 libc sysroot on this Pi", Phase 3 exit UNMET.
17. L86: AArch64+musl — BLOCKED (no musl toolchain/sysroot).
18. L87: Android ARM64+bionic — "OWED (run); ANALOGY-ONLY (contract cells)".
19. L88: Termux — OWED.  L89: proot — OWED.  L90: SM-X400 — OWED.
20. L91: Raspberry Pi ARM64 Linux — VERIFIED-RUN (device row, same evidence as #14).
21. L92: macOS ARM64 — OWED ("Later targets may include..."). L93: Windows ARM64 — OWED.
22. L104: RISC-V Linux (RV64) — NOT-A-TARGET. L105: Microcontroller/RTOS — NOT-A-TARGET.
23. L345-357 (§8 Z13 refresh): x86-64+glibc 4 KiB, ASUS ROG Flow Z13 — VERIFIED-RUN (4988/0/77, 13/20 symbols, sanitizers clean, same-host reproducible); L351-353: headline "extended, not replaced: a second target is now supported"; L370-372: "other x86-64 machines, kernels and glibc versions are unrun".

### 1.3 docs/LIMITATIONS_AND_KNOWN_DEFECTS.md (M-008 + Part (v) Z-106)
24. L81-84 (O-01): "Phase 3 exit UNMET: the x86-64 run of the portable suite is owed in full - no host, no run, no record."
25. L109-111 (O-06): "4 KiB-page host run owed: the suite has never run on a 4,096-byte-page host."
26. L305-308 (Part v): "O-01 DISCHARGED for the Z13 host scope: the hosted x86-64 suite runs natively and repeatedly on the named host (standing gate 4988/0/77). The Pi-line Phase 3 exit grading is history and is not re-graded by this line."
27. L309-312, L347-351 (Part v): O-06 discharged on Z13 line; AArch64 4 KiB still owed; "Every other platform row is untouched... This campaign measured one x86-64 host and nothing else."

### 1.4 docs/SBOM.md + docs/sbom.json (M-008, refreshed Z-105)
28. SBOM.md L19-27: runtime DT_NEEDED "libc.so.6" and "ld-linux-x86-64.so.2" — an x86-64-only loader name, presented without an arch qualifier.
29. SBOM.md L77-88: glibc 2.44, and include list contains "x86intrin.h (this arch)" — x86-64-specific, unlabelled as host-scoped.
30. SBOM.md L62-69: build host gcc 15.3.0 / Make 4.4.1 on purpleraider (x86-64). The M-008 Pi original (aarch64 loader, gcc 12.2) survives only in git history (L3-5).
31. sbom.json L36, L41, L76: glibc 2.44 package + "DT_NEEDED = [libc.so.6, ld-linux-x86-64.so.2 (loader)]"; document namespace (L6) is the z105 refresh only — no per-architecture SBOM exists.

### 1.5 docs/REPRODUCIBLE_BUILD.md (M-007; never Z-refreshed)
32. L22-23: "No cross-machine claim is made: the claim is this Pi, this compiler, this tree state."
33. L27: "Device: Raspberry Pi Mimir (purpleviking1), aarch64, Debian 12"; L28: gcc 12.2.0.
34. L46-52: expected result "CHECKS: 4590 run, 0 failed" and "exactly 4 symbols" — Pi-line values only.

### 1.6 docs/MimirAlloc_Research_and_Development_Roadmap.md
35. L21: goal "a standalone, original allocator for ARM64 Linux". L138: AArch64+glibc "First production candidate".
36. L139: "Linux x86-64 + glibc | Development/reference platform | Same correctness tests; useful for sanitizers and differential testing."
37. L140-141: musl "Compatibility target"; Android ARM64+bionic "Separate native port".
38. L147: "Later targets may include macOS ARM64, Windows ARM64 and other architectures... None should be claimed until tested."
39. L246 (Phase 3 exit): "portable unit/contract suite passes for explicitly supported calls on x86-64 and ARM64 Linux" — the exit criterion O-01 still cites.

## 2. What the x86-64 port (MA2) makes true, false, or ABI-noted

Assumption stated: MA2 delivers a hosted, native x86-64 suite run on
at least one x86-64 host beyond / in addition to the Z13 scoped record,
with its own recorded run. If MA2's host is the Z13 itself, items
marked [generic] stay owed.

- BECOMES FALSE (must be edited): #3 ("nothing run", "no x86-64 result
  exists"), #24 (O-01 "no host, no run, no record"), #16's "OWED
  (hosted suite)" half, #13's "exactly one target" headline [generic],
  #25 if the port's host is 4 KiB (already false on the Z13 line).
- BECOMES TRUE (may then be claimed, host-scoped): #36 Roadmap
  "development/reference platform" as an evidenced grade; #39 Phase 3
  exit criterion's x86-64 leg (re-grade is a separate packet act —
  the Z13 addenda expressly did not re-grade it, #26).
- STAYS TRUE regardless: #12/#23 scope limits (one host never verifies
  all x86-64), all AArch64, musl, Android, Termux, proot, macOS,
  Windows, RISC-V grades; the performance LOSS record in the Z13
  addendum is host evidence, not ported by a correctness run.
- ABI NOTE REQUIRED (new text, §4 D-5): System V AMD64 ELF ABI;
  loader ld-linux-x86-64.so.2 vs AArch64 ld-linux-aarch64.so.1;
  symbol surface differs by line (Pi 4 symbols vs current 13 default /
  20 opt-in interpose — an arch doc must not quote 4 for x86-64);
  check counts differ by line (4590 Pi vs 4988 Z13); page size 4 KiB
  measured, not assumed; x86intrin.h appears in the SBOM include list
  only on this arch; no AArch64 features (MTE/PAC/TBI, Roadmap L216)
  have x86-64 equivalents claimed.

## 3. Contradictions — defects, flagged plainly (Bug Law)

- C-1 (in-file, SUPPORTED_PLATFORMS): §x86-64 OWED/"nothing" (L51-60)
  vs its own Z13 addendum VERIFIED-RUN (L143-168). Mitigated by the
  addendum's "governs for the Z13 host scope only" (L149-153) and
  "preserved as the pre-Z13 record" — but a reader of the section
  alone gets the opposite of the truth today. Same pattern in
  SUPPORTED_TARGETS §1/§2 vs §8 and LIMITATIONS O-01/O-06 vs Part (v).
- C-2 (cross-file grade clash): macOS/Windows ARM64 = NOT-A-TARGET in
  SUPPORTED_PLATFORMS L122-131 vs OWED in SUPPORTED_TARGETS L92-93,
  both resting on the same Roadmap L147 sentence. One grade must win.
- C-3: Android ARM64 = BLOCKED (PLATFORMS L72-77) vs OWED/ANALOGY-ONLY
  (TARGETS L87); SM-X400 = BLOCKED (PLATFORMS L111-115) vs OWED
  (TARGETS L90).
- C-4: musl = OWED (PLATFORMS L62-66) vs BLOCKED (TARGETS L86).
- C-5 (SBOM arch drift): the Z-105 refresh silently replaced the
  M-008 Pi/aarch64 SBOM values with x86-64 host values (#28-31); there
  is now no SBOM in the tree that describes an AArch64 build, and no
  arch label saying so.
- C-6 (staleness): REPRODUCIBLE_BUILD was not touched by the Z-106
  truth pass. Its Pi-only claim (#32-34) coexists with the Z-105
  same-host x86-64 byte-identical proof cited in TARGETS L357, and
  its 4-symbol/4590 expectations contradict the current 13-symbol/
  4988 surface for any x86-64 reader.
- C-7 (staleness, cross-ref): docs/PHASE_13_EXIT_EVIDENCE.md L46, L99,
  L131 still grades x86-64 OWED and records the M-008-vs-M-006 clash
  (INC-M008-01) as owed reconciliation; the Z13 line superseded the
  fact without re-grading the exit. Also noted for MA10 (outside my
  files): README L130/L141-165 repeats PARTIAL-RUN/hosted-owed while
  README L43-51 reports the Z13 VERIFIED-RUN gate — README is
  hand-edit only; I propose, I do not touch it.

## 4. Draft doc edits for the port (DO NOT APPLY — for MA10)

D-1 SUPPORTED_PLATFORMS §x86-64 (replace L51-60 body):
"Status: PARTIAL-RUN (generic) / VERIFIED-RUN (named hosts only).
The hosted suite has run natively on [MA2 host, recorded run pointer]
and on the ASUS ROG Flow Z13 (Z13 addendum below). No other x86-64
machine, kernel, or glibc is verified by those runs."
D-2 SUPPORTED_TARGETS §1 headline (amend L28): "Exactly two targets
are supported today, each in exactly one scope: AArch64 Linux/glibc/
16 KiB (Pi class) and x86-64 Linux/glibc/4 KiB on the named hosts in
Section 8. Every other row is PARTIAL-RUN, ANALOGY-ONLY, BLOCKED,
OWED, or NOT-A-TARGET."
D-3 SUPPORTED_TARGETS §2 x86-64 row: grade -> "VERIFIED-RUN (named
hosts, Section 8); PARTIAL-RUN (generic x86-64)" once MA2's recorded
run banks; keep the Box64/emulated probe labelled emulated.
D-4 LIMITATIONS O-01: append "Discharged for the named-host scopes by
the Z13 line (Part v) and by MA2 [recorded run]; the Phase 3 exit
re-grade itself remains a separate packet act."
D-5 New ABI note (SUPPORTED_PLATFORMS + SBOM.md): "Architecture ABI
note: x86-64 builds use the System V AMD64 ELF ABI and the loader
ld-linux-x86-64.so.2; AArch64 builds use ld-linux-aarch64.so.1.
Symbol surfaces and check counts are per-line (AArch64 Pi line:
4 symbols, 4590 checks; current line: 13 default / 20 interpose
symbols, 4988 checks) and must not be quoted across architectures.
The SBOM's x86intrin.h entry and glibc 2.44 / gcc 15.3.0 values are
x86-64 host records; the AArch64 SBOM values are in the M-008
original in git history until a per-architecture SBOM is cut."
D-6 REPRODUCIBLE_BUILD: add a Z/MA2-scoped section mirroring D-5's
scope discipline ("same-host, this compiler, this tree" per arch),
or retitle the existing claim "Scope (AArch64 Pi line)".
D-7 Grade harmonisation (resolves C-2..C-4): pick TARGETS (M-006,
the later refresh) as governing for macOS/Windows (OWED), Android
(OWED/ANALOGY-ONLY), SM-X400 (OWED), musl (BLOCKED), and amend
SUPPORTED_PLATFORMS to match — or vice versa; the audit takes no
side, but one side must be chosen in the same slice that lands MA2.

## 5. Method / limits
Files read in full or by targeted grep at 6e32708: the five named
files, SUPPORTED_TARGETS, the Roadmap, PHASE_13_EXIT_EVIDENCE /
M006 / M008 docs, and .github/workflows/cross-x86_64.yml (proposed,
unexecuted, manual-only — it claims no x86-64 evidence, L1-18).
No builds or tests were run in this slice (audit only, Pi is the
seat). Counts: 41 = graded rows/headline claims as enumerated in §1;
repeated mentions of an arch inside one row count once.
