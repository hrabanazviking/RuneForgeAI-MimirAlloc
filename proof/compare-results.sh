#!/bin/sh
# compare-results.sh -- MA3 proof battery divergence tool (W6)
# Usage: proof/compare-results.sh <arm64-results> <x86_64-results>
# Canonical results format (one test per line):
#   <test-id> <PASS|FAIL|SKIP|ERROR> [class=<failure-class>] [free detail...]
#   Also accepted: PASS <test-id> ... / FAIL <test-id> [class=...] ...
#   Blank lines and lines starting with # are ignored. Duplicate ids: last wins.
# Output (stdout, ledger-ready, one per divergence, sorted by test id):
#   DIV-001 | test=<id> | ARM64=<verdict> | x86-64=<verdict> | class=<CLASS>
#   For FAILURE_CLASS_CHANGED, verdict fields carry FAIL:<class>.
# Classes: VERDICT_CHANGED, MISSING_ON_X86_64, MISSING_ON_ARM64, FAILURE_CLASS_CHANGED
# Summary goes to stderr. Exit: 0=no divergences, 1=divergences, 2=usage/io error,
# 3=input error (ALLFIX-A3): a file contained ZERO recognized result rows
# (empty, or every non-blank non-# row unrecognized) -- comparing nothing is
# never a success. Unrecognized rows in an otherwise valid file are counted
# and reported on stderr; the comparison then proceeds with 0/1 semantics.
# Normalization (applied to detail/class comparison): hex addresses (0x...),
# absolute paths (/.../file), and timings (123ms, 1.2s, 3 sec, 45us/ns, elapsed=...)
# are stripped, whitespace collapsed -- so a test differing only in those never diverges.
exec python3 - "$@" <<'PYEOF'
import re, sys
VERDICTS={"PASS","FAIL","SKIP","ERROR","SKIPPED"}
def norm(s):
    s=re.sub(r"0x[0-9a-fA-F]+","<ADDR>",s)
    s=re.sub(r"(?:/[A-Za-z0-9._-]+)+/?","<PATH>",s)
    s=re.sub(r"\b\d+(?:\.\d+)?\s*(?:ms|us|ns|seconds?|secs?|s)\b","<TIME>",s,flags=re.I)
    s=re.sub(r"\b(?:elapsed|took|duration)[=: ]+<TIME>","<TIME>",s,flags=re.I)
    s=re.sub(r"\s+"," ",s).strip()
    return s
def parse(path):
    tests={}; skipped=0
    try:
        lines=open(path,encoding="utf-8",errors="replace").read().splitlines()
    except OSError as e:
        print(f"compare-results: cannot read {path}: {e}",file=sys.stderr); sys.exit(2)
    for raw in lines:
        line=raw.strip()
        if not line or line.startswith("#"): continue
        toks=line.split()
        test=verdict=None; rest=[]
        if toks[0].upper() in VERDICTS and len(toks)>=2:
            verdict=toks[0].upper(); test=toks[1]; rest=toks[2:]
        elif len(toks)>=2 and toks[1].upper() in VERDICTS:
            test=toks[0]; verdict=toks[1].upper(); rest=toks[2:]
        else:
            skipped+=1; continue
        if verdict=="SKIPPED": verdict="SKIP"
        cls=None; detail=[]
        for t in rest:
            if t.startswith("class="): cls=t[6:]
            else: detail.append(t)
        if cls is None:
            d=norm(" ".join(detail))
            cls=d if d and d not in ("-","<TIME>") else "none"
        else:
            cls=norm(cls)
        tests[test]=(verdict,cls)
    if skipped:
        print(f"compare-results: {path}: {skipped} unrecognized row(s) skipped",file=sys.stderr)
    return tests,skipped
def main():
    if len(sys.argv)!=3:
        print("usage: compare-results.sh <arm64-results> <x86_64-results>",file=sys.stderr); return 2
    a,sa=parse(sys.argv[1]); b,sb=parse(sys.argv[2])
    if not a or not b:
        empty=[sys.argv[i+1] for i,t in enumerate((a,b)) if not t]
        print(f"compare-results: input error: no recognized result rows in: {', '.join(empty)} -- nothing to compare",file=sys.stderr)
        return 3
    divs=[]
    for t in sorted(set(a)|set(b)):
        if t not in b: divs.append((t,a[t][0],"MISSING","MISSING_ON_X86_64"))
        elif t not in a: divs.append((t,"MISSING",b[t][0],"MISSING_ON_ARM64"))
        elif a[t][0]!=b[t][0]: divs.append((t,a[t][0],b[t][0],"VERDICT_CHANGED"))
        elif a[t][0] in ("FAIL","ERROR") and a[t][1]!=b[t][1]:
            divs.append((t,f"{a[t][0]}:{a[t][1]}",f"{b[t][0]}:{b[t][1]}","FAILURE_CLASS_CHANGED"))
    for i,(t,va,vb,cls) in enumerate(divs,1):
        print(f"DIV-{i:03d} | test={t} | ARM64={va} | x86-64={vb} | class={cls}")
    print(f"compare-results: {len(a)} ARM64 tests, {len(b)} x86-64 tests, {len(divs)} divergence(s)",file=sys.stderr)
    return 1 if divs else 0
sys.exit(main())
PYEOF
