#include "matching_engine.h"

#include <algorithm>
#include <iterator>

const char* toString(Status s) {
    switch (s) {
        case Status::Rested: return "RESTED";
        case Status::Filled: return "FILLED";
        case Status::PartialCancelled: return "PARTIAL_CANCELLED";
        case Status::Cancelled: return "CANCELLED";
        case Status::StopPending: return "STOP_PENDING";
        case Status::Modified: return "MODIFIED";
        case Status::Rejected: return "REJECTED";
    }
    return "?";
}

static Result reject(std::string why) { return Result{Status::Rejected, 0, std::move(why)}; }

bool MatchingEngine::idInUse(OrderId id) const {
    return book_.contains(id) || stopIndex_.count(id) != 0;
}

Result MatchingEngine::submit(Order o) {
    if (o.id == 0) return reject("order id must be non-zero");
    if (idInUse(o.id)) return reject("duplicate order id");
    if (o.remaining <= 0) return reject("quantity must be positive");
    if (o.type == OrderType::Limit && o.price <= 0) return reject("limit price must be positive");
    if (o.type == OrderType::Market && o.tif == TimeInForce::GTC) o.tif = TimeInForce::IOC;
    if (o.isIceberg()) {
        if (o.type != OrderType::Limit || o.tif != TimeInForce::GTC)
            return reject("iceberg must be a GTC limit order");
        if (o.peak > o.remaining) o.peak = o.remaining;
    }
    if (o.stopPrice < 0) return reject("stop price must be positive");

    o.seq = nextSeq_++;

    if (o.isStop()) {
        if (!stopTriggered(o)) {
            storeStop(o);
            return Result{Status::StopPending, 0, {}};
        }
        o.stopPrice = 0;  // already through the trigger: act like a normal order now
    }

    Result r = execute(o);
    runTriggeredStops();
    return r;
}

Result MatchingEngine::execute(Order o) {
    const Side opp = opposite(o.side);
    const bool anyPrice = o.type == OrderType::Market;

    if (o.tif == TimeInForce::FOK &&
        book_.reachableQty(opp, anyPrice, o.price, o.remaining) < o.remaining) {
        return Result{Status::Cancelled, 0, "FOK not fully fillable"};
    }

    const Qty original = o.remaining;
    match(o);
    const Qty filled = original - o.remaining;

    if (o.remaining == 0) return Result{Status::Filled, filled, {}};

    if (o.type == OrderType::Market || o.tif != TimeInForce::GTC) {
        return Result{filled ? Status::PartialCancelled : Status::Cancelled, filled, {}};
    }

    o.visible = o.isIceberg() ? std::min(o.peak, o.remaining) : o.remaining;
    book_.add(o);
    return Result{Status::Rested, filled, {}};
}

void MatchingEngine::match(Order& in) {
    const Side opp = opposite(in.side);
    while (in.remaining > 0 && !book_.empty(opp)) {
        const Price best = book_.bestPrice(opp);
        if (in.type == OrderType::Limit) {
            const bool crosses = in.side == Side::Buy ? in.price >= best : in.price <= best;
            if (!crosses) break;
        }

        Order& rest = book_.front(opp);
        const Qty q = std::min(in.remaining, rest.visible);

        const bool inIsBuy = in.side == Side::Buy;
        trades_.push_back(Trade{inIsBuy ? in.id : rest.id, inIsBuy ? rest.id : in.id,
                                in.id, best, q});
        ++tradeCount_;
        totalVolume_ += q;
        totalNotional_ += best * q;
        lastTradePrice_ = best;

        in.remaining -= q;
        rest.remaining -= q;
        rest.visible -= q;

        // `rest` is not touched after these calls, so it can never dangle.
        if (rest.remaining == 0) {
            book_.popFront(opp);
        } else if (rest.visible == 0) {
            rest.visible = std::min(rest.peak, rest.remaining);  // iceberg replenish
            book_.requeueFront(opp);                             // and lose priority
        }
    }
}

bool MatchingEngine::stopTriggered(const Order& o) const {
    if (lastTradePrice_ == 0) return false;
    return o.side == Side::Buy ? lastTradePrice_ >= o.stopPrice
                               : lastTradePrice_ <= o.stopPrice;
}

void MatchingEngine::storeStop(const Order& o) {
    StopBook& sb = o.side == Side::Buy ? buyStops_ : sellStops_;
    stopIndex_[o.id] = sb.emplace(o.stopPrice, o);
}

bool MatchingEngine::popTriggeredStop(Order& out) {
    // Candidates: lowest buy stop and highest sell stop. If both have
    // triggered, the one that arrived first runs first.
    StopBook::iterator buyIt = buyStops_.end(), sellIt = sellStops_.end();
    if (!buyStops_.empty() && lastTradePrice_ >= buyStops_.begin()->first)
        buyIt = buyStops_.begin();
    if (!sellStops_.empty() && lastTradePrice_ <= sellStops_.rbegin()->first)
        sellIt = std::prev(sellStops_.end());

    StopBook* from = nullptr;
    StopBook::iterator pick;
    if (buyIt != buyStops_.end() &&
        (sellIt == sellStops_.end() || buyIt->second.seq < sellIt->second.seq)) {
        from = &buyStops_;
        pick = buyIt;
    } else if (sellIt != sellStops_.end()) {
        from = &sellStops_;
        pick = sellIt;
    }
    if (!from) return false;

    out = pick->second;
    stopIndex_.erase(out.id);
    from->erase(pick);
    out.stopPrice = 0;
    return true;
}

void MatchingEngine::runTriggeredStops() {
    // Stops are only checked after the current order has finished matching.
    // Each triggered stop can move the last price and trigger more stops, so
    // this loops until nothing is left to trigger. Every pass removes one stop,
    // so it always ends.
    Order o;
    while (lastTradePrice_ != 0 && popTriggeredStop(o)) execute(o);
}

bool MatchingEngine::cancel(OrderId id) {
    if (book_.cancel(id)) return true;
    auto it = stopIndex_.find(id);
    if (it == stopIndex_.end()) return false;
    StopBook& sb = it->second->second.side == Side::Buy ? buyStops_ : sellStops_;
    sb.erase(it->second);
    stopIndex_.erase(it);
    return true;
}

Result MatchingEngine::modify(OrderId id, Price newPrice, Qty newQty) {
    if (newQty <= 0) return reject("quantity must be positive");
    if (newPrice <= 0) return reject("price must be positive");
    Order* cur = book_.find(id);
    if (!cur) return reject("order not found in book");

    if (newPrice == cur->price && newQty <= cur->remaining) {
        cur->remaining = newQty;
        cur->visible = std::min(cur->visible, newQty);
        return Result{Status::Modified, 0, {}};
    }

    Order replacement = *cur;
    book_.cancel(id);
    replacement.price = newPrice;
    replacement.remaining = newQty;
    replacement.seq = nextSeq_++;
    Result r = execute(replacement);  // a new price that crosses the spread trades now
    runTriggeredStops();
    return r;
}

std::vector<Trade> MatchingEngine::takeTrades() {
    std::vector<Trade> out;
    out.swap(trades_);
    return out;
}

EngineState MatchingEngine::exportState() const {
    EngineState s;
    s.nextSeq = nextSeq_;
    s.lastTradePrice = lastTradePrice_;
    s.totalVolume = totalVolume_;
    s.totalNotional = totalNotional_;
    s.tradeCount = tradeCount_;
    s.resting = book_.orders();
    for (const auto& kv : buyStops_) s.stops.push_back(kv.second);
    for (const auto& kv : sellStops_) s.stops.push_back(kv.second);
    std::sort(s.stops.begin(), s.stops.end(),
              [](const Order& a, const Order& b) { return a.seq < b.seq; });
    return s;
}

void MatchingEngine::importState(const EngineState& s) {
    *this = MatchingEngine{};
    nextSeq_ = s.nextSeq;
    lastTradePrice_ = s.lastTradePrice;
    totalVolume_ = s.totalVolume;
    totalNotional_ = s.totalNotional;
    tradeCount_ = s.tradeCount;
    for (const Order& o : s.resting) book_.add(o);  // priority order in, priority order kept
    for (const Order& o : s.stops) storeStop(o);
}
// Final features
