# Benchmark results

- Host: AMD Ryzen 5 3600 6-Core Processor, 12 logical CPUs, 7.3.11-arch1-2 kernel
- Pinning: server CPUs `0-7`, driver CPUs `8-11`
- Engine binaries: commit `8c0175028e4f`; `g++ (GCC) 16.2.1 20260810`; `go version go1.27.5-X:nodwarf5 linux/amd64`
- Workload: 1 symbol (hot) or 16 symbols (fanout); 30000 measured ops/client after 2000 warmup ops/client; seed `20261230`
- Aggregation: median of 5 fresh-server trial(s) per engine/workload/client count; no-op floor uses 3 trial(s)

Latency is measured per request from send through receipt of the 12-byte ACK. Raw per-trial JSON is under `raw/`; full-precision medians and ranges are in `summary.csv`.

## Workload: hot (1 symbol)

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

## Workload: fanout (16 symbols)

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

## Single-thread in-process core

One shared binary trace of 300,000 commands is replayed in one process/thread without sockets; median of 5 trial(s) pinned to one CPU.

| Workload | C++ ops/s | C++ ns/op | Go ops/s | Go ns/op | Accepted new orders |
| --- | ---: | ---: | ---: | ---: | ---: |
| hot (1 symbol) | 11,440,498 | 87.41 | 4,196,473 | 238.29 | 239,651 |
| fanout (16 symbols) | 9,885,405 | 101.16 | 3,917,987 | 255.23 | 239,651 |
