#include "exchange.h"

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <iostream>

#include "snapshot.h"

using Clock = std::chrono::steady_clock;

namespace {

double micros(Clock::duration d) {
    return std::chrono::duration<double, std::micro>(d).count();
}

LatencyStats summarize(std::vector<double> v) {
    LatencyStats s;
    s.samples = v.size();
    if (v.empty()) return s;
    std::sort(v.begin(), v.end());
    auto pct = [&](double p) {
        std::size_t i = static_cast<std::size_t>(p * (v.size() - 1) + 0.5);
        return v[std::min(i, v.size() - 1)];
    };
    s.p50 = pct(0.50);
    s.p90 = pct(0.90);
    s.p99 = pct(0.99);
    s.max = v.back();
    return s;
}

}  // namespace

Exchange::Exchange(ExchangeConfig cfg) : cfg_(std::move(cfg)) {}

Exchange::~Exchange() { stop(); }

bool Exchange::recover(std::string* message) {
    EngineState st;
    std::string err;
    if (!snapshot::read(cfg_.snapshotPath, st, &err)) {
        if (message) *message = err;
        return false;
    }
    std::lock_guard<std::mutex> lock(engineMu_);
    engine_.importState(st);
    if (message) {
        *message = "restored " + std::to_string(st.resting.size()) + " resting orders and " +
                   std::to_string(st.stops.size()) + " stop orders from " + cfg_.snapshotPath;
    }
    return true;
}

void Exchange::start() {
    tradeLog_ = std::fopen(cfg_.tradeLogPath.c_str(), "a");
    started_ = true;
    matcher_ = std::thread(&Exchange::matchLoop, this);
    snapshotter_ = std::thread(&Exchange::snapshotLoop, this);
}

void Exchange::submit(Command c) {
    c.received = Clock::now();
    queue_.push(std::move(c));
}

void Exchange::stop() {
    if (!started_) return;
    started_ = false;
    queue_.close();  // matcher finishes everything already queued, then exits
    if (matcher_.joinable()) matcher_.join();
    {
        std::lock_guard<std::mutex> lock(stopMu_);
        stopping_ = true;
    }
    stopCv_.notify_all();
    if (snapshotter_.joinable()) snapshotter_.join();
    takeSnapshot();  // final snapshot reflects every processed order
    if (tradeLog_) {
        std::fclose(tradeLog_);
        tradeLog_ = nullptr;
    }
}

void Exchange::matchLoop() {
    Command c;
    std::vector<double> localMatch, localQueue;
    while (queue_.pop(c)) {
        std::vector<Trade> trades;
        Result r{Status::Rejected, 0, {}};
        Clock::time_point t0, t1;
        {
            std::lock_guard<std::mutex> lock(engineMu_);
            t0 = Clock::now();
            switch (c.kind) {
                case Command::Kind::New: r = engine_.submit(c.order); break;
                case Command::Kind::Cancel:
                    r.status = engine_.cancel(c.id) ? Status::Cancelled : Status::Rejected;
                    break;
                case Command::Kind::Modify: r = engine_.modify(c.id, c.price, c.qty); break;
            }
            t1 = Clock::now();
            trades = engine_.takeTrades();
        }

        // Disk I/O and bookkeeping happen outside the lock and outside the timer.
        if (tradeLog_) {
            for (const Trade& t : trades) {
                std::fprintf(tradeLog_, "BUY=%" PRIu64 " SELL=%" PRIu64 " AGGRESSOR=%" PRIu64
                             " QTY=%lld PRICE=%s\n",
                             t.buyId, t.sellId, t.aggressorId, static_cast<long long>(t.qty),
                             formatPrice(t.price).c_str());
            }
        }
        if (r.status == Status::Rejected) rejected_++;
        processed_++;

        localMatch.push_back(micros(t1 - t0));
        localQueue.push_back(micros(t1 - c.received));
        if (localMatch.size() >= 256) {
            std::lock_guard<std::mutex> lock(statsMu_);
            matchUs_.insert(matchUs_.end(), localMatch.begin(), localMatch.end());
            queueUs_.insert(queueUs_.end(), localQueue.begin(), localQueue.end());
            localMatch.clear();
            localQueue.clear();
        }
    }
    std::lock_guard<std::mutex> lock(statsMu_);
    matchUs_.insert(matchUs_.end(), localMatch.begin(), localMatch.end());
    queueUs_.insert(queueUs_.end(), localQueue.begin(), localQueue.end());
    if (tradeLog_) std::fflush(tradeLog_);
}

void Exchange::snapshotLoop() {
    std::unique_lock<std::mutex> lock(stopMu_);
    while (!stopping_) {
        if (stopCv_.wait_for(lock, std::chrono::milliseconds(cfg_.snapshotIntervalMs),
                             [this] { return stopping_; }))
            break;
        lock.unlock();
        takeSnapshot();
        lock.lock();
    }
}

bool Exchange::takeSnapshot() {
    EngineState st = state();  // brief copy under the engine lock
    if (tradeLog_) std::fflush(tradeLog_);
    std::string err;
    if (!snapshot::write(cfg_.snapshotPath, st, &err)) {
        std::cerr << "[snapshot] " << err << "\n";
        return false;
    }
    snapshots_++;
    return true;
}

EngineState Exchange::state() const {
    std::lock_guard<std::mutex> lock(engineMu_);
    return engine_.exportState();
}

LatencyStats Exchange::matchingLatency() const {
    std::lock_guard<std::mutex> lock(statsMu_);
    return summarize(matchUs_);
}

LatencyStats Exchange::queueLatency() const {
    std::lock_guard<std::mutex> lock(statsMu_);
    return summarize(queueUs_);
}

void Exchange::printSummary() const {
    std::size_t resting, stops;
    Qty volume;
    std::uint64_t trades;
    double vwap;
    std::vector<OrderBook::LevelView> bids, asks;
    {
        std::lock_guard<std::mutex> lock(engineMu_);
        const OrderBook& b = engine_.book();
        resting = b.size();
        stops = engine_.pendingStops();
        volume = engine_.totalVolume();
        trades = engine_.tradeCount();
        vwap = engine_.vwapTicks() / kTicksPerUnit;
        bids = b.depth(Side::Buy, 5);
        asks = b.depth(Side::Sell, 5);
    }
    LatencyStats q = queueLatency();

    std::printf("\n=== BOOK (top 5) ===\n");
    for (auto it = asks.rbegin(); it != asks.rend(); ++it)
        std::printf("  ASK %10s  qty %-8lld orders %zu\n", formatPrice(it->price).c_str(),
                    static_cast<long long>(it->visibleQty), it->orders);
    std::printf("  ----------------------------------\n");
    for (const auto& l : bids)
        std::printf("  BID %10s  qty %-8lld orders %zu\n", formatPrice(l.price).c_str(),
                    static_cast<long long>(l.visibleQty), l.orders);

    std::printf("\n=== SESSION ===\n");
    std::printf("  commands processed : %llu (rejected %llu)\n",
                static_cast<unsigned long long>(processed_.load()),
                static_cast<unsigned long long>(rejected_.load()));
    std::printf("  trades             : %llu\n", static_cast<unsigned long long>(trades));
    std::printf("  volume             : %lld\n", static_cast<long long>(volume));
    std::printf("  VWAP               : %.4f\n", vwap);
    std::printf("  resting orders     : %zu, pending stops: %zu\n", resting, stops);
    std::printf("  snapshots written  : %llu\n", static_cast<unsigned long long>(snapshots_.load()));

    std::printf("\n=== LATENCY: receiving an order to matching it ===\n");
    std::printf("  median          : %.2f us\n", q.p50);
    std::printf("  99th percentile : %.2f us\n", q.p99);
}
