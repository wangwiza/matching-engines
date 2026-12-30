#!/usr/bin/env python3
"""Smoke tests for the benchmark driver, no-op server, and core benchmarks."""

from __future__ import annotations

import json
import signal
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"


def wait_for_socket(path: Path, process: subprocess.Popen[bytes]) -> None:
    deadline = time.monotonic() + 5.0
    while time.monotonic() < deadline:
        if process.poll() is not None:
            stdout, stderr = process.communicate()
            raise RuntimeError(
                f"server exited early ({process.returncode})\n"
                f"stdout={stdout!r}\nstderr={stderr!r}"
            )
        if path.exists():
            probe = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            try:
                probe.settimeout(0.5)
                probe.connect(str(path))
                probe.close()
                return
            except OSError:
                probe.close()
        time.sleep(0.01)
    raise RuntimeError("server did not listen")


def stop(process: subprocess.Popen[bytes]) -> tuple[bytes, bytes]:
    if process.poll() is None:
        process.send_signal(signal.SIGTERM)
    try:
        stdout, stderr = process.communicate(timeout=5.0)
    except subprocess.TimeoutExpired:
        process.kill()
        stdout, stderr = process.communicate()
        raise AssertionError("server did not stop on SIGTERM")
    assert process.returncode == 0, (process.returncode, stderr)
    return stdout, stderr


def run_driver(socket_path: Path, output_path: Path, clients: int, ops: int,
               warmup: int, symbols: int, seed: int) -> dict:
    result = subprocess.run(
        [
            str(BUILD / "bench-driver"),
            "--socket", str(socket_path),
            "--clients", str(clients),
            "--ops", str(ops),
            "--warmup", str(warmup),
            "--symbols", str(symbols),
            "--seed", str(seed),
            "--output", str(output_path),
        ],
        cwd=ROOT,
        text=True,
        capture_output=True,
        timeout=30.0,
        check=False,
    )
    if result.returncode != 0:
        raise AssertionError(
            f"driver failed ({result.returncode})\nstdout={result.stdout}\nstderr={result.stderr}"
        )
    return json.loads(output_path.read_text())


def test_engines() -> None:
    results: dict[str, dict] = {}
    with tempfile.TemporaryDirectory(prefix="mec-bench-test-") as name:
        temp = Path(name)
        for engine in ("cpp", "go"):
            socket_path = temp / f"{engine}.sock"
            output_path = temp / f"{engine}.json"
            process = subprocess.Popen(
                [str(BUILD / f"{engine}-engine"), "--socket", str(socket_path)],
                cwd=ROOT,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            try:
                wait_for_socket(socket_path, process)
                payload = run_driver(
                    socket_path, output_path, clients=2, ops=500, warmup=100,
                    symbols=3, seed=12345,
                )
                stdout, stderr = stop(process)
                assert stdout == b"" and stderr == b"", (stdout, stderr)
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()
            results[engine] = payload
            assert payload["total_ops"] == 1000
            assert payload["request_bytes"] == 32
            assert payload["response_bytes"] == 12
            assert payload["throughput_ops_s"] > 0
            assert payload["latency_ns"]["p99"] >= payload["latency_ns"]["p50"] > 0
            counts = payload["status_counts"]
            assert sum(counts.values()) == 1000
            assert counts["INVALID"] == 0
            assert counts["NOT_OWNER"] == 0
            assert counts["DUPLICATE_ID"] == 0
            assert set(counts) == {
                "OK", "CANCELLED", "NOT_FOUND", "NOT_OWNER", "DUPLICATE_ID", "INVALID"
            }
    assert results["cpp"]["trace_digest"] == results["go"]["trace_digest"]
    print("PASS benchmark driver against C++ and Go engines (identical trace digest)")


def test_noop_floor() -> None:
    with tempfile.TemporaryDirectory(prefix="mec-noop-test-") as name:
        temp = Path(name)
        socket_path = temp / "noop.sock"
        output_path = temp / "noop.json"
        process = subprocess.Popen(
            [
                str(BUILD / "bench-driver"),
                "--noop-server",
                "--socket", str(socket_path),
            ],
            cwd=ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        try:
            wait_for_socket(socket_path, process)
            payload = run_driver(
                socket_path, output_path, clients=2, ops=500, warmup=100,
                symbols=1, seed=12345,
            )
            stdout, stderr = stop(process)
            assert stdout == b"" and stderr == b"", (stdout, stderr)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
        assert payload["total_ops"] == 1000
        assert payload["throughput_ops_s"] > 0
        counts = payload["status_counts"]
        assert counts["OK"] + counts["CANCELLED"] == 1000
    print("PASS no-op protocol server floor")


def test_corebench() -> None:
    with tempfile.TemporaryDirectory(prefix="mec-core-test-") as name:
        temp = Path(name)
        trace_path = temp / "core.trace"
        result = subprocess.run(
            [
                str(BUILD / "bench-driver"),
                "--emit-trace", str(trace_path),
                "--clients", "1",
                "--ops", "2000",
                "--warmup", "0",
                "--symbols", "1",
                "--seed", "12345",
            ],
            cwd=ROOT,
            text=True,
            capture_output=True,
            check=False,
        )
        assert result.returncode == 0, result.stderr
        assert trace_path.stat().st_size == 2000 * 32
        outputs: dict[str, dict] = {}
        for engine in ("cpp", "go"):
            output_path = temp / f"{engine}.json"
            run = subprocess.run(
                [
                    str(BUILD / f"{engine}-corebench"),
                    "--trace", str(trace_path),
                    "--output", str(output_path),
                ],
                cwd=ROOT,
                text=True,
                capture_output=True,
                check=False,
            )
            assert run.returncode == 0, run.stderr
            outputs[engine] = json.loads(output_path.read_text())
            assert outputs[engine]["trace_ops"] == 2000
            assert outputs[engine]["ops_per_s"] > 0
        assert (
            outputs["cpp"]["accepted_new_orders"]
            == outputs["go"]["accepted_new_orders"]
        )
    print("PASS in-process core benchmarks consume the same trace")


def main() -> int:
    for binary in (
        "cpp-engine", "go-engine", "bench-driver", "cpp-corebench", "go-corebench"
    ):
        if not (BUILD / binary).exists():
            print(f"missing build/{binary}; run make build first", file=sys.stderr)
            return 2
    test_engines()
    test_noop_floor()
    test_corebench()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
