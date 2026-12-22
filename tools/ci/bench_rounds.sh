#!/usr/bin/env bash
# Benchmarks a base ref against the current checkout in interleaved rounds
# (base1, pr1, base2, pr2, ...) and runs the regression gate on the result.
#
#   tools/ci/bench_rounds.sh <base-ref> [rounds] [threshold-percent]
#
# Interleaving matters on shared CI runners: speed drifts over a job (noisy
# neighbours, thermal/turbo changes), and benchmarking all of base and then
# all of the PR attributes that drift to the PR. Both sides are compiled
# before any timing starts, each in its own target dir.
set -euo pipefail

BASE_REF="${1:?usage: bench_rounds.sh <base-ref> [rounds] [threshold]}"
ROUNDS="${2:-4}"
THRESHOLD="${3:-10}"
BENCH_ARGS=(-p nexus_ecs --bench ecs_bench)

ROOT="$(git rev-parse --show-toplevel)"
PR_TARGET="$ROOT/target"
BASE_TARGET="$ROOT/target/bench-base"
BASE_TREE="$(mktemp -d)/base"

cleanup() { git -C "$ROOT" worktree remove --force "$BASE_TREE" 2>/dev/null || true; }
trap cleanup EXIT

git -C "$ROOT" worktree add --detach "$BASE_TREE" "$BASE_REF" >/dev/null
echo "base: $BASE_REF ($(git -C "$BASE_TREE" rev-parse --short HEAD))   pr: $(git -C "$ROOT" rev-parse --short HEAD)"

# Stale baselines from a restored cache would be read as extra rounds.
rm -rf "$PR_TARGET/criterion" "$BASE_TARGET/criterion"

HAVE_BASE=1
echo "::group::build base"
if ! (cd "$BASE_TREE" && CARGO_TARGET_DIR="$BASE_TARGET" cargo bench "${BENCH_ARGS[@]}" --no-run); then
  echo "base has no buildable ${BENCH_ARGS[*]} — only the PR will be measured"
  HAVE_BASE=0
fi
echo "::endgroup::"
echo "::group::build pr"
(cd "$ROOT" && CARGO_TARGET_DIR="$PR_TARGET" cargo bench "${BENCH_ARGS[@]}" --no-run)
echo "::endgroup::"

for ((i = 1; i <= ROUNDS; i++)); do
  if ((HAVE_BASE)); then
    echo "::group::round $i/$ROUNDS — base"
    (cd "$BASE_TREE" && CARGO_TARGET_DIR="$BASE_TARGET" cargo bench "${BENCH_ARGS[@]}" -- --save-baseline "base$i" --noplot)
    echo "::endgroup::"
  fi
  echo "::group::round $i/$ROUNDS — pr"
  (cd "$ROOT" && CARGO_TARGET_DIR="$PR_TARGET" cargo bench "${BENCH_ARGS[@]}" -- --save-baseline "pr$i" --noplot)
  echo "::endgroup::"
done

"${PYTHON:-python3}" "$ROOT/tools/ci/bench_regression_gate.py" \
  --base-dir "$BASE_TARGET/criterion" \
  --pr-dir "$PR_TARGET/criterion" \
  --threshold "$THRESHOLD"
