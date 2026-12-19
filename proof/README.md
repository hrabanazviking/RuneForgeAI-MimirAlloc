# MA3 proof battery -- comparison tooling (W6)

`compare-results.sh <arm64-results> <x86_64-results>` compares two canonical
results files and emits ledger-ready divergence lines for W4's
DIVERGENCE_LEDGER:

    DIV-001 | test=<id> | ARM64=<verdict> | x86-64=<verdict> | class=<CLASS>

Classes: `VERDICT_CHANGED`, `MISSING_ON_X86_64`, `MISSING_ON_ARM64`,
`FAILURE_CLASS_CHANGED` (verdict fields then carry `FAIL:<class>`).
Summary is on stderr. Exit 1 if any divergence exists, 0 if none, 2 on
usage/IO error.

Canonical line: `<test-id> <PASS|FAIL|SKIP|ERROR> [class=<class>] [detail...]`
(also accepted: `PASS <test-id> ...`). Blank/`#` lines are ignored.

Normalization ignores timings (`12ms`, `1.2s`, ...), absolute paths, and hex
addresses, in both explicit classes and free failure detail, so a test that
differs only in those never diverges. For FAIL/ERROR tests without an
explicit `class=`, the normalized detail is the failure class.

Fixtures in `fixtures/` plant exactly 5 divergences (1 verdict change,
2 failure-class changes, 1 missing on each side); several other tests differ
only in timing/path/address and must NOT diverge. `proof-run.txt` records the
verification run; `fixtures/expected-divergences.txt` is the expected output.
