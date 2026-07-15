#pragma once

#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "order_book.h"

enum class Status {
    Rested,           // accepted; some or all quantity is now resting in the book
    Filled,           // fully executed
    PartialCancelled, // IOC or market order: filled what it could, rest cancelled
    Cancelled,        // nothing executed (FOK not fillable, IOC/market with no liquidity)
    StopPending,      // stop order stored until its trigger price trades
    Modified,         // in-place modify that kept time priority
    Rejected,
};

const char* toString(Status s);

struct Result {
    Status status;
    Qty filled = 0;
    std::string reason;  // set when rejected
};

// Everything needed to rebuild the engine after a crash.
struct EngineState {
    std::uint64_t nextSeq = 1;
    Price lastTradePrice = 0;
    Qty totalVolume = 0;
    std::int64_t totalNotional = 0;  // sum of price_ticks * qty, for VWAP
    std::uint64_t tradeCount = 0;
    std::vector<Order> resting;  // in priority order
    std::vector<Order> stops;    // in arrival order
};

// Single-threaded matching core. It has no locks and no I/O, so it can be
// unit tested directly. The Exchange class owns the threads around it.
class MatchingEngine {
public:
    Result submit(Order o);
    bool cancel(OrderId id);
    // Same price and smaller-or-equal quantity keeps time priority. Anything else
    // is cancel/replace: the order goes to the back of the queue and can match.
    Result modify(OrderId id, Price newPrice, Qty newQty);

    // Trades produced since the last call. The caller logs them outside the
    // timed matching path.
    std::vector<Trade> takeTrades();

    const OrderBook& book() const { return book_; }
    std::size_t pendingStops() const { return stopIndex_.size(); }
    Price lastTradePrice() const { return lastTradePrice_; }
    Qty totalVolume() const { return totalVolume_; }
    std::uint64_t tradeCount() const { return tradeCount_; }
    double vwapTicks() const {
        return totalVolume_ ? static_cast<double>(totalNotional_) / static_cast<double>(totalVolume_) : 0.0;
    }

    EngineState exportState() const;
    void importState(const EngineState& s);

private:
    using StopBook = std::multimap<Price, Order>;  // equal keys keep insertion order

    bool idInUse(OrderId id) const;
    Result execute(Order o);  // FOK check, match, then rest or cancel remainder
    void match(Order& incoming);
    void runTriggeredStops();  // iterative, never recursive
    bool popTriggeredStop(Order& out);
    void storeStop(const Order& o);
    bool stopTriggered(const Order& o) const;

    OrderBook book_;
    StopBook buyStops_;   // trigger when last trade >= stopPrice
    StopBook sellStops_;  // trigger when last trade <= stopPrice
    std::unordered_map<OrderId, StopBook::iterator> stopIndex_;

    std::vector<Trade> trades_;
    std::uint64_t nextSeq_ = 1;
    Price lastTradePrice_ = 0;
    Qty totalVolume_ = 0;
    std::int64_t totalNotional_ = 0;
    std::uint64_t tradeCount_ = 0;
};
