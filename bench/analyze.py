#!/usr/bin/env python3
"""Aggregate benchmark JSON into CSV, Markdown table, and dependency-free SVG charts."""

from __future__ import annotations

import argparse
import csv
import json
import math
import statistics
import sys
from collections import defaultdict
from pathlib import Path
from typing import Any, Callable, Iterable

ROOT = Path(__file__).resolve().parents[1]
WORKLOAD_LABELS = {
    "hot": "hot (1 symbol)",
    "fanout": "fanout (16 symbols)",
    "noop": "no-op floor",
}
WORKLOAD_ORDER = ("hot", "fanout")
ENGINE_ORDER = ("cpp", "go")
ENGINE_LABELS = {"cpp": "C++", "go": "Go", "noop": "No-op floor"}
COLORS = {"cpp": "#1f5fa8", "go": "#d2691e", "noop": "#70757a"}
SYMBOLS = {"cpp": "circle", "go": "square", "noop": "diamond"}


def load_records(raw_dir: Path) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    network: list[dict[str, Any]] = []
    for workload in ("hot", "fanout", "noop"):
        directory = raw_dir / workload
        if not directory.is_dir():
            continue
        for path in sorted(directory.glob("*.json")):
            payload = json.loads(path.read_text())
            payload["_path"] = str(path.relative_to(raw_dir.parent))
            network.append(payload)
    core: list[dict[str, Any]] = []
    core_dir = raw_dir / "core"
    if core_dir.is_dir():
        for path in sorted(core_dir.glob("*.json")):
            payload = json.loads(path.read_text())
            payload["_path"] = str(path.relative_to(raw_dir.parent))
            core.append(payload)
    return network, core


def group_records(
    records: Iterable[dict[str, Any]], keys: tuple[str, ...]
) -> dict[tuple[Any, ...], list[dict[str, Any]]]:
    grouped: dict[tuple[Any, ...], list[dict[str, Any]]] = defaultdict(list)
    for record in records:
        grouped[tuple(record[key] for key in keys)].append(record)
    return grouped


def median(values: Iterable[float]) -> float:
    return float(statistics.median(list(values)))


def summarize_network(records: list[dict[str, Any]]) -> list[dict[str, Any]]:
    grouped = group_records(records, ("workload", "clients", "engine"))
    rows: list[dict[str, Any]] = []
    for (workload, clients, engine), group in sorted(
        grouped.items(),
        key=lambda item: (
            item[0][0] not in WORKLOAD_ORDER,
            WORKLOAD_ORDER.index(item[0][0])
            if item[0][0] in WORKLOAD_ORDER
            else 99,
            item[0][1],
            item[0][2],
        ),
    ):
        throughput = [float(record["throughput_ops_s"]) for record in group]
        p50 = [float(record["latency_ns"]["p50"]) for record in group]
        p99 = [float(record["latency_ns"]["p99"]) for record in group]
        rows.append(
            {
                "workload": workload,
                "clients": clients,
                "engine": engine,
                "trials": len(group),
                "throughput_ops_s": median(throughput),
                "throughput_min_ops_s": min(throughput),
                "throughput_max_ops_s": max(throughput),
                "p50_ns": median(p50),
                "p50_min_ns": min(p50),
                "p50_max_ns": max(p50),
                "p99_ns": median(p99),
                "p99_min_ns": min(p99),
                "p99_max_ns": max(p99),
            }
        )
    return rows


def summarize_core(records: list[dict[str, Any]]) -> list[dict[str, Any]]:
    grouped = group_records(records, ("workload", "engine"))
    rows: list[dict[str, Any]] = []
    for (workload, engine), group in sorted(
        grouped.items(),
        key=lambda item: (
            WORKLOAD_ORDER.index(item[0][0])
            if item[0][0] in WORKLOAD_ORDER
            else 99,
            item[0][1],
        ),
    ):
        rates = [float(record["ops_per_s"]) for record in group]
        ns_per_op = [float(record["ns_per_op"]) for record in group]
        accepted = [int(record["accepted_new_orders"]) for record in group]
        trace_ops = [int(record["trace_ops"]) for record in group]
        rows.append(
            {
                "workload": workload,
                "engine": engine,
                "trials": len(group),
                "trace_ops": trace_ops[0],
                "accepted_new_orders": accepted[0],
                "ops_per_s": median(rates),
                "ops_per_s_min": min(rates),
                "ops_per_s_max": max(rates),
                "ns_per_op": median(ns_per_op),
            }
        )
    return rows


def write_summary_csv(path: Path, rows: list[dict[str, Any]]) -> None:
    fieldnames = [
        "workload",
        "clients",
        "engine",
        "trials",
        "throughput_ops_s",
        "throughput_min_ops_s",
        "throughput_max_ops_s",
        "p50_ns",
        "p50_min_ns",
        "p50_max_ns",
        "p99_ns",
        "p99_min_ns",
        "p99_max_ns",
    ]
    with path.open("w", newline="") as handle:
        writer = csv.DictWriter(handle, fieldnames=fieldnames)
        writer.writeheader()
        for row in rows:
            formatted = dict(row)
            for key in fieldnames:
                value = formatted[key]
                if isinstance(value, float):
                    formatted[key] = f"{value:.3f}"
            writer.writerow(formatted)


def write_core_csv(path: Path, rows: list[dict[str, Any]]) -> None:
    fieldnames = [
        "workload",
        "engine",
        "trials",
        "trace_ops",
        "accepted_new_orders",
        "ops_per_s",
        "ops_per_s_min",
        "ops_per_s_max",
        "ns_per_op",
    ]
    with path.open("w", newline="") as handle:
        writer = csv.DictWriter(handle, fieldnames=fieldnames)
        writer.writeheader()
        for row in rows:
            formatted = dict(row)
            for key in ("ops_per_s", "ops_per_s_min", "ops_per_s_max", "ns_per_op"):
                formatted[key] = f"{float(formatted[key]):.3f}"
            writer.writerow(formatted)


def fmt_rate(value: float) -> str:
    if value >= 1_000_000:
        return f"{value / 1_000_000:.2f}M"
    if value >= 1_000:
        return f"{value / 1_000:.1f}k"
    return f"{value:.0f}"


def fmt_axis_rate(value: float) -> str:
    if value == 0:
        return "0"
    if value >= 1_000_000:
        formatted = f"{value / 1_000_000:.1f}".rstrip("0").rstrip(".")
        return f"{formatted}M"
    if value >= 1_000:
        formatted = f"{value / 1_000:.1f}".rstrip("0").rstrip(".")
        return f"{formatted}k"
    return f"{value:.0f}"


def fmt_latency_us(ns: float) -> str:
    return f"{ns / 1000.0:.2f}"


def nice_max(value: float) -> float:
    if value <= 0:
        return 1.0
    exponent = math.floor(math.log10(value))
    magnitude = 10.0**exponent
    for multiple in (1, 2, 2.5, 5, 10):
        candidate = multiple * magnitude
        if value <= candidate + 1e-9:
            return candidate
    return 10.0 * magnitude


def svg_text(
    x: float,
    y: float,
    text: str,
    *,
    size: int = 12,
    anchor: str = "start",
    weight: str = "normal",
    fill: str = "#1f2328",
    rotate: float | None = None,
) -> str:
    escaped = (
        text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")
    )
    transform = (
        f' transform="rotate({rotate} {x:.1f} {y:.1f})"' if rotate is not None else ""
    )
    return (
        f'<text x="{x:.1f}" y="{y:.1f}" font-family="system-ui, -apple-system, '
        f'Segoe UI, sans-serif" font-size="{size}" font-weight="{weight}" '
        f'text-anchor="{anchor}" fill="{fill}"{transform}>{escaped}</text>'
    )


def svg_marker(symbol: str, x: float, y: float, color: str, size: float = 4.2) -> str:
    if symbol == "square":
        return (
            f'<rect x="{x - size:.1f}" y="{y - size:.1f}" width="{2 * size:.1f}" '
            f'height="{2 * size:.1f}" fill="{color}" stroke="white" stroke-width="1"/>'
        )
    if symbol == "diamond":
        return (
            f'<path d="M {x:.1f} {y - size - 0.8:.1f} L {x + size + 0.8:.1f} {y:.1f} '
            f'L {x:.1f} {y + size + 0.8:.1f} L {x - size - 0.8:.1f} {y:.1f} Z" '
            f'fill="{color}" stroke="white" stroke-width="1"/>'
        )
    return (
        f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{size:.1f}" fill="{color}" '
        f'stroke="white" stroke-width="1"/>'
    )


def draw_panel(
    parts: list[str],
    *,
    x0: float,
    y0: float,
    width: float,
    height: float,
    title: str,
    rows: list[dict[str, Any]],
    value_key: str,
    value_scale: Callable[[float], float],
    tick_format: Callable[[float], str],
    value_format: Callable[[float], str],
    clients: list[int],
) -> None:
    left = x0 + 62
    right = x0 + width - 14
    top = y0 + 30
    bottom = y0 + height - 38
    plot_w = right - left
    plot_h = bottom - top

    values = [
        value_scale(float(row[value_key])) for row in rows if row[value_key] is not None
    ]
    maximum = nice_max(max(values) if values else 1.0)
    parts.append(
        svg_text(x0 + 4, y0 + 16, title, size=13, weight="600")
    )
    # Grid and y labels.
    for tick in range(6):
        value = maximum * tick / 5.0
        y = bottom - plot_h * tick / 5.0
        parts.append(
            f'<line x1="{left:.1f}" y1="{y:.1f}" x2="{right:.1f}" y2="{y:.1f}" '
            f'stroke="#e4e7eb" stroke-width="1"/>'
        )
        parts.append(
            svg_text(
                left - 8,
                y + 4,
                tick_format(value),
                size=11,
                anchor="end",
                fill="#57606a",
            )
        )
    parts.append(
        f'<line x1="{left:.1f}" y1="{top:.1f}" x2="{left:.1f}" y2="{bottom:.1f}" '
        f'stroke="#8c959f" stroke-width="1"/>'
    )
    parts.append(
        f'<line x1="{left:.1f}" y1="{bottom:.1f}" x2="{right:.1f}" y2="{bottom:.1f}" '
        f'stroke="#8c959f" stroke-width="1"/>'
    )

    min_client = min(clients)
    max_client = max(clients)

    def x_for(client: int) -> float:
        if max_client == min_client:
            return left + plot_w / 2.0
        return left + plot_w * (client - min_client) / (max_client - min_client)

    for client in clients:
        x = x_for(client)
        parts.append(
            svg_text(
                x, bottom + 18, str(client), size=11, anchor="middle", fill="#57606a"
            )
        )
    parts.append(
        svg_text(
            left + plot_w / 2.0,
            bottom + 36,
            "clients",
            size=11,
            anchor="middle",
            fill="#57606a",
        )
    )

    for engine in ("noop", "cpp", "go"):
        series = sorted(
            (row for row in rows if row["engine"] == engine),
            key=lambda row: row["clients"],
        )
        if not series:
            continue
        points: list[tuple[float, float, int, str]] = []
        for row in series:
            x = x_for(int(row["clients"]))
            y = bottom - plot_h * min(value_scale(float(row[value_key])) / maximum, 1.0)
            points.append((x, y, int(row["clients"]), value_format(float(row[value_key]))))
        dash = ' stroke-dasharray="6 4"' if engine == "noop" else ""
        color = COLORS[engine]
        width = 2.0 if engine == "noop" else 2.6
        path = " ".join(
            f"{'M' if index == 0 else 'L'} {x:.1f} {y:.1f}"
            for index, (x, y, _, _) in enumerate(points)
        )
        parts.append(
            f'<path d="{path}" fill="none" stroke="{color}" stroke-width="{width}" '
            f'stroke-linejoin="round" stroke-linecap="round"{dash}/>'
        )
        for x, y, _, label in points:
            parts.append(
                "<g><title>"
                f"{ENGINE_LABELS[engine]} clients={label}"
                "</title>"
                + svg_marker(SYMBOLS[engine], x, y, color)
                + "</g>"
            )


def build_network_svg(
    rows: list[dict[str, Any]], environment: dict[str, Any]
) -> str:
    width = 1180
    height = 790
    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
        f'viewBox="0 0 {width} {height}" role="img">',
        '<rect width="100%" height="100%" fill="#ffffff"/>',
    ]
    commit = str(environment.get("git_commit", ""))[:12]
    subtitle = (
        f"medians across trials; server CPUs {environment.get('server_cpus', '?')}, "
        f"driver CPUs {environment.get('client_cpus', '?')}; "
        f"seed {environment.get('seed', '?')}"
    )
    if commit:
        subtitle += f"; commit {commit}"
    parts.append(
        svg_text(32, 30, "Matching engine benchmark: request send to ACK", size=19, weight="700")
    )
    parts.append(svg_text(32, 49, subtitle, size=11, fill="#57606a"))

    legend_x = 780
    for index, engine in enumerate(("cpp", "go", "noop")):
        x = legend_x + index * 122
        dash = ' stroke-dasharray="6 4"' if engine == "noop" else ""
        parts.append(
            f'<line x1="{x}" y1="24" x2="{x + 28}" y2="24" '
            f'stroke="{COLORS[engine]}" stroke-width="2.6"{dash}/>'
        )
        parts.append(svg_marker(SYMBOLS[engine], x + 14, 24, COLORS[engine], size=3.4))
        parts.append(svg_text(x + 34, 28, ENGINE_LABELS[engine], size=11))

    clients = sorted({int(row["clients"]) for row in rows})
    if not clients:
        clients = [1]
    margin_left = 58
    margin_top = 92
    gap_x = 72
    gap_y = 70
    panel_width = (width - margin_left - 26 - gap_x) / 2.0
    panel_height = (height - margin_top - 42 - gap_y) / 2.0

    noop_rows = [row for row in rows if row["workload"] == "noop"]

    for row_index, workload in enumerate(("hot", "fanout")):
        y0 = margin_top + row_index * (panel_height + gap_y)
        label = WORKLOAD_LABELS[workload]
        parts.append(
            svg_text(
                margin_left + 62,
                y0 - 8,
                f"Workload: {label}",
                size=13,
                weight="600",
                fill="#30363d",
            )
        )
        workload_rows = [
            row for row in rows if row["workload"] == workload
        ] + noop_rows
        draw_panel(
            parts,
            x0=margin_left,
            y0=y0,
            width=panel_width,
            height=panel_height,
            title="Throughput (ops/s)",
            rows=workload_rows,
            value_key="throughput_ops_s",
            value_scale=lambda value: value,
            tick_format=fmt_axis_rate,
            value_format=fmt_rate,
            clients=clients,
        )
        draw_panel(
            parts,
            x0=margin_left + panel_width + gap_x,
            y0=y0,
            width=panel_width,
            height=panel_height,
            title="p99 latency (µs)",
            rows=workload_rows,
            value_key="p99_ns",
            value_scale=lambda value: value / 1000.0,
            tick_format=lambda value: f"{value:.1f}" if value % 1 else f"{value:.0f}",
            value_format=lambda value: f"{value:.2f}",
            clients=clients,
        )
    parts.append("</svg>")
    return "\n".join(parts) + "\n"


def build_core_svg(rows: list[dict[str, Any]]) -> str:
    width = 760
    height = 390
    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
        f'viewBox="0 0 {width} {height}" role="img">',
        '<rect width="100%" height="100%" fill="#ffffff"/>',
        svg_text(32, 30, "Single-thread in-process matching core", size=17, weight="700"),
        svg_text(
            32,
            49,
            "shared binary trace; no sockets or protocol framing; medians across trials",
            size=11,
            fill="#57606a",
        ),
    ]
    for index, engine in enumerate(("cpp", "go")):
        x = 420 + index * 130
        parts.append(
            f'<rect x="{x}" y="16" width="12" height="12" rx="2" fill="{COLORS[engine]}"/>'
        )
        parts.append(svg_text(x + 18, 27, ENGINE_LABELS[engine], size=11))

    left, right = 90, width - 30
    top, bottom = 80, height - 55
    plot_w = right - left
    plot_h = bottom - top
    maximum = nice_max(max((float(row["ops_per_s"]) for row in rows), default=1.0))
    for tick in range(6):
        value = maximum * tick / 5.0
        y = bottom - plot_h * tick / 5.0
        parts.append(
            f'<line x1="{left}" y1="{y:.1f}" x2="{right}" y2="{y:.1f}" '
            f'stroke="#e4e7eb" stroke-width="1"/>'
        )
        parts.append(
            svg_text(
                left - 8,
                y + 4,
                fmt_axis_rate(value),
                size=11,
                anchor="end",
                fill="#57606a",
            )
        )
    parts.append(
        f'<line x1="{left}" y1="{top}" x2="{left}" y2="{bottom}" stroke="#8c959f"/>'
    )
    parts.append(
        f'<line x1="{left}" y1="{bottom}" x2="{right}" y2="{bottom}" stroke="#8c959f"/>'
    )
    parts.append(svg_text(left, top - 10, "ops/s", size=11, fill="#57606a"))

    workloads = [workload for workload in WORKLOAD_ORDER if any(r["workload"] == workload for r in rows)]
    if not workloads:
        workloads = sorted({row["workload"] for row in rows})
    group_width = plot_w / max(len(workloads), 1)
    bar_width = min(74.0, group_width * 0.28)
    for index, workload in enumerate(workloads):
        center = left + group_width * (index + 0.5)
        parts.append(
            svg_text(
                center,
                bottom + 22,
                WORKLOAD_LABELS.get(workload, workload),
                size=12,
                anchor="middle",
            )
        )
        for offset_index, engine in enumerate(ENGINE_ORDER):
            match = next(
                (
                    row
                    for row in rows
                    if row["workload"] == workload and row["engine"] == engine
                ),
                None,
            )
            if match is None:
                continue
            value = float(match["ops_per_s"])
            bar_height = plot_h * min(value / maximum, 1.0)
            x = center - bar_width - 3 + offset_index * (bar_width + 6)
            y = bottom - bar_height
            parts.append(
                f'<rect x="{x:.1f}" y="{y:.1f}" width="{bar_width:.1f}" '
                f'height="{bar_height:.1f}" rx="2" fill="{COLORS[engine]}"/>'
            )
            parts.append(
                svg_text(
                    x + bar_width / 2.0,
                    y - 7,
                    fmt_rate(value),
                    size=10,
                    anchor="middle",
                    fill="#30363d",
                )
            )
    parts.append("</svg>")
    return "\n".join(parts) + "\n"


def build_markdown(
    network_rows: list[dict[str, Any]],
    core_rows: list[dict[str, Any]],
    environment: dict[str, Any],
) -> str:
    lookup = {
        (row["workload"], int(row["clients"]), row["engine"]): row
        for row in network_rows
    }
    lines: list[str] = []
    lines.append("# Benchmark results")
    lines.append("")
    lines.append(
        f"- Host: {environment.get('cpu_model', 'unknown')}, "
        f"{environment.get('logical_cpus', '?')} logical CPUs, "
        f"{environment.get('kernel', 'unknown')} kernel"
    )
    lines.append(
        f"- Pinning: server CPUs `{environment.get('server_cpus', '?')}`, "
        f"driver CPUs `{environment.get('client_cpus', '?')}`"
    )
    lines.append(
        f"- Engine binaries: commit `{str(environment.get('git_commit', ''))[:12]}`; "
        f"`{environment.get('compiler', 'unknown')}`; `{environment.get('go_version', 'unknown')}`"
    )
    lines.append(
        f"- Workload: {environment.get('symbols', {}).get('hot', 1)} symbol (hot) or "
        f"{environment.get('symbols', {}).get('fanout', 16)} symbols (fanout); "
        f"{environment.get('ops_per_client', '?')} measured ops/client after "
        f"{environment.get('warmup_per_client', '?')} warmup ops/client; "
        f"seed `{environment.get('seed', '?')}`"
    )
    trials = environment.get("trials", "?")
    noop_trials = environment.get("noop_trials", "?")
    lines.append(
        f"- Aggregation: median of {trials} fresh-server trial(s) "
        "per engine/workload/client count; no-op floor uses "
        f"{noop_trials} trial(s)"
    )
    lines.append("")
    lines.append(
        "Latency is measured per request from send through receipt of the 12-byte ACK. "
        "Raw per-trial JSON is under `raw/`; full-precision medians and ranges are in "
        "`summary.csv`."
    )
    lines.append("")

    for workload in WORKLOAD_ORDER:
        present_clients = sorted(
            {
                int(row["clients"])
                for row in network_rows
                if row["workload"] == workload
            }
        )
        if not present_clients:
            continue
        label = WORKLOAD_LABELS[workload]
        lines.append(f"## Workload: {label}")
        lines.append("")
        lines.append(
            "| Clients | C++ ops/s | C++ p50 µs | C++ p99 µs | Go ops/s | Go p50 µs | "
            "Go p99 µs | No-op ops/s | No-op p99 µs |"
        )
        lines.append("| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
        for clients in present_clients:
            cells = [str(clients)]
            for engine in ("cpp", "go"):
                row = lookup.get((workload, clients, engine))
                if row is None:
                    cells.extend(["—", "—", "—"])
                else:
                    cells.extend(
                        [
                            f"{row['throughput_ops_s']:,.0f}",
                            fmt_latency_us(row["p50_ns"]),
                            fmt_latency_us(row["p99_ns"]),
                        ]
                    )
            noop = lookup.get(("noop", clients, "noop"))
            if noop is None:
                cells.extend(["—", "—"])
            else:
                cells.extend(
                    [
                        f"{noop['throughput_ops_s']:,.0f}",
                        fmt_latency_us(noop["p99_ns"]),
                    ]
                )
            lines.append("| " + " | ".join(cells) + " |")
        lines.append("")

    if core_rows:
        lines.append("## Single-thread in-process core")
        lines.append("")
        core_trials = environment.get("core_trials", "?")
        lines.append(
            f"One shared binary trace of {core_rows[0]['trace_ops']:,} commands is replayed "
            f"in one process/thread without sockets; median of {core_trials} trial(s) "
            "pinned to one CPU."
        )
        lines.append("")
        lines.append(
            "| Workload | C++ ops/s | C++ ns/op | Go ops/s | Go ns/op | Accepted new orders |"
        )
        lines.append("| --- | ---: | ---: | ---: | ---: | ---: |")
        for workload in WORKLOAD_ORDER:
            cpp = next(
                (r for r in core_rows if r["workload"] == workload and r["engine"] == "cpp"),
                None,
            )
            go = next(
                (r for r in core_rows if r["workload"] == workload and r["engine"] == "go"),
                None,
            )
            if cpp is None and go is None:
                continue
            accepted = (cpp or go)["accepted_new_orders"]
            lines.append(
                "| {label} | {cpp_rate} | {cpp_ns} | {go_rate} | {go_ns} | {accepted:,} |".format(
                    label=WORKLOAD_LABELS.get(workload, workload),
                    cpp_rate=f"{cpp['ops_per_s']:,.0f}" if cpp else "—",
                    cpp_ns=f"{cpp['ns_per_op']:.2f}" if cpp else "—",
                    go_rate=f"{go['ops_per_s']:,.0f}" if go else "—",
                    go_ns=f"{go['ns_per_op']:.2f}" if go else "—",
                    accepted=accepted,
                )
            )
        lines.append("")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--results-dir",
        type=Path,
        default=ROOT / "bench" / "results" / "published",
    )
    args = parser.parse_args()
    results_dir: Path = args.results_dir
    raw_dir = results_dir / "raw"
    if not raw_dir.is_dir():
        print(f"missing raw results directory: {raw_dir}", file=sys.stderr)
        return 2
    environment_path = results_dir / "environment.json"
    environment = (
        json.loads(environment_path.read_text()) if environment_path.exists() else {}
    )

    network, core = load_records(raw_dir)
    if not network:
        print("no network trial records found", file=sys.stderr)
        return 2
    network_rows = summarize_network(network)
    core_rows = summarize_core(core)

    write_summary_csv(results_dir / "summary.csv", network_rows)
    write_core_csv(results_dir / "core_summary.csv", core_rows)
    (results_dir / "network.svg").write_text(
        build_network_svg(network_rows, environment)
    )
    if core_rows:
        (results_dir / "core.svg").write_text(build_core_svg(core_rows))
    (results_dir / "table.md").write_text(
        build_markdown(network_rows, core_rows, environment)
    )
    print(f"wrote summary.csv, core_summary.csv, table.md, network.svg in {results_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
