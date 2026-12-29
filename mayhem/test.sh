#!/usr/bin/env bash
#
# mayhem/test.sh — RUN this repo's OWN functional test suite (already built by mayhem/build.sh).
# exit 0 = pass. EDIT per repo. PATCH-grade oracle: after an agent patches the source, the grader
# rebuilds (build.sh) then runs this. DELETE this file if the repo has no meaningful tests.
#
# IMPORTANT:
#  * Must assert BEHAVIOR/OUTPUT, not just exit status. The oracle has to check asserted values /
#    golden-output diffs / known-answer results — so a PATCH that "fixes" a bug by making the program
#    exit(0) (or any no-op) FAILS here. Running inputs and checking only "exit 0 / didn't crash" is
#    NOT a functional test (it's trivially reward-hackable) — use the project's real assertion suite.
#  * Do NOT build here — mayhem/build.sh already compiled the test suite (with the project's normal
#    flags). This script only RUNS the pre-built tests and reports counts. If the test runner is
#    missing, that's a build.sh bug — fail loudly rather than silently rebuilding.
#  * REQUIRED OUTPUT — a CTRF (https://ctrf.io) summary so Mayhem/the PATCH grader reads the counts:
#      - writes a CTRF JSON report to ${CTRF_REPORT:-$SRC/ctrf-report.json}, and
#      - prints a one-line `CTRF {...}` marker to stdout (same JSON, compact).
#    Only `results.summary` (with tests/passed/failed/pending/skipped/other) is required.
#    Use the emit_ctrf helper below; it computes tests = passed+failed+skipped and sets the exit
#    code (0 iff failed==0). Map your framework's output to passed/failed/skipped.
set -uo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${MAYHEM_JOBS:=$(nproc)}"   # build parallelism; env-overridable, falls back to nproc (use -j"$MAYHEM_JOBS")
cd "$SRC"

# emit_ctrf <tool> <passed> <failed> [skipped] [pending] [other]
# Writes a CTRF report (file + stdout `CTRF {...}` marker) and returns non-zero iff failed>0.
emit_ctrf() {
  local tool="$1" passed="$2" failed="$3" skipped="${4:-0}" pending="${5:-0}" other="${6:-0}"
  local tests=$(( passed + failed + skipped + pending + other ))
  cat > "${CTRF_REPORT:-$SRC/ctrf-report.json}" <<JSON
{
  "results": {
    "tool": { "name": "$tool" },
    "summary": {
      "tests": $tests,
      "passed": $passed,
      "failed": $failed,
      "pending": $pending,
      "skipped": $skipped,
      "other": $other
    }
  }
}
JSON
  printf 'CTRF {"results":{"tool":{"name":"%s"},"summary":{"tests":%d,"passed":%d,"failed":%d,"pending":%d,"skipped":%d,"other":%d}}}\n' \
    "$tool" "$tests" "$passed" "$failed" "$pending" "$skipped" "$other"
  [ "$failed" -eq 0 ]
}

# 1) Upstream's own gtest suite, Tests/RadientTest (~1300 CPU-side cases: importers, asset manager, scene, math,
# render-state, loopback HTTP resolver). build.sh builds it with normal flags (no sanitizers) as $SRC/RadientTest;
# it needs no GPU or network and nothing is excluded. It runs from its assets dir, as upstream's debugger config does.
GT_BIN="$SRC/RadientTest"
GT_JSON="$(mktemp "${TMPDIR:-/tmp}/radient-gtest.XXXXXX")"
GT_P=0; GT_F=0; GT_S=0
[ -x "$GT_BIN" ] || { echo "RadientTest missing: mayhem/build.sh must build it" >&2; emit_ctrf "gtest+radient-oracle" 0 1 0; exit 1; }
( cd "$SRC/Tests/RadientTest/assets" && "$GT_BIN" --gtest_output="json:$GT_JSON" ) > "${TMPDIR:-/tmp}/radient-gtest.log" 2>&1; GT_RC=$?
tail -n 8 "${TMPDIR:-/tmp}/radient-gtest.log"
# Per-case verdicts from gtest's JSON: a case with a failure is failed, a skipped one skipped, the rest passed.
read -r GT_P GT_F GT_S < <(python3 -I - "$GT_JSON" <<'PY'
import json, sys
p = f = s = 0
try:
    d = json.load(open(sys.argv[1]))
    for suite in d.get("testsuites", []):
        for tc in suite.get("testsuite", []):
            if tc.get("failures"):
                f += 1
            elif tc.get("result") == "SKIPPED" or tc.get("status") == "NOTRUN":
                s += 1
            else:
                p += 1
except Exception as e:
    print("cannot read gtest report: %s" % e, file=sys.stderr)
    f = 1
print(p, f, s)
PY
)
# A binary that exits non-zero without a failed case (crash, abort) is a failure too; an empty report is one.
[ "$GT_RC" -eq 0 ] || [ "$GT_F" -gt 0 ] || GT_F=1
[ "$GT_P" -gt 0 ] || GT_F=$(( GT_F + 1 ))

# 2) Known-answer oracle (built by mayhem/build.sh)
# fixed inputs (OBJ quad, glTF triangle, 1x1 PNG, malformed inputs). Every expected check must PASS.
EXPECTED=10
[ -x "$SRC/radient_oracle" ] || { echo "radient_oracle missing: mayhem/build.sh must build it" >&2; emit_ctrf "radient-oracle" 0 1 0; exit 1; }
# Diligent's logger writes to stdout and leaves a colour-reset escape at the start of the next line, so a
# verdict line may carry an ANSI prefix.
OUT=$("$SRC/radient_oracle" 2>&1); RC=$?
echo "$OUT"
ESC=$'\033'
P=$(printf '%s\n' "$OUT" | grep -cE "^(${ESC}\[[0-9;]*m)*PASS ")
F=$(printf '%s\n' "$OUT" | grep -cE "^(${ESC}\[[0-9;]*m)*FAIL ")
# A run that dies early (or checks that never ran) counts as failures: expected checks that produced no verdict.
MISSING=$(( EXPECTED - P - F )); [ "$MISSING" -gt 0 ] || MISSING=0
[ "$RC" -eq 0 ] || F=$(( F + 1 ))
emit_ctrf "gtest+radient-oracle" $(( GT_P + P )) $(( GT_F + F + MISSING )) "$GT_S"
