#!/usr/bin/env python3
"""Benchmark regression gate that tolerates shared-runner noise.

CI builds the base branch and the PR, then benchmarks them in interleaved
rounds (base, pr, base, pr, ...) so that machine drift during the job hits
both sides equally. Each round saves a criterion baseline named
`<prefix><n>` (e.g. `base1`, `pr1`), stored at
`<criterion_dir>/<bench>/<baseline>/estimates.json`.

For every benchmark present on both sides this script takes the *median*
estimate of each round (robust to the outlier spikes shared runners
produce, unlike the mean) and flags a regression only when BOTH hold:

  1. the median across PR rounds is more than --threshold percent slower
     than the median across base rounds, and
  2. every PR round is slower than every base round (the distributions
     don't overlap), so a single noisy round can't fail the build.

Benchmarks that exist only in the PR (newly added) are reported, not gated.
"""

from __future__ import annotations

import argparse
import json
import statistics
import sys
from dataclasses import dataclass
from pathlib import Path


@dataclass
class Verdict:
    bench: str
    base: list[float]
    pr: list[float]
    change_pct: float
    separated: bool
    regressed: bool


def load_rounds(criterion_dir: Path, prefix: str) -> dict[str, list[float]]:
    """bench id -> per-round median estimates (ns) for baselines `<prefix><n>`."""
    rounds: dict[str, list[float]] = {}
    if not criterion_dir.is_dir():
        return rounds
    for estimates in sorted(criterion_dir.glob(f"**/{prefix}[0-9]*/estimates.json")):
        baseline = estimates.parent.name
        if not baseline[len(prefix):].isdigit():
            continue
        bench = estimates.parent.parent.relative_to(criterion_dir).as_posix()
        median = json.loads(estimates.read_text())["median"]["point_estimate"]
        rounds.setdefault(bench, []).append(median)
    return rounds


def judge(bench: str, base: list[float], pr: list[float], threshold: float) -> Verdict:
    base_med, pr_med = statistics.median(base), statistics.median(pr)
    change_pct = (pr_med - base_med) / base_med * 100.0
    separated = min(pr) > max(base)
    return Verdict(bench, base, pr, change_pct, separated, change_pct > threshold and separated)


def spread_pct(values: list[float]) -> float:
    return (max(values) - min(values)) / statistics.median(values) * 100.0


def fmt_ns(ns: float) -> str:
    for unit, scale in (("s", 1e9), ("ms", 1e6), ("µs", 1e3)):
        if ns >= scale:
            return f"{ns / scale:.3f} {unit}"
    return f"{ns:.2f} ns"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--base-dir", type=Path, required=True, help="criterion dir of the base build")
    parser.add_argument("--pr-dir", type=Path, required=True, help="criterion dir of the PR build")
    parser.add_argument("--base-prefix", default="base")
    parser.add_argument("--pr-prefix", default="pr")
    parser.add_argument("--threshold", type=float, default=10.0, help="percent slowdown that counts as a regression")
    args = parser.parse_args()

    base = load_rounds(args.base_dir, args.base_prefix)
    pr = load_rounds(args.pr_dir, args.pr_prefix)
    if not pr:
        print(f"error: no '{args.pr_prefix}<n>' baselines found under {args.pr_dir}", file=sys.stderr)
        return 2
    if not base:
        print(f"note: no base baselines under {args.base_dir} (base has no benchmarks?) — nothing to compare.")
        return 0

    verdicts = []
    for bench in sorted(pr):
        if bench not in base:
            print(f"{bench}: new in this PR ({fmt_ns(statistics.median(pr[bench]))}) [not gated]")
            continue
        v = judge(bench, base[bench], pr[bench], args.threshold)
        verdicts.append(v)
        status = "REGRESSION" if v.regressed else ("slower, within noise" if v.change_pct > args.threshold else "ok")
        print(
            f"{bench}: {fmt_ns(statistics.median(v.base))} -> {fmt_ns(statistics.median(v.pr))} "
            f"({v.change_pct:+.2f}%)  rounds={len(v.base)}/{len(v.pr)}  "
            f"spread base {spread_pct(v.base):.1f}% / pr {spread_pct(v.pr):.1f}%  [{status}]"
        )

    regressions = [v for v in verdicts if v.regressed]
    if regressions:
        print(f"\n{len(regressions)} benchmark(s) regressed beyond {args.threshold}% in every round:")
        for v in regressions:
            print(f"  - {v.bench}: {v.change_pct:+.2f}%")
        return 1

    print(f"\nNo benchmark regressed beyond {args.threshold}% consistently across rounds.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
