#!/usr/bin/env python3
"""summarize_ma8.py - S7 aggregation over *.summary.csv files: median+range,
variance gate, worst-case = largest max across repetitions."""
import csv, glob, statistics, sys
rows=[]
for pat in sys.argv[1:]:
    for f in sorted(glob.glob(pat)):
        with open(f) as fh:
            lines=[l for l in fh if not l.startswith('#')]
        for r in csv.DictReader(lines): rows.append(r)
if not rows: print('no summary rows'); sys.exit(1)
def med(k): return statistics.median(float(r[k]) for r in rows if r[k] not in ('',None))
def rng(k):
    v=[float(r[k]) for r in rows if r[k] not in ('',None)]; return (min(v),max(v)) if v else (None,None)
print(f"repetitions={len(rows)}")
for k in ('combined_ops_per_sec','alloc_p50_ns','alloc_p99_ns','free_p99_ns','rss_gap_delta_bytes'):
    print(f"{k}: median={med(k)} range={rng(k)}")
print('worst_observed_alloc_max_ns=', max(int(r['alloc_max_ns']) for r in rows))
print('worst_observed_combined_max_ns=', max(int(r['combined_max_ns']) for r in rows))
lo,hi=rng('combined_ops_per_sec'); m=med('combined_ops_per_sec')
if m and (hi-lo)/m>0.10: print('flags: HIGH_VARIANCE')
