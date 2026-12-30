# Benchmark methodology

## Question

Under the same wire protocol, workload, host, and driver, what throughput and
request latency do these two implementations deliver:

- C++ shared-memory locking: connection threads mutate per-instrument books
  under a per-instrument mutex.
- Go message passing: connection goroutines submit commands through a
  dispatcher to bounded per-instrument worker channels; worker goroutines own
  their books.

The comparison is between concurrency models with matched matching-core data
structures, not between unrelated order-book algorithms. `docs/design.md`
records the equivalence contract and the data-structure changes.

## Harness structure

The harness has four parts:

1. `bench/driver.cpp`: single C++ load driver and benchmark server control.
2. `bench/run.py`: starts a fresh server process per trial, applies CPU
   affinity, runs the driver, checks output, and stores raw JSON.
3. `bench/corebench_cpp.cpp` and `engines/go/cmd/corebench/main.go`:
   single-thread in-process book benchmarks that replay the same emitted
   binary trace.
4. `bench/analyze.py`: aggregates raw JSON into CSV, Markdown, and SVG with
   Python's standard library only.

For each network trial, `run.py` creates a temporary Unix socket, starts a
fresh server process pinned to the server CPU set, waits for the socket to
accept a probe connection, runs the driver pinned to the driver CPU set, then
sends SIGTERM and checks that the server exits with status 0 and no stdout or
stderr output. Engine order alternates by trial number to reduce ordering
bias: odd trials run C++ then Go, even trials run Go then C++. No-op trials
run after the engine matrix.

## Workload generation

The driver generates every client's full request trace before the timed
region. Generation is deterministic given the seed and client index:

- PRNG: SplitMix64 seeded with
  `seed ^ (0x9e3779b97f4a7c15 * (client + 1))`.
- Order IDs: client `client` uses IDs starting at `1 + client * 1,000,000`;
  all clients therefore allocate disjoint IDs. Requests have sequence numbers
  starting at 1 per client.
- Each request draws a roll in `[0, 100)`.
  - 20%: cancel a randomly selected entry from the client's queue of passive
    orders, if that queue is non-empty.
  - Otherwise: choose a symbol uniformly, choose buy or sell with one PRNG
    bit, and allocate the next order ID.
  - If the roll is below 65 (so most non-cancel draws that fell through when
    no cancel target existed, plus passive orders from 20 through 64), place a
    non-crossing order: buy at `10000 - offset`, sell at `10000 + offset`,
    with `offset` in `1..12`; append it to the client's cancel queue.
  - Otherwise place a crossing order: buy at `10050` or sell at `9950`.
  - Quantity is in `1..100` for all new orders.
- Symbols are `HOT` for the 1-symbol workload and `S00` through `S15` for the
  16-symbol workload. Both workloads use the same PRNG stream structure.

The driver hashes all generated frames in client index order with FNV-1a
64-bit and reports the digest in every JSON result. Both engines and all
trials at the same configuration receive identical frame streams. The digest
is checked in tests and recorded in raw output.

Consequences of the shared hot order book:

- New orders always return status `OK`.
- Cancels return `CANCELLED` if the target is still live and owned by that
  client's session, and `NOT_FOUND` if the target was already filled by any
  client before the cancel reached the book.
- With one client, the result is deterministic. With multiple clients, the
  split between `CANCELLED` and `NOT_FOUND` depends on cross-client
  interleaving, so status counts can differ between engines and trials. The
  driver validates only that new orders return `OK` and cancels return
  `CANCELLED` or `NOT_FOUND`.

## What is timed

Each client is closed-loop: it sends one 32-byte request, waits for exactly
one 12-byte ACK, then sends the next. Warmup requests (`2000` per client in
the published run) execute before the barrier and are not included in
latency samples or throughput counts; their resulting book state is carried
into the measured phase. All clients wait at a condition-variable barrier
after warmup.

- Latency sample: `steady_clock` nanoseconds from immediately before sending
  the request to immediately after receiving and validating the 12-byte ACK.
- Throughput: `total_measured_ops / (latest client finish - barrier release
  timestamp)`, where `total_measured_ops = clients * ops_per_client`.
- Percentiles: nearest-rank over the pooled latency samples of all clients
  (`ceil(p/100 * n)`-th smallest, 1-based). p50, p90, p99, p99.9, min, max,
  and mean are stored in raw JSON.
- Every trial uses a fresh server process, a fresh socket, and fresh traces
  generated before timing.

The published run uses `30,000` measured ops per client and `2,000` warmup
ops per client, with `5` trials per engine/workload/client count and seed
`20261230`. `ops_per_client=30,000` keeps each trial short (tenths of a
second to a few seconds); trial ranges are included in `summary.csv` because
the host has background desktop activity and frequency scaling.

## Controls

### No-op protocol server

`bench-driver --noop-server --socket PATH` accepts the same Unix socket
connections, reads the same 32-byte frames, and writes a valid 12-byte ACK
with the request sequence and a type-appropriate status (`OK` for new orders,
`CANCELLED` for cancels), without maintaining any book state. It uses one
C++ thread per connection, matching the C++ server's socket style. Its
throughput is a reference for driver, socket, and per-connection-thread cost
under the same load generator; it is not a synchronization-model-neutral
floor for the Go goroutine path. The published run uses `3` trials per client
count for the no-op control.

### Single-thread in-process core

`bench-driver --emit-trace FILE --clients 1 --ops 300000 --warmup 0` writes a
binary file of 32-byte requests corresponding to one client's trace. Each
language's core benchmark:

1. Reads the trace and pre-resolves a book pointer for every command before
   timing (the symbol set is known from the trace).
2. Starts a timer and replays all commands in one thread/process with owner
   session 1, calling the book's add/cancel methods directly.
3. Reports elapsed nanoseconds, ns/op, ops/s, and the count of accepted new
   orders.

This excludes sockets, framing, goroutines, and locks, and isolates the
matching-core data structures on identical command streams. It is pinned to
one CPU and uses `5` trials per workload/engine. Both engines accept the same
number of new orders on each trace (239,651 in the published run), which is a
cross-check that the replay applied the same operations.

## Host and CPU pinning

The published data was collected on:

- AMD Ryzen 5 3600, 6 physical cores, 12 logical CPUs (`lscpu -e` maps CPUs
  0-5 to cores 0-5 and CPUs 6-11 to SMT siblings of cores 0-5).
- Linux 7.3.11-arch1-2, x86_64, 12 logical CPUs.
- C++: g++ 16.2.1, `-std=c++20 -O2 -g` with warnings as errors.
- Go: go1.27.5, `GOMAXPROCS=8` for Go server runs.
- Server pinned to logical CPUs `0-7`; driver pinned to logical CPUs `8-11`.
  `bench/run.py` uses `taskset -c`; the no-op server is pinned to `0-7` and
  its driver process to `8-11`.

The CPU sets are disjoint at the logical-CPU level, but this host has only
six physical cores and SMT is enabled. The server's `0-7` set spans all six
physical cores plus two siblings, and the driver's `8-11` set consists of
siblings of physical cores 2-5. Server and driver therefore share physical
cores. Absolute numbers are specific to this host; the no-op control and raw
trial ranges bound how much of the result is driver/IPC overhead and
run-to-run variance. Full environment details and the CPU topology table are
stored in `bench/results/published/environment.json`.

## Aggregation and files

For each `(workload, clients, engine)` group, `bench/analyze.py` reports the
median across trials for throughput, p50, and p99 latency. Min and max across
trials are in `summary.csv`; every trial's full JSON is under
`bench/results/published/raw/`.

Files in `bench/results/published/`:

- `raw/hot/`, `raw/fanout/`, `raw/noop/`: per-trial network JSON.
- `raw/core/`: per-trial in-process core JSON.
- `environment.json`: host, pinning, compiler, Go version, workload
  parameters, commit of the measured binaries, and raw CPU topology.
- `summary.csv`: medians and min/max ranges for network and no-op runs.
- `core_summary.csv`: medians and ranges for core runs.
- `network.svg`, `core.svg`: charts generated by `bench/analyze.py`.
- `table.md`: generated Markdown tables embedded in the root README.

## Reproducing

```sh
make build
make test
make smoke       # small end-to-end run into bench/results/tmp/smoke
make publish     # full run into bench/results/published and re-analysis
```

`python3 bench/run.py --help` lists options for client counts, trial counts,
ops per client, seeds, CPU sets, engines, workloads, and output directory.
To reproduce on another host, pass your own disjoint CPU sets, for example
`python3 bench/run.py --server-cpus 0-5 --client-cpus 6-11 --results-dir
bench/results/published` (check your own `lscpu -e` topology first).

## Limitations

- Closed-loop per-client requests mean offered load is bounded by each
  client's round-trip latency; the benchmark measures request/response
  behavior, not open-loop queueing or pipelined throughput.
- The no-op control is a C++ thread-per-connection server, so Go's result
  includes its own goroutine/channel scheduling costs above that reference.
- The host has 6 physical cores, SMT sharing between server and driver sets,
  background desktop processes, and a `schedutil` frequency governor. Medians
  reduce but do not remove trial noise; ranges should be consulted before
  interpreting small differences (for example, the no-op floor and C++ are
  close at 1 client, and a few C++ medians at 3 clients sit slightly above
  the no-op median due to noise).
- The core benchmark is single-threaded and therefore does not measure
  contention on shared books; the networked test is the contention test.
- The wire format supports only add and cancel limit orders; results may not
  generalize to cancel-replace, market orders, or multi-leg operations.

## Next measurements

- Run on an isolated machine with SMT disabled or with server and driver on
  separate physical cores, and record the governor and frequency.
- Increase ops per client or trial count; report per-client latency
  distributions in addition to pooled percentiles.
- Add a pipelined/open-loop driver variant to separate driver round-trip
  limits from engine service capacity.
- Add larger books and skewed symbol distributions, plus a symbol-count sweep
  between 1 and 16.
- Profile Go dispatcher/channel cost and C++ lock contention before choosing
  optimizations; rerun both engines and controls after each change.
