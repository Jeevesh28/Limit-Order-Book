#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

// Prices are stored as integer ticks, never as floating point map keys.
// 1 tick = 0.01, so 101.25 is stored as 10125.
using OrderId = std::uint64_t;
using Price = std::int64_t;
using Qty = std::int64_t;

constexpr Price kTicksPerUnit = 100;

enum class Side : std::uint8_t { Buy = 0, Sell = 1 };
enum class OrderType : std::uint8_t { Limit = 0, Market = 1 };
enum class TimeInForce : std::uint8_t { GTC = 0, IOC = 1, FOK = 2 };

inline Side opposite(Side s) { return s == Side::Buy ? Side::Sell : Side::Buy; }

inline Price toTicks(double p) { return static_cast<Price>(std::llround(p * kTicksPerUnit)); }

inline std::string formatPrice(Price ticks) {
    char buf[32];
    const char* sign = ticks < 0 ? "-" : "";
    Price a = ticks < 0 ? -ticks : ticks;
    std::snprintf(buf, sizeof(buf), "%s%lld.%02lld", sign,
                  static_cast<long long>(a / kTicksPerUnit),
                  static_cast<long long>(a % kTicksPerUnit));
    return buf;
}
