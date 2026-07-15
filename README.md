# Limit Order Book and Matching Engine

A C++17 matching engine that takes buy and sell orders over TCP, matches them by best price and then arrival time, and saves the order book to disk so it survives a crash.

**Stack:** C++17 · POSIX sockets · standard threads · Python 3 (load test)

**Platforms:** Linux and macOS

---

## Contents

1. [Quick start](#quick-start)
2. [Architecture](#architecture)
3. [Key engineering decisions](#key-engineering-decisions)
4. [Order types](#order-types)
5. [Tests and results](#tests-and-results)
6. [Project structure](#project-structure)

---

## Quick start

```bash
make                  # build
make test             # run unit tests
./build/engine        # start the engine on port 8080

# In a second terminal
python3 tests/load_test.py --orders 1000 --clients 50
```

Press Ctrl+C in the engine terminal to stop it and print the book, trade stats and latency.

To send orders by hand, run `nc localhost 8080` and type:

```
NEW 1 SELL LIMIT 100 101.25
NEW 2 BUY LIMIT 40 101.25
CANCEL 1
```

---

## Architecture

```
 Clients ──TCP──▶ Network thread ──queue──▶ Matching thread ──▶ trades.log
                                                  │
                                                  ▼
                                           Snapshot thread ──▶ book.snap
```

- **Network thread** reads orders from all clients and puts them on a queue.
- **Matching thread** is the only thread that touches the order book.
- **Snapshot thread** saves the book to disk every 3 seconds.

---

## Key engineering decisions

- **One thread owns the book.** Network and disk work never slow down or interfere with matching.
- **Fast cancels.** Every order ID points directly to its place in the book, so cancelling or modifying an order takes constant time.
- **Prices stored as whole numbers** (101.25 becomes 10125) to avoid floating-point rounding errors.
- **Safe snapshots.** Each snapshot is written to a temporary file and then swapped in, so a crash mid-save never corrupts the last good copy. A checksum catches damaged files.
- **Honest timing.** Latency is measured around matching only. Writing trades to disk happens afterward.

---

## Order types

| Type | Example | What it does |
|---|---|---|
| Limit | `NEW 1 BUY LIMIT 100 101.25` | Trades at 101.25 or better; any remainder waits in the book |
| Market | `NEW 2 SELL MARKET 50` | Trades immediately at the best available prices |
| IOC | `... TIF=IOC` | Fills what it can right now and cancels the rest |
| Fill-or-kill | `... TIF=FOK` | Fills completely or not at all |
| Stop | `... STOP=98.00` | Activates once the market trades at 98.00 |
| Iceberg | `... PEAK=100` | Shows only 100 at a time and hides the rest |
| Cancel | `CANCEL 1` | Removes an order |
| Modify | `MODIFY 1 101.50 80` | Changes price or quantity |

---

## Tests and results

**34 unit tests** cover matching priority, every order type, cancel and modify, snapshots, and a randomized test with 20,000 mixed operations. They also pass under memory and thread-safety checkers.

**Load test:** 1,000 orders from 50 concurrent TCP clients, over five runs:

| | Median | 99th percentile |
|---|---|---|
| Time from receiving an order to matching it | 12 to 32 µs | 160 to 310 µs |

**Crash recovery:** after force-killing the engine with `kill -9`, a restart restored every resting order and pending stop from the last snapshot.

---

## Project structure

```
include/        headers
src/
├── order_book.cpp        the book: price levels and fast lookup
├── matching_engine.cpp   matching and order types
├── exchange.cpp          matching and snapshot threads
├── snapshot.cpp          saving and loading the book
├── protocol.cpp          parsing incoming orders
├── tcp_server.cpp        network listener
└── main.cpp              startup and shutdown
tests/
├── unit_tests.cpp
└── load_test.py
```
