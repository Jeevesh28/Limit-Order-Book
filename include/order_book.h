#pragma once

#include <list>
#include <map>
#include <unordered_map>
#include <utility>
#include <vector>

#include "order.h"

// Two sides of sorted price levels. Each level is a FIFO list, which gives
// time priority. The index maps an order ID to the exact level and list node,
// so cancel and in-place modify never search the book.
class OrderBook {
public:
    using Level = std::list<Order>;
    using Levels = std::map<Price, Level>;  // ascending; best bid is the last level

    // Rests an order at the back of its price level. Returns false on duplicate ID.
    bool add(const Order& o);

    // O(1) amortized: index lookup, list erase, and level erase by iterator.
    bool cancel(OrderId id);

    Order* find(OrderId id);
    const Order* find(OrderId id) const;
    bool contains(OrderId id) const { return index_.count(id) != 0; }

    bool empty(Side s) const { return levels(s).empty(); }
    Price bestPrice(Side s) const;
    Order& front(Side s);   // first order in time at the best price
    void popFront(Side s);  // removes front(s) from the book and the index

    // Moves front(s) to the back of its own level. Used when an iceberg
    // replenishes its display quantity and loses time priority.
    void requeueFront(Side s);

    // Total open quantity on side s that an order with this limit could reach,
    // stopping early once `needed` is reached. Walks levels, never copies.
    Qty reachableQty(Side s, bool anyPrice, Price limit, Qty needed) const;

    // All resting orders in priority order (best level first, FIFO inside a level).
    std::vector<Order> orders() const;

    // Top n levels as (price, total visible quantity, order count).
    struct LevelView { Price price; Qty visibleQty; std::size_t orders; };
    std::vector<LevelView> depth(Side s, std::size_t n) const;

    std::size_t size() const { return index_.size(); }

private:
    struct Locator {
        Side side;
        Levels::iterator level;
        Level::iterator node;
    };

    Levels& levels(Side s) { return s == Side::Buy ? bids_ : asks_; }
    const Levels& levels(Side s) const { return s == Side::Buy ? bids_ : asks_; }
    Levels::iterator bestLevel(Side s);

    Levels bids_;
    Levels asks_;
    std::unordered_map<OrderId, Locator> index_;
};
