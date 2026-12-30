# Design and equivalence

This document describes the two matching engines, the semantic contract they
share, and the exact data-structure changes made from the original course
implementations. Provenance is recorded in `AUTHORS`.

## Scope

Both engines implement limit orders, cancels, and an in-memory book per
instrument. They do not implement market orders, cancel-replace, stop orders,
self-trade prevention, persistence, or risk checks. `protocol/README.md` is
the wire-level contract.

## Shared matching contract

- A new order is checked for `quantity > 0` and for a live duplicate order ID
  on the same instrument before any matching occurs. IDs are unique across
  both sides of an instrument's book; buy IDs and sell IDs share one namespace.
- An incoming order matches against the opposite side in price priority, then
  FIFO at equal price.
- Executions use the resting order's price.
- A partially filled resting order stays at the front of its price level and
  keeps its queue position. Its execution ID increments by one per execution
  starting from 1.
- After all possible executions, a positive remainder rests at the incoming
  order's limit price. Events for a command are ordered as executions first,
  then the resting remainder (`ADDED`), or the single `CANCELLED` event.
- A cancel checks existence first (`NOT_FOUND`), then ownership
  (`NOT_OWNER`), then removes the order (`CANCELLED`). Only the connection
  session that created the resting order may cancel it.
- A fully filled or previously cancelled ID is no longer live, so a later
  cancel returns `NOT_FOUND` and the ID may be reused.
- Different instruments have independent books and ID namespaces.
- A connection's commands are serialized in wire order. There is no total
  order across connections; the order in which commands acquire the
  instrument's serialization point defines time priority.
- Incoming orders may match resting orders from the same session.

Both books expose the same typed events (`ADDED`, `EXECUTED`, `CANCELLED`)
and statuses. The conformance executables serialize those events into a
canonical text form; `protocol/fixtures/matching.trace` plus fixed-seed random
traces are compared byte-for-byte between the C++ and Go cores.

## C++: shared-memory locking

### Concurrency structure

- The listener accepts Unix domain stream connections. Each connection gets a
  session ID and one dedicated connection thread (`engines/cpp/src/server.cpp`).
- The connection thread reads 32-byte requests with exact blocking reads,
  decodes the frame, calls `Exchange`, encodes the 12-byte ACK, and writes it
  with exact blocking writes. The ACK is sent after the book mutation returns.
- `Exchange` stores instruments in
  `std::unordered_map<std::string, std::shared_ptr<Instrument>>` protected by
  a `std::shared_mutex` (`engines/cpp/include/matching/exchange.hpp`).
  Lookups take the shared lock. Missing instruments are created under the
  unique lock with a second lookup. The registry lock is released before the
  instrument lock is taken.
- Each `Instrument` owns a `std::mutex` and a `Book`. Commands on different
  instruments proceed in parallel; commands on the same instrument serialize
  on its mutex. `shared_ptr` keeps an instrument alive while a thread uses it
  after releasing the registry lock.
- Termination signals are blocked in all threads and consumed through a
  `signalfd` in the accept loop. The server closes its listener and shuts down
  client sockets, joins connection threads, and unlinks the socket path.

### Book data structure

`engines/cpp/include/matching/book.hpp` and `engines/cpp/src/book.cpp` use:

- Bids: `std::map<Price, std::list<RestingOrder>, std::greater<Price>>`.
- Asks: `std::map<Price, std::list<RestingOrder>>`.
- FIFO queue: `std::list<RestingOrder>` per price level.
- Index: `std::unordered_map<OrderId, Location>` where `Location` holds the
  side, price, and `std::list` iterator.

Consequences:

- Price-level insertion, deletion, and best-price access are O(log L) in the
  number of price levels.
- Resting at the tail of a level and matching from the head are O(1).
- Cancel and duplicate-ID checks are expected O(1) through the index; removing
  a middle order does not scan the queue.
- Empty price levels are erased from the map.
- `Book::validate()` checks level/queue/index consistency, remaining
  quantities, execution IDs, and that best bid is below best ask.

### Changes from the original C++ implementation

The original stored resting orders in two `std::set<std::shared_ptr<order>>`
instances ordered by price and timestamp, held a shared pointer in both the
set and external command code, and used a custom bucket-striped `HashMap` with
a rehash lock for instrument registration. Cancellation erased from the set
and relied on order state; there was no session ownership check in the book.

The rewritten core:

- Replaces the per-order sets with a price-level map plus a FIFO list per
  level and an order-ID index, so cancel does not search a tree or queue and
  matching always takes the front of a level directly.
- Replaces timestamp comparison inside the ordered container with list
  order, which is the FIFO order itself.
- Moves ownership, duplicate-ID, lifecycle, and cancel checks into `Book`.
- Replaces the custom concurrent hash map with a `shared_mutex`-protected
  registry of `shared_ptr<Instrument>`, moving concurrency control to one
  mutex per instrument.
- Separates the typed matching core from the socket server and removes stdout
  event formatting from the measured path.

## Go: message passing

### Concurrency structure

- The listener goroutine accepts connections; each connection is handled by a
  goroutine (`engines/go/cmd/engine/main.go`). A per-process atomic counter
  assigns session IDs.
- The connection goroutine reads 32-byte frames with `io.ReadFull`, decodes
  them, submits a command to `engine.Engine`, waits for its reply, and writes
  the 12-byte ACK. The ACK is written after the worker returns.
- `Engine` has one dispatcher goroutine. It receives commands from a channel
  and routes them by the instrument name carried on every request to a
  per-instrument worker (`engines/go/internal/engine/engine.go`).
- Each worker owns a bounded request channel (capacity 1000) and one `Book`.
  A single worker goroutine drains that channel and is the only goroutine
  that accesses its book; there is no mutex in the book path. The reply
  channel returns the status to the connection goroutine.
- Cancels carry their own instrument on the wire, so the dispatcher routes
  every command directly. This removes the original global
  `orderIDToInstrument` map and avoids a global lookup/cache on cancels.
- Shutdown stops the dispatcher, closes worker queues, drains queued
  requests, and waits for workers. Connection goroutines exit when the
  server closes their connections on SIGINT/SIGTERM.

### Book data structure

`engines/go/internal/book/book.go` and `treap.go` use:

- `sideBook`: a treap root plus `map[OrderID]location`.
- `level`: price, deterministic priority, `*list.List` FIFO queue, and left
  and right treap children.
- `location`: the level node and `*list.Element` for the order.

The treap is ordered by price and uses `splitmix64(price + constant)` for
priorities. This gives a deterministic, expected-balanced tree whose shape
does not depend on `math/rand` state. Best bid walks right; best ask walks
left. Removing an empty level merges its children. `container/list` provides
O(1) append, front removal, and middle removal through the stored element.
The index maps each live order ID to its level and list element, giving O(1)
expected lookup/removal after routing. `Book.Validate()` checks the BST and
level queues, every index entry, remaining quantities, execution IDs, and the
uncrossed spread condition.

### Changes from the original Go implementation

The original used a `SortedList` per side: a `[]*Order` kept sorted by
price/time. Insertion scanned from the end and shifted the slice; cancel
called `HasID` and `Remove`, both linear scans; and a global map in the
dispatcher mapped order IDs to instruments for cancels. There was no session
ownership field in the book.

The rewritten core:

- Replaces the sorted slice with a price-level treap, a FIFO `container/list`
  per level, and an order-ID index, so price access is O(log L) and cancel is
  expected O(1) without scanning orders or shifting a slice.
- Keeps the message-passing pipeline (dispatcher plus one worker goroutine and
  bounded channel per instrument) without adding locks to the book.
- Routes every command by the instrument on the frame and removes the global
  order-ID-to-instrument map.
- Adds ownership, duplicate-ID, lifecycle, and status handling inside `Book`,
  matching the C++ book.
- Replaces stdout-only event output with typed events for conformance tests;
  the default socket path returns only the ACK.

## Equivalence and deliberate differences

| Aspect | C++ | Go |
| --- | --- | --- |
| Serialization point | Per-instrument `std::mutex` | Per-instrument worker goroutine |
| Client concurrency | One OS thread per connection | One goroutine per connection |
| Cross-instrument dispatch | Shared registry, then instrument mutex | Dispatcher goroutine, then worker channel |
| Price levels | `std::map` (red-black tree) | Treap keyed by price |
| FIFO queue | `std::list` per level | `container/list` per level |
| Cancel/duplicate index | `std::unordered_map` to list iterator | Go `map` to node/element |
| Command routing data | Instrument string on every command | Instrument string on every command |
| Ownership and duplicate checks | In `Book` | In `Book` |
| Backpressure | Blocking mutex acquisition per instrument | Bounded channel (1000) per instrument plus dispatcher |

The data structures are algorithmically equivalent: ordered price-level
search, a FIFO list at each level, and a hash index for O(1) cancel. The
remaining differences are the concurrency mechanisms under comparison
(lock-protected shared memory versus copied/message-passed ownership) and the
choice of balanced ordered tree in each language. Both engines parse the
same 32-byte frames, perform the same validation, return the same 12-byte ACK
statuses, and are checked against the same conformance traces.

## Verification

- C++ unit and concurrency tests: `make -C engines/cpp test`,
  `test-sanitize` (ASan/UBSan), `test-tsan` (TSan).
- Go book, engine, and protocol tests: `go test ./...` and `go test -race ./...`.
- Shared text-trace conformance: `tests/conformance_test.py`.
- Socket-level protocol and lifecycle tests: `tests/protocol_test.py` covers
  split reads, pipelined requests, malformed frames, multiple clients,
  ownership, duplicate IDs, and SIGTERM shutdown.
- Benchmark harness smoke tests: `tests/benchmark_test.py`.
