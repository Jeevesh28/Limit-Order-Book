#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "concurrent_queue.h"
#include "matching_engine.h"
#include "protocol.h"

struct ExchangeConfig {
    std::string snapshotPath = "book.snap";
    std::string tradeLogPath = "trades.log";
    int snapshotIntervalMs = 3000;
};

struct LatencyStats {
    std::size_t samples = 0;
    double p50 = 0, p90 = 0, p99 = 0, max = 0;  // microseconds
};

// Owns the matching thread and the snapshot thread around a MatchingEngine.
//
//   network thread --push--> ConcurrentQueue --pop--> matching thread
//                                                         |
//                               snapshot thread <--copy under lock--+
class Exchange {
public:
    explicit Exchange(ExchangeConfig cfg);
    ~Exchange();

    // Loads the last snapshot if one exists. Call before start().
    bool recover(std::string* message);
    void start();
    void submit(Command c);  // thread-safe; called from the network thread
    void stop();             // drains the queue, then writes a final snapshot

    LatencyStats matchingLatency() const;  // time inside the engine per command
    LatencyStats queueLatency() const;     // receive -> processed, includes queue wait
    std::uint64_t processed() const { return processed_.load(); }
    std::uint64_t rejected() const { return rejected_.load(); }
    std::uint64_t snapshotsWritten() const { return snapshots_.load(); }

    // Copy of current engine state, taken under the lock.
    EngineState state() const;
    void printSummary() const;

private:
    void matchLoop();
    void snapshotLoop();
    bool takeSnapshot();

    ExchangeConfig cfg_;
    MatchingEngine engine_;
    mutable std::mutex engineMu_;
    ConcurrentQueue<Command> queue_;
    std::thread matcher_, snapshotter_;

    std::mutex stopMu_;
    std::condition_variable stopCv_;
    bool stopping_ = false;
    bool started_ = false;

    std::FILE* tradeLog_ = nullptr;
    mutable std::mutex statsMu_;
    std::vector<double> matchUs_, queueUs_;
    std::atomic<std::uint64_t> processed_{0}, rejected_{0}, snapshots_{0};
};
