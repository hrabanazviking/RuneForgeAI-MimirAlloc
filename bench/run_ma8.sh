#!/bin/sh
# run_ma8.sh - MA8 run-ops wrapper for MimirAlloc churn runs on Mimir (Pi 5).
# Worker W14, crew MA8, slice MA8-S4 preparation. NO real bench is run by
# this script itself; it is the gate + launcher for a caller-supplied command.
#
# Enforcement (all MUST pass, else REFUSE, exit 3, header still written):
#  1. Exclusive flock on $FORGE/.ma8-bench.lock held for the whole run.
#  2. 1-minute load average < MAX_LOAD (default 3.00).
#  3. MemAvailable > MIN_MEM_MB (default 2048 MiB).
#  4. No other bench process alive (pgrep over bench patterns, self excluded).
# Fencing: nice -n 10 + ulimit -v (default 4096 MiB virtual).
#  systemd-run --scope was TESTED on this Pi 2026-12-19 and FAILED both
#  system ("Interactive authentication required") and --user ("Failed to
#  connect to bus") modes, so it is NOT used. ulimit -v is a hard per-process
#  ceiling the shell enforces with no daemon, bus, or privilege needed.
# Launch: setsid + nohup, detached, log+pid files (the bench is a process-
#  group leader, so the timeout path kills the whole group, never just the
#  wrapper shell -- ALLFIX-A2); wrapper polls every POLL_SEC (2s),
#  enforces TIMEOUT_SEC (default 0 = no timeout; run-book sets per-run caps),
#  on completion copies log+header to the evidence dir and prints sha256.
set -u
FORGE=${MA8_FORGE:-$HOME/mimiralloc-forge}
LOCK=${MA8_LOCK:-$FORGE/.ma8-bench.lock}
MAX_LOAD=${MA8_MAX_LOAD:-3.00}
MIN_MEM_MB=${MA8_MIN_MEM_MB:-2048}
VMEM_MB=${MA8_VMEM_MB:-4096}
NICE_LVL=${MA8_NICE:-10}
POLL_SEC=${MA8_POLL_SEC:-2}
TIMEOUT_SEC=${MA8_TIMEOUT_SEC:-0}
RUN_ID=${MA8_RUN_ID:-ma8-$(date -u +%Y%m%dT%H%M%SZ)-$$}
OUTDIR=${MA8_OUTDIR:-$FORGE/evidence/runs/$RUN_ID}
EVIDIR=${MA8_EVIDENCE_DIR:-$FORGE/evidence/runs}
while [ $# -gt 0 ]; do case "$1" in
  --max-load) MAX_LOAD=$2; shift 2;;
  --min-mem-mb) MIN_MEM_MB=$2; shift 2;;
  --vmem-mb) VMEM_MB=$2; shift 2;;
  --timeout-sec) TIMEOUT_SEC=$2; shift 2;;
  --poll-sec) POLL_SEC=$2; shift 2;;
  --run-id) RUN_ID=$2; shift 2;;
  --outdir) OUTDIR=$2; shift 2;;
  --evidence-dir) EVIDIR=$2; shift 2;;
  --) shift; break;;
  *) echo "run_ma8: unknown arg $1" >&2; exit 2;; esac; done
[ $# -ge 1 ] || { echo "usage: run_ma8.sh [opts] -- <command...>" >&2; exit 2; }
mkdir -p "$OUTDIR" "$EVIDIR"
HEADER="$OUTDIR/$RUN_ID.header"; LOG="$OUTDIR/$RUN_ID.log"; PIDF="$OUTDIR/$RUN_ID.pid"
LOAD1=$(awk '{print $1}' /proc/loadavg)
MEM_KB=$(awk '/^MemAvailable:/{print $2}' /proc/meminfo); MEM_MB=$((MEM_KB/1024))
COMMIT=$(git -C "$FORGE" rev-parse HEAD 2>/dev/null || echo unknown)
{
 echo "# MA8 run header"; echo "run_id: $RUN_ID"; echo "machine: $(hostname) $(uname -m) page_size_bytes=$(getconf PAGESIZE)"
 echo "forge_commit_local_head: $COMMIT"; echo "local_branch: $(git -C $FORGE rev-parse --abbrev-ref HEAD 2>/dev/null || echo detached)"; echo "worktree_path: $FORGE"; echo "started_utc: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
 echo "command: $*"; echo "preflight_load1: $LOAD1"; echo "preflight_max_load: $MAX_LOAD"
 echo "preflight_memavailable_mb: $MEM_MB"; echo "preflight_min_mem_mb: $MIN_MEM_MB"
 echo "lock_file: $LOCK"; echo "fence: nice -n $NICE_LVL; ulimit -v $((VMEM_MB*1024)) KB (systemd-run unavailable on this Pi, see script head)"
} > "$HEADER"
refuse(){ echo "result: REFUSED" >> "$HEADER"; echo "refuse_reason: $1" >> "$HEADER"; echo "run_ma8: REFUSED: $1" >&2; cp "$HEADER" "$EVIDIR/" 2>/dev/null || true; exit 3; }
# 1. flock (fd 9, held until this script exits = whole run)
exec 9>"$LOCK"; flock -n 9 || refuse "bench lock $LOCK already held by another run"
echo "preflight_lock: acquired" >> "$HEADER"
# 2. load (awk float compare; --max-load 0.01 deterministically simulates high load)
awk -v l="$LOAD1" -v m="$MAX_LOAD" 'BEGIN{exit !(l<m)}' || refuse "load1 $LOAD1 >= max $MAX_LOAD"
# 3. memory floor
[ "$MEM_MB" -gt "$MIN_MEM_MB" ] || refuse "MemAvailable ${MEM_MB}MB <= floor ${MIN_MEM_MB}MB"
# 4. no other bench process alive (exclude self + this wrapper's ancestors)
OTHERS=$(pgrep -af 'bench_k[0-9]|bench_ma8|probe_k[0-9]|run_bench_' 2>/dev/null | grep -v "$$" | grep -v run_ma8.sh || true)
[ -z "$OTHERS" ] || refuse "other bench process alive: $OTHERS"
echo "preflight_other_bench: none" >> "$HEADER"; echo "result: ACCEPTED" >> "$HEADER"
# --- Launch: detached, fenced. The bench runs in a subshell that sets its
# own ulimit -v, is nice'd, nohup'd, and writes its exit code to a done-file
# so the poller never has to guess from log growth.
DONEF="$OUTDIR/$RUN_ID.exit"; rm -f "$DONEF"
setsid nohup sh -c 'vm=$1; df=$2; nl=$3; shift 3; ulimit -v "$vm"; nice -n "$nl" "$@"; echo $? > "$df"' _ $((VMEM_MB*1024)) "$DONEF" "$NICE_LVL" "$@" > "$LOG" 2>&1 &
BPID=$!; echo $BPID > "$PIDF"
echo "bench_pid: $BPID" >> "$HEADER"; echo "log_file: $LOG" >> "$HEADER"
echo "run_ma8: launched pid $BPID run_id $RUN_ID log $LOG"
ELAPSED=0
while [ ! -f "$DONEF" ]; do
  if [ "$TIMEOUT_SEC" -gt 0 ] && [ "$ELAPSED" -ge "$TIMEOUT_SEC" ]; then
    kill -TERM -"$BPID" 2>/dev/null; sleep 2; kill -KILL -"$BPID" 2>/dev/null; sleep 1; kill -0 -"$BPID" 2>/dev/null && kill -KILL -"$BPID" 2>/dev/null; echo 124 > "$DONEF"; echo "timeout: killed process group $BPID after ${TIMEOUT_SEC}s" >> "$HEADER"; break
  fi
  sleep "$POLL_SEC"; ELAPSED=$((ELAPSED+POLL_SEC))
done
RC=$(cat "$DONEF")
{
 echo "finished_utc: $(date -u +%Y-%m-%dT%H:%M:%SZ)"; echo "exit_code: $RC"
 echo "post_load1: $(awk '{print $1}' /proc/loadavg)"; echo "post_memavailable_mb: $(( $(awk '/^MemAvailable:/{print $2}' /proc/meminfo) / 1024 ))"
} >> "$HEADER"
mkdir -p "$EVIDIR/$RUN_ID"; cp "$HEADER" "$LOG" "$PIDF" "$EVIDIR/$RUN_ID/" 2>/dev/null || true
# Any extra raw outputs the caller placed in OUTDIR are evidence too.
echo "run_ma8: done rc=$RC evidence=$EVIDIR/$RUN_ID"
sha256sum "$EVIDIR/$RUN_ID"/* 2>/dev/null
exit "$RC"
