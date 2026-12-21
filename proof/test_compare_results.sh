#!/bin/sh
# ALLFIX-A3 proof cases for proof/compare-results.sh exit semantics:
#   0 = no divergences, 1 = divergences, 2 = usage/io error,
#   3 = input error (a file with ZERO recognized result rows).
set -u
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
TOOL="$HERE/compare-results.sh"
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT INT TERM
fails=0; checks=0
case_rc(){ checks=$((checks+1)); desc=$1; want=$2; shift 2; "$TOOL" "$@" >"$TMP/out" 2>"$TMP/err"; got=$?; if [ "$got" -ne "$want" ]; then echo "FAIL: $desc: exit $got, want $want"; fails=$((fails+1)); else echo "ok: $desc: exit $want"; fi; }
: > "$TMP/empty.txt"
printf 'total garbage row\nanother nonsense line here\n' > "$TMP/garbage.txt"
printf 't001 PASS\nt002 FAIL class=oom\n' > "$TMP/valid_a.txt"
printf 't001 PASS\nt002 FAIL class=oom\n' > "$TMP/valid_b.txt"
printf 't001 PASS\nt002 PASS\n' > "$TMP/valid_diff.txt"
printf 't001 PASS\nt002 FAIL class=oom\nzzz unrecognized row\n' > "$TMP/mixed.txt"
case_rc 'empty vs empty' 3 "$TMP/empty.txt" "$TMP/empty.txt"
case_rc 'garbage-only vs garbage-only' 3 "$TMP/garbage.txt" "$TMP/garbage.txt"
grep -q 'unrecognized row(s) skipped' "$TMP/err" || { echo 'FAIL: garbage case did not report skipped rows on stderr'; fails=$((fails+1)); }
checks=$((checks+1))
case_rc 'valid vs empty (mixed pair)' 3 "$TMP/valid_a.txt" "$TMP/empty.txt"
case_rc 'identical valid' 0 "$TMP/valid_a.txt" "$TMP/valid_b.txt"
case_rc 'valid with a verdict difference' 1 "$TMP/valid_a.txt" "$TMP/valid_diff.txt"
case_rc 'mixed rows within one file still compare' 0 "$TMP/mixed.txt" "$TMP/valid_b.txt"
grep -q '1 unrecognized row(s) skipped' "$TMP/err" || { echo 'FAIL: mixed case did not report 1 skipped row on stderr'; fails=$((fails+1)); }
checks=$((checks+1))
case_rc 'usage error stays 2' 2 "$TMP/valid_a.txt"
echo "checks=$checks failures=$fails"
[ "$fails" -eq 0 ]
