#!/usr/bin/env python3
"""
assert_ecs.py — Phase 1 CI gate for ECS performance targets.

Runs the nexus_ecs criterion benchmarks via
`cargo bench -p nexus_ecs --bench ecs_bench -- --output-format bencher`
and asserts each gated benchmark against a hard threshold.

Gated benchmarks (names must match core/nexus_ecs/benches/ecs_bench.rs):
    spawn_despawn_1m   spawn + despawn 1M entities   --max-spawn-1m-ms
    query_100k         query 100k entities           --max-query-100k-ms

The gate fails if cargo bench fails or if any gated benchmark is missing
from the output, so a renamed bench can never pass vacuously.

Usage:
    python tools/benchmark/assert_ecs.py --max-spawn-1m-ms 50 --max-query-100k-ms 2
"""

import argparse
import re
import subprocess
import sys

# criterion's bencher format:
#   test spawn_despawn_1m ... bench:    28615200 ns/iter (+/- 1615190)
BENCHER_LINE = re.compile(r'^test\s+(\S+)\s+\.\.\.\s+bench:\s+([\d,]+)\s+ns/iter')


def parse_bencher_output(output: str) -> dict[str, float]:
    """Map benchmark name -> time per iteration in milliseconds."""
    results = {}
    for line in output.splitlines():
        match = BENCHER_LINE.match(line.strip())
        if match:
            ns = int(match.group(2).replace(',', ''))
            results[match.group(1)] = ns / 1_000_000
    return results


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--max-spawn-1m-ms',   type=float, required=True)
    parser.add_argument('--max-query-100k-ms', type=float, required=True)
    args = parser.parse_args()

    gates = {
        'spawn_despawn_1m': args.max_spawn_1m_ms,
        'query_100k':       args.max_query_100k_ms,
    }

    print("Running ECS benchmarks...", flush=True)
    result = subprocess.run(
        ['cargo', 'bench', '-p', 'nexus_ecs', '--bench', 'ecs_bench',
         '--', '--output-format', 'bencher'],
        capture_output=True, text=True, encoding='utf-8', errors='replace',
    )
    output = result.stdout + result.stderr

    if result.returncode != 0:
        print(output)
        print(f"\n=== cargo bench failed (exit {result.returncode}) ===")
        return 1

    times = parse_bencher_output(output)
    failures = []
    for name, limit in gates.items():
        t = times.get(name)
        if t is None:
            failures.append(f"FAIL {name}: benchmark not found in cargo bench output")
        elif t > limit:
            failures.append(f"FAIL {name}: {t:.4f}ms > {limit}ms")
        else:
            print(f"PASS {name}: {t:.4f}ms <= {limit}ms")

    if failures:
        print(output)
        print("\n=== BENCHMARK REGRESSION GATE FAILED ===")
        for f in failures:
            print(f)
        return 1

    print("\nAll ECS benchmark gates passed.")
    return 0


if __name__ == '__main__':
    sys.exit(main())
