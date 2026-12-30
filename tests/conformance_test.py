#!/usr/bin/env python3
"""Compare C++ and Go matching cores on shared command traces."""

from __future__ import annotations

import argparse
import random
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def run(executable: Path, trace: str) -> str:
    result = subprocess.run(
        [str(executable)],
        input=trace,
        text=True,
        capture_output=True,
        check=False,
    )
    if result.returncode != 0:
        raise RuntimeError(
            f"{executable} failed with {result.returncode}:\n{result.stderr}"
        )
    return result.stdout


def check_trace(cpp: Path, go: Path, trace: str, expected: str | None) -> None:
    cpp_output = run(cpp, trace)
    go_output = run(go, trace)
    if cpp_output != go_output:
        raise AssertionError(
            "C++ and Go outputs differ\n"
            f"--- C++ ---\n{cpp_output}\n--- Go ---\n{go_output}"
        )
    if expected is not None and cpp_output != expected:
        raise AssertionError(
            "output differs from expected\n"
            f"--- expected ---\n{expected}\n--- actual ---\n{cpp_output}"
        )


def random_trace(seed: int, commands: int = 800) -> str:
    rng = random.Random(seed)
    lines: list[str] = []
    live: list[tuple[int, int, str]] = []
    next_id = 1
    symbols = ["HOT", "ALT", "ABC"]
    for _ in range(commands):
        roll = rng.random()
        if roll < 0.2 and live:
            index = rng.randrange(len(live))
            session, order_id, symbol = live.pop(index)
            # Occasionally use the wrong session; sometimes target an already
            # terminal ID by not removing it from a separate list.
            cancel_session = session if rng.random() < 0.8 else session + 100
            lines.append(f"C {cancel_session} {order_id} {symbol}")
        else:
            session = rng.randint(1, 6)
            symbol = rng.choice(symbols)
            side = rng.choice(["B", "S"])
            price = rng.randint(95, 105)
            quantity = rng.randint(1, 12)
            order_id = next_id
            next_id += 1
            lines.append(f"N {session} {order_id} {side} {price} {quantity} {symbol}")
            live.append((session, order_id, symbol))
    return "\n".join(lines) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--cpp", type=Path, default=ROOT / "build" / "cpp-conformance")
    parser.add_argument("--go", type=Path, default=ROOT / "build" / "go-conformance")
    parser.add_argument("--random-cases", type=int, default=5)
    args = parser.parse_args()

    if not args.cpp.exists() or not args.go.exists():
        print("conformance binaries are missing; run make build first", file=sys.stderr)
        return 2

    fixtures = sorted((ROOT / "protocol" / "fixtures").glob("*.trace"))
    for fixture in fixtures:
        expected_path = fixture.with_suffix(".expected")
        expected = expected_path.read_text() if expected_path.exists() else None
        check_trace(args.cpp, args.go, fixture.read_text(), expected)
        print(f"PASS fixture {fixture.name}")

    for seed in range(args.random_cases):
        check_trace(args.cpp, args.go, random_trace(20261230 + seed), None)
        print(f"PASS random seed {20261230 + seed}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
