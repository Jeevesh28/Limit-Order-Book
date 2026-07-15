#pragma once

#include "types.h"

struct Order {
    OrderId id = 0;
    Side side = Side::Buy;
    OrderType type = OrderType::Limit;
    TimeInForce tif = TimeInForce::GTC;
    Price price = 0;      // limit price in ticks (unused for market orders)
    Qty remaining = 0;    // total open quantity, including hidden iceberg quantity
    Qty visible = 0;      // quantity currently displayed and matchable at this queue position
    Qty peak = 0;         // iceberg display size; 0 means not an iceberg
    Price stopPrice = 0;  // trigger price in ticks; 0 means not a stop order
    std::uint64_t seq = 0;  // arrival sequence, assigned by the engine

    bool isIceberg() const { return peak > 0; }
    bool isStop() const { return stopPrice > 0; }
};

struct Trade {
    OrderId buyId;
    OrderId sellId;
    OrderId aggressorId;
    Price price;
    Qty qty;
};
