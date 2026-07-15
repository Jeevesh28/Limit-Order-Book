// Self-contained tests: no framework needed. Build with `make test`.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "exchange.h"
#include "matching_engine.h"
#include "protocol.h"
#include "snapshot.h"

static int gFailures = 0;
static int gChecks = 0;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        ++gChecks;                                                                  \
        if (!(cond)) {                                                              \
            ++gFailures;                                                            \
            std::printf("    FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);         \
        }                                                                           \
    } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))

static std::vector<std::pair<const char*, std::function<void()>>>& registry() {
    static std::vector<std::pair<const char*, std::function<void()>>> r;
    return r;
}
struct Reg {
    Reg(const char* n, std::function<void()> f) { registry().push_back({n, std::move(f)}); }
};
#define TEST(name)                         \
    static void name();                    \
    static Reg reg_##name(#name, name);    \
    static void name()

// ---------- helpers ----------
static Order limit(OrderId id, Side s, Qty q, double px, TimeInForce tif = TimeInForce::GTC) {
    Order o;
    o.id = id; o.side = s; o.type = OrderType::Limit; o.tif = tif;
    o.price = toTicks(px); o.remaining = q; o.visible = q;
    return o;
}
static Order market(OrderId id, Side s, Qty q, TimeInForce tif = TimeInForce::IOC) {
    Order o;
    o.id = id; o.side = s; o.type = OrderType::Market; o.tif = tif;
    o.remaining = q; o.visible = q;
    return o;
}
static Order iceberg(OrderId id, Side s, Qty q, double px, Qty peak) {
    Order o = limit(id, s, q, px);
    o.peak = peak;
    return o;
}
static Order stopOrder(Order o, double stopPx) {
    o.stopPrice = toTicks(stopPx);
    return o;
}
static const Side B = Side::Buy;
static const Side S = Side::Sell;

static void checkBookInvariants(const MatchingEngine& e) {
    const OrderBook& b = e.book();
    if (!b.empty(B) && !b.empty(S)) CHECK(b.bestPrice(B) < b.bestPrice(S));  // never crossed
    for (const Order& o : b.orders()) {
        CHECK(o.remaining > 0);
        CHECK(o.visible > 0);
        CHECK(o.visible <= o.remaining);
        if (o.isIceberg()) CHECK(o.visible <= o.peak);
        else CHECK(o.visible == o.remaining);
    }
    CHECK_EQ(b.orders().size(), b.size());
}

// ---------- price-time priority ----------
TEST(price_time_priority_same_level) {
    MatchingEngine e;
    e.submit(limit(1, S, 10, 100));
    e.submit(limit(2, S, 10, 100));
    Result r = e.submit(limit(3, B, 15, 100));
    CHECK(r.status == Status::Filled);
    auto t = e.takeTrades();
    CHECK_EQ(t.size(), 2u);
    CHECK_EQ(t[0].sellId, 1u); CHECK_EQ(t[0].qty, 10);
    CHECK_EQ(t[1].sellId, 2u); CHECK_EQ(t[1].qty, 5);
    CHECK_EQ(e.book().find(2) == nullptr, false);
}

TEST(better_price_beats_earlier_time) {
    MatchingEngine e;
    e.submit(limit(1, S, 10, 101));
    e.submit(limit(2, S, 10, 100));
    e.submit(limit(3, B, 10, 101));
    auto t = e.takeTrades();
    CHECK_EQ(t.size(), 1u);
    CHECK_EQ(t[0].sellId, 2u);
    CHECK_EQ(t[0].price, toTicks(100));  // trades at the resting order's price
}

TEST(non_crossing_limit_rests) {
    MatchingEngine e;
    e.submit(limit(1, S, 10, 101));
    Result r = e.submit(limit(2, B, 10, 100));
    CHECK(r.status == Status::Rested);
    CHECK_EQ(e.book().bestPrice(B), toTicks(100));
    CHECK_EQ(e.book().bestPrice(S), toTicks(101));
    CHECK(e.takeTrades().empty());
}

TEST(sell_aggressor_walks_bids_high_to_low) {
    MatchingEngine e;
    e.submit(limit(1, B, 5, 99));
    e.submit(limit(2, B, 5, 101));
    e.submit(limit(3, B, 5, 100));
    e.submit(limit(4, S, 12, 99.5));
    auto t = e.takeTrades();
    CHECK_EQ(t.size(), 2u);
    CHECK_EQ(t[0].buyId, 2u);
    CHECK_EQ(t[1].buyId, 3u);
    CHECK_EQ(e.book().bestPrice(S), toTicks(99.5));  // 2 left over rests
    CHECK_EQ(e.book().find(4)->remaining, 2);
}

// ---------- cancel and modify ----------
TEST(cancel_from_middle_of_level) {
    MatchingEngine e;
    e.submit(limit(1, S, 10, 100));
    e.submit(limit(2, S, 10, 100));
    e.submit(limit(3, S, 10, 100));
    CHECK(e.cancel(2));
    CHECK(!e.cancel(2));
    CHECK(!e.cancel(999));
    e.submit(limit(4, B, 20, 100));
    auto t = e.takeTrades();
    CHECK_EQ(t.size(), 2u);
    CHECK_EQ(t[0].sellId, 1u);
    CHECK_EQ(t[1].sellId, 3u);
    CHECK(e.book().empty(S));
}

TEST(cancel_last_order_removes_level) {
    MatchingEngine e;
    e.submit(limit(1, B, 10, 100));
    e.submit(limit(2, B, 10, 99));
    CHECK(e.cancel(1));
    CHECK_EQ(e.book().bestPrice(B), toTicks(99));
}

TEST(modify_reduce_keeps_priority) {
    MatchingEngine e;
    e.submit(limit(1, S, 10, 100));
    e.submit(limit(2, S, 10, 100));
    Result r = e.modify(1, toTicks(100), 4);
    CHECK(r.status == Status::Modified);
    e.submit(limit(3, B, 4, 100));
    auto t = e.takeTrades();
    CHECK_EQ(t.size(), 1u);
    CHECK_EQ(t[0].sellId, 1u);  // still first in line
}

TEST(modify_increase_loses_priority) {
    MatchingEngine e;
    e.submit(limit(1, S, 10, 100));
    e.submit(limit(2, S, 10, 100));
    e.modify(1, toTicks(100), 20);
    e.submit(limit(3, B, 10, 100));
    auto t = e.takeTrades();
    CHECK_EQ(t[0].sellId, 2u);
}

TEST(modify_across_spread_executes_and_book_stays_uncrossed) {
    MatchingEngine e;
    e.submit(limit(1, S, 10, 101));
    e.submit(limit(2, B, 10, 99));
    Result r = e.modify(2, toTicks(102), 10);
    CHECK(r.status == Status::Filled);
    auto t = e.takeTrades();
    CHECK_EQ(t.size(), 1u);
    CHECK_EQ(t[0].price, toTicks(101));
    checkBookInvariants(e);
    CHECK(e.book().empty(B));
    CHECK(e.book().empty(S));
}

TEST(modify_unknown_rejected) {
    MatchingEngine e;
    CHECK(e.modify(5, toTicks(100), 10).status == Status::Rejected);
}

// ---------- market / IOC / FOK ----------
TEST(market_order_sweeps_and_never_rests) {
    MatchingEngine e;
    e.submit(limit(1, S, 5, 100));
    e.submit(limit(2, S, 5, 105));
    Result r = e.submit(market(3, B, 20));
    CHECK(r.status == Status::PartialCancelled);
    CHECK_EQ(r.filled, 10);
    CHECK(!e.book().contains(3));
    CHECK(e.book().empty(S));
    CHECK(e.book().empty(B));
}

TEST(market_order_into_empty_book_cancelled) {
    MatchingEngine e;
    Result r = e.submit(market(1, S, 10));
    CHECK(r.status == Status::Cancelled);
    CHECK(e.book().empty(S));
}

TEST(ioc_fills_what_it_can) {
    MatchingEngine e;
    e.submit(limit(1, S, 6, 100));
    e.submit(limit(2, S, 6, 102));
    Result r = e.submit(limit(3, B, 10, 101, TimeInForce::IOC));
    CHECK(r.status == Status::PartialCancelled);
    CHECK_EQ(r.filled, 6);
    CHECK(!e.book().contains(3));
    CHECK(e.book().contains(2));
}

TEST(fok_rejects_without_touching_book) {
    MatchingEngine e;
    e.submit(limit(1, S, 6, 100));
    e.submit(limit(2, S, 6, 102));
    Result r = e.submit(limit(3, B, 10, 101, TimeInForce::FOK));  // only 6 reachable at <=101
    CHECK(r.status == Status::Cancelled);
    CHECK(e.takeTrades().empty());
    CHECK_EQ(e.book().find(1)->remaining, 6);
}

TEST(fok_fills_across_levels) {
    MatchingEngine e;
    e.submit(limit(1, S, 6, 100));
    e.submit(limit(2, S, 6, 102));
    Result r = e.submit(limit(3, B, 10, 102, TimeInForce::FOK));
    CHECK(r.status == Status::Filled);
    CHECK_EQ(e.book().find(2)->remaining, 2);
}

TEST(fok_market) {
    MatchingEngine e;
    e.submit(limit(1, B, 5, 100));
    CHECK(e.submit(market(2, S, 6, TimeInForce::FOK)).status == Status::Cancelled);
    CHECK(e.submit(market(3, S, 5, TimeInForce::FOK)).status == Status::Filled);
}

// ---------- stop orders ----------
TEST(stop_waits_then_triggers_as_market) {
    MatchingEngine e;
    e.submit(limit(1, S, 10, 100));
    e.submit(limit(2, S, 10, 105));
    Result r = e.submit(stopOrder(market(10, B, 5), 100));
    CHECK(r.status == Status::StopPending);  // no trade has printed yet
    CHECK_EQ(e.pendingStops(), 1u);

    e.submit(limit(3, B, 4, 100));  // prints at 100, triggers the buy stop
    auto t = e.takeTrades();
    CHECK_EQ(t.size(), 2u);
    CHECK_EQ(t[0].buyId, 3u);
    CHECK_EQ(t[1].buyId, 10u);
    CHECK_EQ(t[1].qty, 5);
    CHECK_EQ(e.pendingStops(), 0u);
}

TEST(sell_stop_limit_triggers_and_rests) {
    MatchingEngine e;
    e.submit(limit(1, B, 5, 95));
    e.submit(stopOrder(limit(10, S, 8, 96), 95));  // stop-limit: sell at 96 once 95 trades
    e.submit(limit(2, S, 5, 95));                   // prints 95
    CHECK_EQ(e.pendingStops(), 0u);
    CHECK(e.book().contains(10));
    CHECK_EQ(e.book().bestPrice(S), toTicks(96));
}

TEST(stop_already_through_trigger_executes_immediately) {
    MatchingEngine e;
    e.submit(limit(1, S, 5, 100));
    e.submit(limit(2, B, 5, 100));  // last trade 100
    e.submit(limit(3, S, 5, 101));
    Result r = e.submit(stopOrder(market(10, B, 5), 99));
    CHECK(r.status == Status::Filled);
}

TEST(stop_cascade_runs_iteratively) {
    MatchingEngine e;
    // Ladder of asks. Each stop's fill moves the price up and triggers the next.
    for (int i = 0; i < 50; ++i) e.submit(limit(100 + i, S, 1, 100 + i));
    for (int i = 0; i < 49; ++i) e.submit(stopOrder(market(1000 + i, B, 1), 100 + i));
    e.submit(limit(1, B, 1, 100));  // first print at 100 starts the cascade
    CHECK_EQ(e.pendingStops(), 0u);
    CHECK(e.book().empty(S));
    CHECK_EQ(e.lastTradePrice(), toTicks(149));
}

TEST(stop_triggered_mid_sweep_does_not_corrupt_book) {
    // A trade triggers a stop that competes for the same resting liquidity
    // the incoming order is consuming. Both must fill correctly and the book
    // must stay consistent.
    MatchingEngine e;
    e.submit(limit(1, S, 5, 100));
    e.submit(limit(2, S, 5, 100));
    e.submit(limit(3, S, 5, 101));
    e.submit(stopOrder(market(50, B, 8), 100));
    e.submit(limit(4, B, 7, 100));
    auto t = e.takeTrades();
    Qty boughtBy4 = 0, boughtBy50 = 0;
    for (auto& x : t) (x.buyId == 4 ? boughtBy4 : boughtBy50) += x.qty;
    CHECK_EQ(boughtBy4, 7);
    CHECK_EQ(boughtBy50, 8);
    CHECK(e.book().empty(S));
    checkBookInvariants(e);
}

TEST(cancel_pending_stop) {
    MatchingEngine e;
    e.submit(stopOrder(market(10, S, 5), 90));
    CHECK(e.cancel(10));
    CHECK_EQ(e.pendingStops(), 0u);
}

// ---------- iceberg ----------
TEST(iceberg_shows_only_peak) {
    MatchingEngine e;
    e.submit(iceberg(1, S, 100, 100, 10));
    auto d = e.book().depth(S, 1);
    CHECK_EQ(d[0].visibleQty, 10);
    CHECK_EQ(e.book().find(1)->remaining, 100);
}

TEST(iceberg_replenish_loses_priority) {
    MatchingEngine e;
    e.submit(iceberg(1, S, 30, 100, 10));
    e.submit(limit(2, S, 10, 100));
    e.submit(limit(3, B, 15, 100));
    auto t = e.takeTrades();
    CHECK_EQ(t.size(), 2u);
    CHECK_EQ(t[0].sellId, 1u); CHECK_EQ(t[0].qty, 10);  // visible slice
    CHECK_EQ(t[1].sellId, 2u); CHECK_EQ(t[1].qty, 5);   // then the plain order, not the refill
    const Order* ice = e.book().find(1);
    CHECK_EQ(ice->remaining, 20);
    CHECK_EQ(ice->visible, 10);
}

TEST(iceberg_large_aggressor_takes_all_slices) {
    MatchingEngine e;
    e.submit(iceberg(1, S, 35, 100, 10));
    Result r = e.submit(limit(2, B, 35, 100));
    CHECK(r.status == Status::Filled);
    CHECK_EQ(e.takeTrades().size(), 4u);  // 10 + 10 + 10 + 5
    CHECK(e.book().empty(S));
}

TEST(fok_counts_hidden_iceberg_quantity) {
    MatchingEngine e;
    e.submit(iceberg(1, S, 50, 100, 10));
    CHECK(e.submit(limit(2, B, 40, 100, TimeInForce::FOK)).status == Status::Filled);
}

TEST(iceberg_requires_gtc_limit) {
    MatchingEngine e;
    Order o = iceberg(1, S, 50, 100, 10);
    o.tif = TimeInForce::IOC;
    CHECK(e.submit(o).status == Status::Rejected);
}

// ---------- validation ----------
TEST(duplicate_ids_rejected) {
    MatchingEngine e;
    CHECK(e.submit(limit(1, B, 10, 100)).status == Status::Rested);
    CHECK(e.submit(limit(1, S, 10, 200)).status == Status::Rejected);
    e.submit(stopOrder(market(2, S, 5), 90));
    CHECK(e.submit(limit(2, B, 1, 1)).status == Status::Rejected);
}

TEST(bad_inputs_rejected) {
    MatchingEngine e;
    CHECK(e.submit(limit(1, B, 0, 100)).status == Status::Rejected);
    CHECK(e.submit(limit(2, B, 10, 0)).status == Status::Rejected);
    CHECK(e.submit(limit(0, B, 10, 100)).status == Status::Rejected);
}

// ---------- randomized invariants ----------
TEST(random_flow_preserves_invariants_and_conserves_quantity) {
    MatchingEngine e;
    std::mt19937_64 rng(42);
    std::uniform_int_distribution<int> px(95, 105), qty(1, 50), kind(0, 99);
    std::vector<OrderId> live;
    Qty submittedBuy = 0, submittedSell = 0;
    for (OrderId id = 1; id <= 20000; ++id) {
        int k = kind(rng);
        Side s = (rng() & 1) ? B : S;
        Order o;
        if (k < 55) o = limit(id, s, qty(rng), px(rng));
        else if (k < 65) o = market(id, s, qty(rng));
        else if (k < 72) o = limit(id, s, qty(rng), px(rng), TimeInForce::IOC);
        else if (k < 78) o = limit(id, s, qty(rng), px(rng), TimeInForce::FOK);
        else if (k < 84) o = iceberg(id, s, qty(rng) * 4, px(rng), 5);
        else if (k < 90) o = stopOrder(market(id, s, qty(rng)), px(rng));
        else if (k < 96 && !live.empty()) {
            e.cancel(live[rng() % live.size()]);
            continue;
        } else if (!live.empty()) {
            e.modify(live[rng() % live.size()], toTicks(px(rng)), qty(rng));
            continue;
        } else continue;
        (s == B ? submittedBuy : submittedSell) += o.remaining;
        e.submit(o);
        live.push_back(id);
        if (id % 500 == 0) checkBookInvariants(e);
    }
    checkBookInvariants(e);
    Qty traded = 0;
    for (auto& t : e.takeTrades()) {
        CHECK(t.qty > 0);
        traded += t.qty;
    }
    CHECK_EQ(traded, e.totalVolume());
    CHECK(e.totalVolume() > 0);
}

// ---------- snapshots ----------
TEST(snapshot_round_trip_preserves_priority_and_stops) {
    const std::string path = "test_snapshot.bin";
    MatchingEngine a;
    a.submit(limit(1, S, 10, 100));
    a.submit(limit(2, S, 10, 100));
    a.submit(iceberg(3, B, 50, 99, 5));
    a.submit(limit(4, B, 3, 99));
    a.submit(limit(5, B, 1, 100));  // trades, sets last price and stats
    a.submit(stopOrder(market(6, S, 5), 95));
    a.takeTrades();

    CHECK(snapshot::write(path, a.exportState()));
    EngineState st;
    CHECK(snapshot::read(path, st));
    MatchingEngine b;
    b.importState(st);

    CHECK_EQ(b.book().size(), a.book().size());
    CHECK_EQ(b.pendingStops(), 1u);
    CHECK_EQ(b.lastTradePrice(), a.lastTradePrice());
    CHECK_EQ(b.totalVolume(), a.totalVolume());
    CHECK_EQ(b.book().find(3)->remaining, 50);
    CHECK_EQ(b.book().find(3)->visible, 5);

    // Same future behavior: id 1 is still ahead of id 2.
    b.submit(limit(7, B, 9, 100));
    auto t = b.takeTrades();
    CHECK_EQ(t[0].sellId, 1u);
    // New orders after recovery get fresh sequence numbers, not reused ones.
    CHECK(b.exportState().nextSeq > st.nextSeq);
    std::remove(path.c_str());
}

TEST(snapshot_detects_corruption_and_truncation) {
    const std::string path = "test_corrupt.bin";
    MatchingEngine a;
    a.submit(limit(1, S, 10, 100));
    CHECK(snapshot::write(path, a.exportState()));

    std::string bytes;
    {
        std::ifstream in(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), {});
    }
    std::string flipped = bytes;
    flipped[20] ^= 0x01;
    std::ofstream(path, std::ios::binary) << flipped;
    EngineState st;
    std::string err;
    CHECK(!snapshot::read(path, st, &err));

    std::ofstream(path, std::ios::binary | std::ios::trunc) << bytes.substr(0, bytes.size() / 2);
    CHECK(!snapshot::read(path, st, &err));

    CHECK(!snapshot::read("does_not_exist.bin", st, &err));
    std::remove(path.c_str());
}

// ---------- protocol ----------
TEST(protocol_parsing) {
    Command c;
    std::string err;
    CHECK(parseCommand("NEW 7 SELL LIMIT 1000 103.25 PEAK=100", c, err));
    CHECK(c.kind == Command::Kind::New);
    CHECK_EQ(c.order.id, 7u);
    CHECK(c.order.side == S);
    CHECK_EQ(c.order.price, 10325);
    CHECK_EQ(c.order.peak, 100);

    CHECK(parseCommand("NEW 8 BUY MARKET 50 STOP=101.5", c, err));
    CHECK(c.order.type == OrderType::Market);
    CHECK_EQ(c.order.stopPrice, 10150);

    CHECK(parseCommand("NEW 9 BUY LIMIT 5 99 TIF=FOK", c, err));
    CHECK(c.order.tif == TimeInForce::FOK);

    CHECK(parseCommand("CANCEL 9", c, err));
    CHECK(c.kind == Command::Kind::Cancel);
    CHECK(parseCommand("MODIFY 9 100.5 20", c, err));
    CHECK_EQ(c.price, 10050);

    CHECK(!parseCommand("NEW 1 BUY LIMIT 10", c, err));        // missing price
    CHECK(!parseCommand("NEW 1 BUY LIMIT -10 100", c, err));   // negative qty
    CHECK(!parseCommand("NEW x BUY LIMIT 10 100", c, err));    // bad id
    CHECK(!parseCommand("NEW 1 HOLD LIMIT 10 100", c, err));   // bad side
    CHECK(!parseCommand("NEW 1 BUY LIMIT 10 100 FOO=1", c, err));
    CHECK(!parseCommand("DELETE 1", c, err));
}

// ---------- threaded exchange ----------
TEST(exchange_drains_queue_and_writes_final_snapshot) {
    ExchangeConfig cfg;
    cfg.snapshotPath = "test_exchange.snap";
    cfg.tradeLogPath = "test_exchange_trades.log";
    cfg.snapshotIntervalMs = 20;
    std::remove(cfg.snapshotPath.c_str());
    {
        Exchange ex(cfg);
        ex.start();
        for (OrderId id = 1; id <= 2000; ++id) {
            Command c;
            c.kind = Command::Kind::New;
            c.order = limit(id, id % 2 ? B : S, 10, 90 + static_cast<double>(id % 21));
            ex.submit(c);
        }
        ex.stop();
        CHECK_EQ(ex.processed(), 2000u);
        CHECK(ex.snapshotsWritten() >= 1u);
        EngineState live = ex.state();

        EngineState disk;
        CHECK(snapshot::read(cfg.snapshotPath, disk));
        CHECK_EQ(disk.resting.size(), live.resting.size());
        CHECK_EQ(disk.totalVolume, live.totalVolume);

        // Crash-recovery path: a fresh exchange picks up exactly where we stopped.
        Exchange restored(cfg);
        std::string msg;
        CHECK(restored.recover(&msg));
        CHECK_EQ(restored.state().resting.size(), live.resting.size());
    }
    std::remove(cfg.snapshotPath.c_str());
    std::remove(cfg.tradeLogPath.c_str());
}

int main() {
    for (auto& [name, fn] : registry()) {
        int before = gFailures;
        fn();
        std::printf("%s %s\n", gFailures == before ? "[ OK ]" : "[FAIL]", name);
    }
    std::printf("\n%zu tests, %d checks, %d failures\n", registry().size(), gChecks, gFailures);
    return gFailures == 0 ? 0 : 1;
}
