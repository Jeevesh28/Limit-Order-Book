#!/usr/bin/env python3
"""TCP load generator for the matching engine.

Sends a realistic mix of order types from many concurrent client connections.
Every order ID is unique. Start the engine first, e.g. `./build/engine --fresh`,
then run this, then stop the engine with Ctrl+C to see latency percentiles.

  python3 tests/load_test.py --orders 1000 --clients 50
"""
import argparse
import random
import socket
import threading
import time


def make_orders(n, seed):
    rng = random.Random(seed)
    lines = []
    live = []
    mid = 100.00
    for oid in range(1, n + 1):
        side = rng.choice(["BUY", "SELL"])
        px = round(mid + rng.uniform(-1.0, 1.0), 2)
        qty = rng.randint(1, 100)
        k = rng.random()
        if k < 0.55:
            line = f"NEW {oid} {side} LIMIT {qty} {px:.2f}"
            live.append(oid)
        elif k < 0.63:
            line = f"NEW {oid} {side} MARKET {qty}"
        elif k < 0.70:
            line = f"NEW {oid} {side} LIMIT {qty} {px:.2f} TIF=IOC"
        elif k < 0.75:
            line = f"NEW {oid} {side} LIMIT {qty} {px:.2f} TIF=FOK"
        elif k < 0.80:
            line = f"NEW {oid} {side} LIMIT {qty * 5} {px:.2f} PEAK={max(1, qty // 2)}"
            live.append(oid)
        elif k < 0.85:
            stop = round(mid + (0.5 if side == "BUY" else -0.5), 2)
            line = f"NEW {oid} {side} MARKET {qty} STOP={stop:.2f}"
        elif k < 0.93 and live:
            line = f"CANCEL {live.pop(rng.randrange(len(live)))}"
        elif live:
            target = live[rng.randrange(len(live))]
            line = f"MODIFY {target} {px:.2f} {qty}"
        else:
            line = f"NEW {oid} {side} LIMIT {qty} {px:.2f}"
            live.append(oid)
        lines.append(line + "\n")
    return lines


def client(host, port, lines, pace_s, one_per_conn, errors):
    try:
        if one_per_conn:
            for line in lines:
                with socket.create_connection((host, port)) as s:
                    s.sendall(line.encode())
                if pace_s:
                    time.sleep(pace_s)
            return
        with socket.create_connection((host, port)) as s:
            s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            for line in lines:
                s.sendall(line.encode())
                if pace_s:
                    time.sleep(pace_s)
    except OSError as e:
        errors.append(str(e))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--orders", type=int, default=1000)
    ap.add_argument("--clients", type=int, default=50)
    ap.add_argument("--pace-ms", type=float, default=0.0,
                    help="sleep between sends per client (0 = as fast as possible)")
    ap.add_argument("--one-per-connection", action="store_true",
                    help="open a new TCP connection for every order")
    ap.add_argument("--seed", type=int, default=7)
    args = ap.parse_args()

    lines = make_orders(args.orders, args.seed)
    shards = [lines[i::args.clients] for i in range(args.clients)]
    errors = []
    threads = [
        threading.Thread(target=client,
                         args=(args.host, args.port, shard, args.pace_ms / 1000,
                               args.one_per_connection, errors))
        for shard in shards if shard
    ]
    t0 = time.perf_counter()
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    dt = time.perf_counter() - t0

    print(f"sent {len(lines)} commands over {len(threads)} client connections "
          f"in {dt:.3f}s ({len(lines) / dt:,.0f} msg/s)")
    if errors:
        print(f"{len(errors)} client errors, first: {errors[0]}")
    print("Stop the engine (Ctrl+C) to print matching latency percentiles.")


if __name__ == "__main__":
    main()
