#include "order_book.h"

#include <algorithm>
#include <iterator>

bool OrderBook::add(const Order& o) {
    if (index_.count(o.id)) return false;
    Levels& side = levels(o.side);
    auto level = side.try_emplace(o.price).first;
    level->second.push_back(o);
    index_.emplace(o.id, Locator{o.side, level, std::prev(level->second.end())});
    return true;
}

bool OrderBook::cancel(OrderId id) {
    auto it = index_.find(id);
    if (it == index_.end()) return false;
    Locator loc = it->second;
    index_.erase(it);
    loc.level->second.erase(loc.node);
    if (loc.level->second.empty()) levels(loc.side).erase(loc.level);
    return true;
}

Order* OrderBook::find(OrderId id) {
    auto it = index_.find(id);
    return it == index_.end() ? nullptr : &*it->second.node;
}

const Order* OrderBook::find(OrderId id) const {
    auto it = index_.find(id);
    return it == index_.end() ? nullptr : &*it->second.node;
}

OrderBook::Levels::iterator OrderBook::bestLevel(Side s) {
    return s == Side::Buy ? std::prev(bids_.end()) : asks_.begin();
}

Price OrderBook::bestPrice(Side s) const {
    return s == Side::Buy ? bids_.rbegin()->first : asks_.begin()->first;
}

Order& OrderBook::front(Side s) { return bestLevel(s)->second.front(); }

void OrderBook::popFront(Side s) {
    auto level = bestLevel(s);
    index_.erase(level->second.front().id);
    level->second.pop_front();
    if (level->second.empty()) levels(s).erase(level);
}

void OrderBook::requeueFront(Side s) {
    Level& q = bestLevel(s)->second;
    // splice keeps the node (and therefore the index iterator) valid.
    q.splice(q.end(), q, q.begin());
}

Qty OrderBook::reachableQty(Side s, bool anyPrice, Price limit, Qty needed) const {
    Qty total = 0;
    auto visit = [&](const Levels::value_type& lvl) {
        for (const Order& o : lvl.second) {
            total += o.remaining;
            if (total >= needed) return true;
        }
        return false;
    };
    if (s == Side::Sell) {  // asks, cheapest first; buyer can pay up to limit
        for (auto it = asks_.begin(); it != asks_.end(); ++it) {
            if (!anyPrice && it->first > limit) break;
            if (visit(*it)) break;
        }
    } else {  // bids, highest first; seller accepts down to limit
        for (auto it = bids_.rbegin(); it != bids_.rend(); ++it) {
            if (!anyPrice && it->first < limit) break;
            if (visit(*it)) break;
        }
    }
    return total;
}

std::vector<Order> OrderBook::orders() const {
    std::vector<Order> out;
    out.reserve(index_.size());
    for (auto it = bids_.rbegin(); it != bids_.rend(); ++it)
        out.insert(out.end(), it->second.begin(), it->second.end());
    for (const auto& lvl : asks_)
        out.insert(out.end(), lvl.second.begin(), lvl.second.end());
    return out;
}

std::vector<OrderBook::LevelView> OrderBook::depth(Side s, std::size_t n) const {
    std::vector<LevelView> out;
    auto emit = [&](const Levels::value_type& lvl) {
        Qty q = 0;
        for (const Order& o : lvl.second) q += o.visible;
        out.push_back({lvl.first, q, lvl.second.size()});
    };
    if (s == Side::Buy) {
        for (auto it = bids_.rbegin(); it != bids_.rend() && out.size() < n; ++it) emit(*it);
    } else {
        for (auto it = asks_.begin(); it != asks_.end() && out.size() < n; ++it) emit(*it);
    }
    return out;
}
