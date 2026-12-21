#!/bin/sh
# ALLFIX-A2 proof: bench/run_ma8.sh timeout must kill the WHOLE bench
# process group -- a forking stub bench and its child must not survive.
set -u
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT INT TERM
mkdir -p "$TMP/forge"
cat > "$TMP/stub_bench.sh" <<'STUB'
#!/bin/sh
echo $$ > "$1/stub.pid"
sleep 300 &
echo $! > "$1/child.pid"
wait
STUB
chmod +x "$TMP/stub_bench.sh"
MA8_FORGE="$TMP/forge" sh "$HERE/run_ma8.sh" --timeout-sec 2 --poll-sec 1 \
  --max-load 99 --min-mem-mb 1 --run-id allfix-a2-timeout \
  --outdir "$TMP/out" --evidence-dir "$TMP/ev" \
  -- sh "$TMP/stub_bench.sh" "$TMP" > "$TMP/wrapper.log" 2>&1
RC=$?
[ "$RC" -eq 124 ] || { echo "FAIL: wrapper exit $RC, want 124"; cat "$TMP/wrapper.log"; exit 1; }
[ -f "$TMP/stub.pid" ] && [ -f "$TMP/child.pid" ] || { echo "FAIL: stub did not start"; cat "$TMP/wrapper.log"; exit 1; }
SPID=$(cat "$TMP/stub.pid"); CPID=$(cat "$TMP/child.pid")
sleep 1
if kill -0 "$SPID" 2>/dev/null; then echo "FAIL: stub bench pid $SPID survived timeout"; exit 1; fi
if kill -0 "$CPID" 2>/dev/null; then echo "FAIL: stub child pid $CPID survived timeout (orphaned bench)"; exit 1; fi
if pgrep -f stub_bench.sh > /dev/null 2>&1; then echo "FAIL: stub_bench.sh still in process table"; exit 1; fi
echo "PASS: wrapper exit 124; stub pid $SPID and child pid $CPID both dead after timeout"
exit 0
