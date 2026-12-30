# Engine protocol, version 1

Both engines accept fixed-size binary frames over a Unix domain stream socket.
All integers are unsigned little-endian. The server assigns a session ID to
each connection; session IDs are not carried on the wire.

## Request (32 bytes)

| Offset | Size | Field | Meaning |
| --- | ---: | --- | --- |
| 0 | 4 | magic | ASCII `MENG` |
| 4 | 1 | version | `1` |
| 5 | 1 | type | ASCII `B` (buy), `S` (sell), or `C` (cancel) |
| 6 | 2 | reserved | must be zero |
| 8 | 4 | sequence | client request sequence, echoed in the ACK |
| 12 | 4 | order_id | new order ID, or the order to cancel |
| 16 | 4 | price | limit price for `B`/`S`; zero for `C` |
| 20 | 4 | quantity | order quantity for `B`/`S`; zero for `C` |
| 24 | 8 | instrument | printable ASCII, non-empty, NUL padded |

The instrument occupies up to eight non-NUL bytes followed only by NUL bytes.
All bytes before the first NUL must be printable ASCII (`0x21` through
`0x7e`). There is no length prefix.

## Response / ACK (12 bytes)

The server sends exactly one ACK for each accepted frame, after the command
has been applied to the book.

| Offset | Size | Field | Meaning |
| --- | ---: | --- | --- |
| 0 | 4 | magic | ASCII `MACK` |
| 4 | 1 | version | `1` |
| 5 | 1 | status | status code below |
| 6 | 2 | reserved | zero |
| 8 | 4 | sequence | copied from the request |

| Status | Name | Meaning |
| ---: | --- | --- |
| 0 | `OK` | New order accepted. It may have fully filled, partially filled, or rested. |
| 1 | `CANCELLED` | Live order was owned by this session and was removed. |
| 2 | `NOT_FOUND` | No live order with that ID exists on the instrument. |
| 3 | `NOT_OWNER` | The live order belongs to a different session. |
| 4 | `DUPLICATE_ID` | Another live order on this instrument already has that ID. |
| 5 | `INVALID` | Frame header was valid but fields or command contents were invalid. |

The connection stays open after `INVALID`. A request with a bad magic, version,
or a truncated frame closes the connection; malformed requests are never
partially applied.

## Ordering and matching rules

- A connection's commands are applied one at a time in wire order.
- There is no ordering guarantee between different connections. The order in
  which commands reach an instrument's serialization point defines time
  priority.
- Executions use the resting order's price. Remaining quantity from an incoming
  order rests only after all possible matching at its limit price is complete.
- Same-price orders execute FIFO. A partially filled resting order keeps its
  queue position.
- Only the session that created a live order may cancel it.
- Order IDs must be unique among live orders on the same instrument. An ID can
  be reused after the previous order is fully filled or cancelled. IDs on
  different instruments do not conflict.
- Cancelling a filled or previously cancelled order returns `NOT_FOUND`.
- An incoming order may match its own session's resting orders; there is no
  self-trade prevention.

## Benchmark behavior

The benchmark path does not serialize or print matching events. Typed matching
events are available from the matching cores for tests. The ACK is the
completion signal used to measure request latency.
