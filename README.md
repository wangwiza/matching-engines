# Matching engine comparison: C++ locking and Go message passing

## Problem

Compare two concurrency models for the same limit-order book and wire protocol:

- **C++ shared-memory locking:** one connection thread per client; instruments are shared objects in one process, and each book is mutated under its instrument mutex.
- **Go message passing:** connection goroutines send commands through one dispatcher to a bounded channel per instrument; one worker goroutine owns each book and mutates it without a book mutex.

Both engines use equivalent book algorithms (ordered price levels, FIFO queue per level, hash index for lookup/cancel), the same matching rules, validation, and status codes. Exact semantics, data structures, and changes from the originals are in [`docs/design.md`](docs/design.md).

**Why this matters.** This asks whether a per-instrument order book is better protected by a lock or owned by a worker receiving messages. Holding the protocol, request stream, and book algorithm fixed isolates the concurrency-model cost. A no-op protocol server and single-thread core control separate socket/driver cost from book/runtime cost. The result is evidence for this host and workload, not a general language ranking.

**Provenance.** This is a clean rewrite with new history, based on the original matching-engine repositories:

- C++: <https://github.com/wangwiza/matching-engine-cpp/tree/31fe3a2dfb044aef7bcce288a52cd2fe8226bb22>
- Go: <https://github.com/wangwiza/matching-engine-golang/tree/01c6e49e07f3dc780520fc6c9b5f386ed0d1159b>

Original design and implementation by David Zhu and William Wang; see [`AUTHORS`](AUTHORS). Only matching-engine code and design were carried over—course PDFs, graders, reports, and submission artifacts are excluded, and the original repositories are untouched.

## Architecture

```text
                  benchmark driver (bench/driver.cpp)
             one thread per client, deterministic request trace
                    32-byte request / 12-byte ACK over AF_UNIX
                 ______________________|______________________
                |                                             |
        C++ engine (cpp-engine)                       Go engine (go-engine)
  accept loop -> session ID                    accept loop -> goroutine per
  thread per connection                        connection, session ID
        |                                             |
  recv/parse 32-byte frame                     read/parse 32-byte frame
        |                                             |
  Exchange registry                            submit Command, wait reply
  shared_mutex + unordered_map                       |
  shared_ptr<Instrument>                       dispatcher goroutine
        |                                             |
  lock Instrument::mutex                       bounded channel per instrument
        |                                             |
  Book:                                        worker goroutine owns Book:
  std::map price levels                        treap price levels
  std::list FIFO per level                     container/list FIFO per level
  unordered_map order index                    map order index
        |                                             |
  encode ACK 12 bytes                          encode ACK 12 bytes
        |                                             |
  exact socket write                           exact socket write
```

Both engines use the same benchmark driver. The no-op server and core benchmarks are controls; details are in [`docs/methodology.md`](docs/methodology.md).

## Protocol

Little-endian over a Unix domain stream socket. Every request is 32 bytes and every ACK is 12 bytes.

| Request offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | magic `MENG` |
| 4 | 1 | version `1` |
| 5 | 1 | type `B` (buy), `S` (sell), or `C` (cancel) |
| 6 | 2 | reserved, zero |
| 8 | 4 | client sequence, echoed in the ACK |
| 12 | 4 | order ID (new order or cancel target) |
| 16 | 4 | limit price for `B`/`S`; zero for `C` |
| 20 | 4 | quantity for `B`/`S`; zero for `C` |
| 24 | 8 | printable ASCII instrument, 1–8 bytes, NUL padded |

| ACK offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | magic `MACK` |
| 4 | 1 | version `1` |
| 5 | 1 | status code |
| 6 | 2 | reserved, zero |
| 8 | 4 | sequence copied from the request |

| Status | Name | Meaning |
| ---: | --- | --- |
| 0 | `OK` | New order accepted (matched, partial, or rested). |
| 1 | `CANCELLED` | Owned live order removed. |
| 2 | `NOT_FOUND` | No live order with that ID on that instrument. |
| 3 | `NOT_OWNER` | Live order belongs to another session. |
| 4 | `DUPLICATE_ID` | Another live order on that instrument has that ID. |
| 5 | `INVALID` | Valid header, invalid fields or command contents. |

The ACK is sent after the book mutation. Bad magic or version closes the connection without an ACK; field-level `INVALID` frames keep it open. Commands from one connection are applied in wire order; there is no ordering guarantee between connections. Full rules are in [`protocol/README.md`](protocol/README.md).

## Benchmark results

Setup: AMD Ryzen 5 3600 (6 physical cores, 12 logical CPUs), Linux 7.3.11; server pinned to logical CPUs `0-7`, driver to `8-11` (disjoint logical CPUs, but shared physical cores via SMT). Binaries measured at commit `8c01750`: g++ 16.2.1 (`-O2`, C++20), Go 1.27.5 (`GOMAXPROCS=8`). Closed-loop clients; 30,000 measured ops after 2,000 warmup ops per client; seed `20261230`; identical request streams for both engines; `hot` = 1 symbol, `fanout` = 16 symbols. Values are medians of 5 fresh-server trials (3 for no-op); latency is request send to ACK receipt. Full environment: [`environment.json`](bench/results/published/environment.json).

**What the results show:**

- At 8 clients C++ delivers about 2× the throughput at lower latency: `hot` 454,266 vs 230,193 ops/s (p50/p99 14.70/39.56 vs 31.56/77.89 µs); `fanout` 477,845 vs 232,136 ops/s (13.30/35.36 vs 30.42/79.23 µs).
- On the identical trace, single-thread core C++ is 2.5–2.7× faster (11.44M vs 4.20M ops/s `hot`; 9.89M vs 3.92M `fanout`), so much of the gap is per-command book/runtime cost rather than concurrency alone.
- At 1 client `hot`, C++ reaches 99.7% and Go 64.8% of the no-op floor, so socket/driver cost dominates. At 8 clients C++ reaches 86–90% of the floor and Go 43–44%, where dispatch/channel and core cost become visible.
- The `hot`/`fanout` pair does not show a large change between 1 and 16 symbols for either engine; it does not by itself attribute the gap to lock contention. Profiling is needed for that.
- This host has wide trial ranges, SMT sharing, background load, and only 6 physical cores. See ranges in [`summary.csv`](bench/results/published/summary.csv) and limitations in [`docs/methodology.md`](docs/methodology.md).

![Network benchmark chart](bench/results/published/network.svg)

### Workload: hot (1 symbol)

| Clients | C++ ops/s | C++ p50 µs | C++ p99 µs | Go ops/s | Go p50 µs | Go p99 µs | No-op ops/s | No-op p99 µs |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 87,858 | 10.93 | 17.93 | 57,100 | 15.85 | 31.03 | 88,082 | 15.24 |
| 2 | 157,193 | 10.90 | 18.02 | 124,475 | 14.68 | 31.66 | 167,103 | 15.00 |
| 3 | 276,342 | 9.58 | 17.17 | 135,534 | 19.78 | 48.61 | 245,702 | 16.54 |
| 4 | 324,995 | 9.95 | 23.06 | 160,795 | 22.58 | 53.38 | 356,810 | 19.16 |
| 5 | 351,633 | 12.08 | 29.88 | 177,342 | 25.89 | 57.81 | 394,389 | 22.04 |
| 6 | 386,722 | 13.05 | 35.10 | 197,487 | 27.73 | 62.69 | 467,190 | 24.56 |
| 7 | 406,809 | 14.27 | 37.56 | 213,583 | 29.81 | 68.33 | 499,387 | 23.93 |
| 8 | 454,266 | 14.70 | 39.56 | 230,193 | 31.56 | 77.89 | 529,765 | 30.64 |

### Workload: fanout (16 symbols)

| Clients | C++ ops/s | C++ p50 µs | C++ p99 µs | Go ops/s | Go p50 µs | Go p99 µs | No-op ops/s | No-op p99 µs |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 86,171 | 11.27 | 16.38 | 45,032 | 22.75 | 35.14 | 88,082 | 15.24 |
| 2 | 163,056 | 11.23 | 17.26 | 76,462 | 25.38 | 45.44 | 167,103 | 15.00 |
| 3 | 259,839 | 10.75 | 16.45 | 116,869 | 23.38 | 48.53 | 245,702 | 16.54 |
| 4 | 316,477 | 11.21 | 25.77 | 153,895 | 24.02 | 53.96 | 356,810 | 19.16 |
| 5 | 339,653 | 11.18 | 25.83 | 180,651 | 25.86 | 55.37 | 394,389 | 22.04 |
| 6 | 398,045 | 12.83 | 32.68 | 205,067 | 26.70 | 58.62 | 467,190 | 24.56 |
| 7 | 431,973 | 13.04 | 33.75 | 221,648 | 28.94 | 67.92 | 499,387 | 23.93 |
| 8 | 477,845 | 13.30 | 35.36 | 232,136 | 30.42 | 79.23 | 529,765 | 30.64 |

### Single-thread in-process core

![Core benchmark chart](bench/results/published/core.svg)

| Workload | C++ ops/s | C++ ns/op | Go ops/s | Go ns/op | Accepted new orders |
| --- | ---: | ---: | ---: | ---: | ---: |
| hot (1 symbol) | 11,440,498 | 87.41 | 4,196,473 | 238.29 | 239,651 |
| fanout (16 symbols) | 9,885,405 | 101.16 | 3,917,987 | 255.23 | 239,651 |

Data: [`raw/`](bench/results/published/raw/) per-trial JSON · [`summary.csv`](bench/results/published/summary.csv) medians/ranges · [`core_summary.csv`](bench/results/published/core_summary.csv) · [`table.md`](bench/results/published/table.md) · [`network.svg`](bench/results/published/network.svg) · [`core.svg`](bench/results/published/core.svg) · [`environment.json`](bench/results/published/environment.json).

With more than one client, cancel statuses can be `CANCELLED` or `NOT_FOUND` depending on interleaving, so status counts may differ between engines; request-stream digests match.

## How to run

Requirements: Linux with `make`, `taskset`, a C++20 compiler, Go 1.24+, and Python 3.10+ (standard library only). Tested with g++ 16.2.1, Go 1.27.5, Python 3.14.10.

```sh
make build       # engines, driver, conformance and core benchmarks
make test        # C++ (normal, ASan/UBSan, TSan), Go (normal, race),
                 # conformance, protocol, benchmark smoke tests
make smoke       # short matrix into bench/results/tmp/smoke
make publish     # full matrix and analysis into bench/results/published
```

The Makefile defaults to `SERVER_CPUS=0-7 CLIENT_CPUS=8-11`; override for your CPU layout, e.g. `make smoke SERVER_CPUS=0-1 CLIENT_CPUS=2-3`.

```sh
./build/cpp-engine --socket /tmp/engine.sock
./build/bench-driver --socket /tmp/engine.sock --clients 8 --ops 30000 \
  --warmup 2000 --symbols 1 --seed 20261230 --output /tmp/trial.json

python3 bench/run.py --help
python3 bench/run.py --clients 1-8 --ops 30000 --trials 5 \
  --server-cpus 0-7 --client-cpus 8-11
python3 bench/analyze.py --results-dir bench/results/published
```

`run.py` requires disjoint CPU sets that exist on the host (check `lscpu -e`), starts a fresh server per trial, and replaces prior raw files in the output directory. `make publish` regenerates the published CSV, SVG, and Markdown.

## What to change next

- Add market/IOC/FOK and cancel-replace orders plus self-trade prevention, updating protocol, conformance fixtures, and both books together.
- Add pipelined/open-loop clients to measure service capacity separately from closed-loop round-trip latency.
- Sweep symbol counts, symbol skew, and resting-book sizes; only the 1- and 16-symbol endpoints are measured here.
- Profile Go dispatcher/channel scheduling and C++ lock contention before optimizing; compare batch dispatch or sharded locking while keeping the books equivalent.
- Test on isolated hardware with SMT disabled or disjoint physical cores, fewer background processes, and more trials; report per-client latency distributions.
- Add concurrent replay checks for canonical event logs across engines and fault/shutdown tests for in-flight connections.
