# Matching engine comparison: C++ locking and Go message passing

## Problem

This repository compares two implementations of the same limit-order book and
wire protocol:

- **C++ shared-memory locking:** one connection thread per client; instruments
  are shared objects in one process, and each instrument's book is mutated
  under that instrument's mutex.
- **Go message passing:** connection goroutines submit commands through a
  single dispatcher to a bounded channel per instrument; one worker goroutine
  owns each book and processes its commands without a book mutex.

Both engines implement the same request and ACK format, the same validation
and statuses, and matching cores with equivalent algorithmic structures:
ordered price levels, a FIFO queue per price level, and a hash index for
order lookup and cancel. The matching semantics are resting-price execution,
price priority, FIFO at equal price, ownership-checked cancel, and per-order
status codes. `docs/design.md` documents the exact contracts, data structures,
and changes from the original implementations; `AUTHORS` records provenance.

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

The benchmark driver is shared by both engines. The no-op server control and
single-thread in-process core benchmarks separate socket/driver cost from
matching-core cost. See `docs/design.md` for the concurrency structure, the
data structures, and the equivalence table.

## Protocol

Every request is 32 bytes and every response is a 12-byte ACK, both
little-endian over a Unix domain stream socket:

| Request offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | magic `MENG` |
| 4 | 1 | version `1` |
| 5 | 1 | type `B` (buy), `S` (sell), or `C` (cancel) |
| 6 | 2 | reserved, must be zero |
| 8 | 4 | client sequence, echoed in the ACK |
| 12 | 4 | order ID (new order ID or cancel target) |
| 16 | 4 | limit price for `B`/`S`; zero for `C` |
| 20 | 4 | quantity for `B`/`S`; zero for `C` |
| 24 | 8 | printable ASCII instrument, 1-8 bytes, NUL padded |

| ACK offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | magic `MACK` |
| 4 | 1 | version `1` |
| 5 | 1 | status code |
| 6 | 2 | reserved, zero |
| 8 | 4 | sequence copied from the request |

| Status | Name | Meaning |
| ---: | --- | --- |
| 0 | `OK` | New order was accepted (matched, partially matched, or rested). |
| 1 | `CANCELLED` | Owned live order was removed. |
| 2 | `NOT_FOUND` | No live order with that ID on that instrument. |
| 3 | `NOT_OWNER` | Live order belongs to another session. |
| 4 | `DUPLICATE_ID` | Another live order on that instrument has that ID. |
| 5 | `INVALID` | Header was valid, but fields or command contents were invalid. |

The server sends one ACK per accepted frame, after the command has been
applied to the book. Bad magic or version closes the connection without an
ACK. Field-level `INVALID` frames keep the connection open. Commands from one
connection are applied in wire order; there is no ordering guarantee between
connections. The ACK is the completion signal in the benchmark path; matching
events are available to the matching cores for tests. Full validation rules
and lifecycle details are in `protocol/README.md`.

## Benchmark results

Environment (recorded in
[`bench/results/published/environment.json`](bench/results/published/environment.json)):

- Host: AMD Ryzen 5 3600, 6 physical cores, 12 logical CPUs; Linux
  7.3.11-arch1-2 x86_64; `lscpu -e` maps CPUs 0-5 to cores 0-5 and CPUs 6-11
  to SMT siblings of cores 0-5.
- Server pinned to logical CPUs `0-7`; driver pinned to logical CPUs `8-11`.
  The sets are disjoint, but server and driver share physical cores through
  SMT on this 6-core host.
- Binaries measured: commit `8c0175028e4f`; g++ 16.2.1 (`-O2`, C++20);
  go1.27.5 (`GOMAXPROCS=8` for Go server runs).
- Workload: closed-loop clients, 30,000 measured ops/client after 2,000
  warmup ops/client, seed `20261230`. `hot` uses 1 symbol; `fanout` uses 16
  symbols. Cancel/add sequence and request stream are identical across
  engines (`trace_digest` in every raw JSON).
- Aggregation: median of 5 fresh-server trials per engine/workload/client
  count; no-op floor uses 3 trials; core baseline uses 5 trials of 300,000
  commands. Latency is measured from send through receipt of the 12-byte ACK.

![Network benchmark chart](bench/results/published/network.svg)

Observations from the medians below:

- At 8 clients on `hot`, C++ reaches 454,266 ops/s and Go reaches 230,193
  ops/s (ratio 1.97); p50/p99 are 14.70/39.56 µs for C++ and 31.56/77.89 µs
  for Go. On `fanout`, C++ reaches 477,845 ops/s and Go 232,136 ops/s (ratio
  2.06); p50/p99 are 13.30/35.36 µs and 30.42/79.23 µs.
- The no-op protocol server reaches 88,082 ops/s at 1 client and 529,765
  ops/s at 8 clients. At 1 client on `hot`, C++ is 87,858 ops/s (99.7% of the
  no-op median) and Go is 57,100 ops/s (64.8%), so the 1-client network
  measurement is mostly driver and socket cost. At 8 clients, C++ reaches
  85.7% (`hot`) and 90.2% (`fanout`) of the no-op median while Go reaches
  43.5% and 43.8%.
- In the single-thread in-process core replay, C++ processes 11.44M ops/s
  (`hot`, 87.41 ns/op) and 9.89M ops/s (`fanout`, 101.16 ns/op), while Go
  processes 4.20M ops/s (238.29 ns/op) and 3.92M ops/s (255.23 ns/op). Both
  accepted 239,651 new orders from the same 300,000-command trace.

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

Raw data and generated summaries:

- [Raw per-trial JSON](bench/results/published/raw/) (network, no-op, core)
- [`summary.csv`](bench/results/published/summary.csv) (medians and min/max
  ranges), [`core_summary.csv`](bench/results/published/core_summary.csv)
- [`table.md`](bench/results/published/table.md) (generated tables),
  [`network.svg`](bench/results/published/network.svg),
  [`core.svg`](bench/results/published/core.svg)
- [`environment.json`](bench/results/published/environment.json)
- Methodology, workload generator, controls, and limitations:
  [`docs/methodology.md`](docs/methodology.md)

Trial ranges in `summary.csv` are material on this host; for example the
single-client `hot` C++ trials span 67,349-132,371 ops/s. With more than one
client, cancels can return either `CANCELLED` or `NOT_FOUND` depending on
cross-client interleaving, so those status counts are not expected to match
between engines. The 6-physical-core limit and SMT sharing between the server
and driver CPU sets are documented in the methodology.

## How to run

Requirements: Linux with Unix domain sockets, `make`, `taskset` (util-linux),
a C++20 compiler (tested with g++ 16.2.1), Go 1.24+ (tested with 1.27.5),
and Python 3.10+ (tested with 3.14.10; the analysis scripts use the standard
library only).

```sh
make build       # C++ engine/conformance, Go engine/conformance/corebench,
                 # benchmark driver, C++ corebench
make test        # C++ normal + ASan/UBSan + TSan, Go normal + race,
                 # conformance, socket protocol tests, benchmark smoke tests
make smoke       # short benchmark matrix into bench/results/tmp/smoke
make publish     # full published matrix + analysis into bench/results/published
make clean
```

The Makefile defaults to `SERVER_CPUS=0-7` and `CLIENT_CPUS=8-11`, matching
the published host. Override them on machines with a different CPU layout,
for example `make smoke SERVER_CPUS=0-1 CLIENT_CPUS=2-3`.

Useful direct commands:

```sh
# Run either server by hand:
./build/cpp-engine --socket /tmp/engine.sock
./build/go-engine  --socket /tmp/engine.sock

# Run the driver against a server:
./build/bench-driver --socket /tmp/engine.sock --clients 4 --ops 30000 \
  --warmup 2000 --symbols 1 --seed 20261230 --output /tmp/trial.json

# Custom matrix and analysis:
python3 bench/run.py --help
python3 bench/run.py --clients 1-8 --ops 30000 --trials 5 \
  --server-cpus 0-7 --client-cpus 8-11
python3 bench/analyze.py --results-dir bench/results/published
```

`bench/run.py` requires disjoint server and driver CPU sets that exist on the
host; choose sets from `lscpu -e` before running on a different machine. A
fresh server is started per trial, and the script removes prior raw files in
the selected results directory before running. `make publish` overwrites the
published raw results and regenerates the CSV, SVG, and Markdown; the
environment file records the commit of the binaries used for that run.

## What to change next

- Add order types and lifecycle operations (market, IOC/FOK, cancel-replace)
  and self-trade prevention, updating the shared protocol, conformance
  fixtures, and both books together.
- Test pipelined and open-loop clients to measure engine service capacity
  separately from per-client round-trip latency; then compare against the
  closed-loop results here.
- Sweep symbol counts between 1 and 16 and add skewed symbol distributions and
  larger resting books; the current `hot`/`fanout` pair shows the endpoints.
- Profile before optimizing: measure the Go dispatcher/channel hop and worker
  scheduling cost, and C++ mutex contention and registry lookups, then try
  batch dispatch in Go or an event-loop/lock-sharding variant in C++ while
  keeping the matching core equivalent.
- Evaluate alternative indexes and price-level structures in both languages
  together (for example flat order-ID maps or a flat price array with a
  bitmap) and keep the shared trace and conformance tests as the gate.
- Repeat the published matrix on isolated hardware with SMT disabled or with
  server and driver on separate physical cores, performance governor pinned,
  and more trials, and report per-client latency distributions alongside
  pooled percentiles.
- Add deterministic concurrent replay checking (canonical event logs across
  both engines under identical interleavings) and fault/shutdown tests for
  in-flight connections.
