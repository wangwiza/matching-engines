#!/usr/bin/env python3
"""Run reproducible matching-engine benchmarks and save raw per-trial JSON."""

from __future__ import annotations

import argparse
import datetime as dt
import json
import os
import platform
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
WORKLOAD_SYMBOLS = {"hot": 1, "fanout": 16, "noop": 1}
ENGINES = ("cpp", "go")


def parse_int_spec(spec: str) -> list[int]:
    values: list[int] = []
    for part in spec.split(","):
        part = part.strip()
        if not part:
            continue
        if "-" in part:
            start_text, end_text = part.split("-", 1)
            start, end = int(start_text), int(end_text)
            if end < start:
                raise ValueError(f"descending range: {part}")
            values.extend(range(start, end + 1))
        else:
            values.append(int(part))
    if not values or any(value <= 0 for value in values):
        raise ValueError(f"invalid positive integer list: {spec}")
    return values


def parse_cpu_list(spec: str) -> list[int]:
    values: list[int] = []
    for part in spec.split(","):
        part = part.strip()
        if "-" in part:
            start_text, end_text = part.split("-", 1)
            values.extend(range(int(start_text), int(end_text) + 1))
        elif part:
            values.append(int(part))
    if not values:
        raise ValueError(f"invalid CPU list: {spec}")
    return values


def command_output(command: list[str]) -> str:
    try:
        result = subprocess.run(
            command, cwd=ROOT, text=True, capture_output=True, timeout=10, check=False
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        return f"unavailable: {error}"
    return (result.stdout or result.stderr).strip()


def cpu_model() -> str:
    try:
        for line in Path("/proc/cpuinfo").read_text().splitlines():
            if line.startswith("model name"):
                return line.split(":", 1)[1].strip()
    except OSError:
        pass
    return platform.processor() or "unknown"


def collect_environment(args: argparse.Namespace, clients: list[int],
                        workloads: list[str], engines: list[str]) -> dict[str, Any]:
    compiler = os.environ.get("CXX", "g++")
    return {
        "timestamp_utc": dt.datetime.now(dt.timezone.utc).isoformat(),
        "git_commit": command_output(["git", "rev-parse", "HEAD"]),
        "git_tracked_changes": command_output(
            ["git", "status", "--porcelain", "--untracked-files=no"]
        ),
        "system": platform.platform(),
        "kernel": platform.release(),
        "machine": platform.machine(),
        "cpu_model": cpu_model(),
        "cpu_topology": command_output(["lscpu", "-e=CPU,CORE"]),
        "logical_cpus": os.cpu_count(),
        "server_cpus": args.server_cpus,
        "client_cpus": args.client_cpus,
        "go_max_procs": len(parse_cpu_list(args.server_cpus)),
        "compiler": command_output([compiler, "--version"]).splitlines()[0],
        "go_version": command_output(["go", "version"]),
        "python_version": platform.python_version(),
        "clients": clients,
        "workloads": workloads,
        "engines": engines,
        "symbols": {name: WORKLOAD_SYMBOLS[name] for name in workloads},
        "ops_per_client": args.ops,
        "warmup_per_client": args.warmup,
        "seed": args.seed,
        "trials": args.trials,
        "noop_trials": args.noop_trials,
        "core_ops": args.core_ops,
        "core_trials": args.core_trials,
        "driver_timeout_s": args.timeout,
    }


def engine_command(engine: str, socket_path: Path, server_cpus: str) -> list[str]:
    taskset = ["taskset", "-c", server_cpus]
    if engine == "cpp":
        return taskset + [str(BUILD / "cpp-engine"), "--socket", str(socket_path)]
    if engine == "go":
        return taskset + [str(BUILD / "go-engine"), "--socket", str(socket_path)]
    if engine == "noop":
        return taskset + [
            str(BUILD / "bench-driver"),
            "--noop-server",
            "--socket",
            str(socket_path),
        ]
    raise ValueError(f"unknown engine: {engine}")


def engine_env(engine: str, server_cpus: str) -> dict[str, str]:
    env = os.environ.copy()
    if engine == "go":
        env["GOMAXPROCS"] = str(len(parse_cpu_list(server_cpus)))
    return env


def wait_for_socket(path: Path, process: subprocess.Popen[bytes]) -> None:
    deadline = time.monotonic() + 5.0
    while time.monotonic() < deadline:
        if process.poll() is not None:
            stdout, stderr = process.communicate()
            raise RuntimeError(
                f"engine exited during startup ({process.returncode})\n"
                f"stdout={stdout.decode(errors='replace')}\n"
                f"stderr={stderr.decode(errors='replace')}"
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
    raise RuntimeError(f"engine did not listen on {path}")


def stop_engine(process: subprocess.Popen[bytes]) -> tuple[bytes, bytes]:
    if process.poll() is None:
        process.send_signal(signal.SIGTERM)
    try:
        stdout, stderr = process.communicate(timeout=5.0)
    except subprocess.TimeoutExpired:
        process.kill()
        stdout, stderr = process.communicate()
        raise RuntimeError("engine did not stop after SIGTERM")
    if process.returncode != 0:
        raise RuntimeError(
            f"engine exited with {process.returncode}\n"
            f"stdout={stdout.decode(errors='replace')}\n"
            f"stderr={stderr.decode(errors='replace')}"
        )
    return stdout, stderr


def write_json(path: Path, payload: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n")


def run_trial(engine: str, workload: str, clients: int, trial: int,
              args: argparse.Namespace, raw_dir: Path) -> dict[str, Any]:
    symbols = WORKLOAD_SYMBOLS[workload]
    with tempfile.TemporaryDirectory(prefix="mec-bench-") as temp_name:
        temp = Path(temp_name)
        socket_path = temp / "engine.sock"
        driver_output = temp / "driver.json"
        stdout_path = temp / "engine.stdout"
        stderr_path = temp / "engine.stderr"
        with stdout_path.open("wb") as stdout_file, stderr_path.open("wb") as stderr_file:
            process = subprocess.Popen(
                engine_command(engine, socket_path, args.server_cpus),
                cwd=ROOT,
                env=engine_env(engine, args.server_cpus),
                stdout=stdout_file,
                stderr=stderr_file,
            )
            try:
                wait_for_socket(socket_path, process)
                driver_command = [
                    "taskset",
                    "-c",
                    args.client_cpus,
                    str(BUILD / "bench-driver"),
                    "--socket",
                    str(socket_path),
                    "--clients",
                    str(clients),
                    "--ops",
                    str(args.ops),
                    "--warmup",
                    str(args.warmup),
                    "--symbols",
                    str(symbols),
                    "--seed",
                    str(args.seed),
                    "--output",
                    str(driver_output),
                ]
                try:
                    result = subprocess.run(
                        driver_command,
                        cwd=ROOT,
                        capture_output=True,
                        text=True,
                        timeout=args.timeout,
                        check=False,
                    )
                except subprocess.TimeoutExpired as error:
                    raise RuntimeError(
                        f"driver timed out after {args.timeout}s"
                    ) from error
                if result.returncode != 0:
                    raise RuntimeError(
                        f"driver failed ({result.returncode})\n"
                        f"stdout={result.stdout}\nstderr={result.stderr}"
                    )
                if not driver_output.exists():
                    raise RuntimeError("driver produced no output JSON")
                payload = json.loads(driver_output.read_text())
                if payload.get("clients") != clients or payload.get(
                    "symbols"
                ) != symbols or payload.get("total_ops") != clients * args.ops:
                    raise RuntimeError("driver output does not match requested run")
                engine_stdout, engine_stderr = stop_engine(process)
                if engine_stdout or engine_stderr:
                    raise RuntimeError(
                        "engine wrote output during measured run\n"
                        f"stdout={engine_stdout.decode(errors='replace')}\n"
                        f"stderr={engine_stderr.decode(errors='replace')}"
                    )
            except BaseException:
                if process.poll() is None:
                    process.kill()
                process.wait()
                stderr = stderr_path.read_text(errors="replace") if stderr_path.exists() else ""
                if stderr:
                    print(f"engine stderr:\n{stderr}", file=sys.stderr)
                raise
        payload.update(
            {
                "engine": engine,
                "workload": workload,
                "trial": trial,
                "server_cpus": args.server_cpus,
                "client_cpus": args.client_cpus,
            }
        )
        raw_path = raw_dir / workload / f"{engine}_c{clients}_t{trial}.json"
        write_json(raw_path, payload)
        return payload


def run_core_benchmarks(workloads: list[str], engines: list[str],
                        args: argparse.Namespace, raw_dir: Path) -> None:
    core_cpu = str(parse_cpu_list(args.client_cpus)[0])
    for workload in workloads:
        symbols = WORKLOAD_SYMBOLS[workload]
        with tempfile.TemporaryDirectory(prefix="mec-core-") as temp_name:
            trace_path = Path(temp_name) / "core.trace"
            subprocess.run(
                [
                    str(BUILD / "bench-driver"),
                    "--emit-trace",
                    str(trace_path),
                    "--clients",
                    "1",
                    "--ops",
                    str(args.core_ops),
                    "--warmup",
                    "0",
                    "--symbols",
                    str(symbols),
                    "--seed",
                    str(args.seed),
                ],
                cwd=ROOT,
                check=True,
            )
            for trial in range(1, args.core_trials + 1):
                order = engines if trial % 2 == 1 else list(reversed(engines))
                for engine in order:
                    executable = BUILD / f"{engine}-corebench"
                    output_path = Path(temp_name) / f"{engine}.json"
                    subprocess.run(
                        [
                            "taskset",
                            "-c",
                            core_cpu,
                            str(executable),
                            "--trace",
                            str(trace_path),
                            "--output",
                            str(output_path),
                        ],
                        cwd=ROOT,
                        check=True,
                    )
                    payload: dict[str, Any] = json.loads(output_path.read_text())
                    payload.update(
                        {
                            "engine": engine,
                            "workload": workload,
                            "trial": trial,
                            "core_cpu": core_cpu,
                            "symbols": symbols,
                            "seed": args.seed,
                        }
                    )
                    write_json(
                        raw_dir / "core" / f"{workload}_{engine}_t{trial}.json",
                        payload,
                    )
        print(f"core workload={workload} complete")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--results-dir", type=Path,
                        default=ROOT / "bench" / "results" / "published")
    parser.add_argument("--engines", default="cpp,go")
    parser.add_argument("--workloads", default="hot,fanout")
    parser.add_argument("--clients", default="1-8")
    parser.add_argument("--trials", type=int, default=5)
    parser.add_argument("--noop-trials", type=int, default=3)
    parser.add_argument("--core-trials", type=int, default=5)
    parser.add_argument("--core-ops", type=int, default=300000)
    parser.add_argument("--ops", type=int, default=30000)
    parser.add_argument("--warmup", type=int, default=2000)
    parser.add_argument("--seed", type=int, default=20261230)
    parser.add_argument("--server-cpus", default="0-7")
    parser.add_argument("--client-cpus", default="8-11")
    parser.add_argument("--timeout", type=float, default=120.0)
    parser.add_argument("--no-noop", action="store_true")
    parser.add_argument("--no-core", action="store_true")
    args = parser.parse_args()

    engines = [value.strip() for value in args.engines.split(",") if value.strip()]
    workloads = [value.strip() for value in args.workloads.split(",") if value.strip()]
    clients = parse_int_spec(args.clients)
    invalid_engines = [engine for engine in engines if engine not in ENGINES]
    invalid_workloads = [w for w in workloads if w not in ("hot", "fanout")]
    if invalid_engines or invalid_workloads:
        parser.error(f"invalid engines/workloads: {engines}, {workloads}")
    if args.trials <= 0 or args.noop_trials <= 0 or args.core_trials <= 0:
        parser.error("trial counts must be positive")
    if args.ops <= 0 or args.warmup < 0 or args.core_ops <= 0:
        parser.error("operation counts must be positive")
    if args.ops + args.warmup > 1_000_000:
        parser.error("ops + warmup exceeds driver limit of 1,000,000 per client")
    if shutil.which("taskset") is None:
        parser.error("taskset is required")
    for binary in ("cpp-engine", "go-engine", "bench-driver", "cpp-corebench", "go-corebench"):
        if not (BUILD / binary).exists():
            parser.error(f"missing build/{binary}; run make build first")

    raw_dir = args.results_dir / "raw"
    if raw_dir.exists():
        shutil.rmtree(raw_dir)
    raw_dir.mkdir(parents=True)

    environment = collect_environment(args, clients, workloads, engines)
    write_json(args.results_dir / "environment.json", environment)
    print(f"results: {args.results_dir}")

    for workload in workloads:
        for client_count in clients:
            for trial in range(1, args.trials + 1):
                order = engines if trial % 2 == 1 else list(reversed(engines))
                for engine in order:
                    payload = run_trial(
                        engine, workload, client_count, trial, args, raw_dir
                    )
                    print(
                        f"{workload:6s} clients={client_count} trial={trial} "
                        f"{engine:3s} tput={payload['throughput_ops_s']:,.0f} ops/s "
                        f"p99={payload['latency_ns']['p99'] / 1000.0:.1f} us"
                    )

    if not args.no_noop:
        for client_count in clients:
            for trial in range(1, args.noop_trials + 1):
                payload = run_trial(
                    "noop", "noop", client_count, trial, args, raw_dir
                )
                print(
                    f"noop   clients={client_count} trial={trial} "
                    f"tput={payload['throughput_ops_s']:,.0f} ops/s "
                    f"p99={payload['latency_ns']['p99'] / 1000.0:.1f} us"
                )

    if not args.no_core:
        run_core_benchmarks(workloads, engines, args, raw_dir)

    print("raw benchmark data complete")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
