#pragma once

#include <chrono>
#include <string>

#include "order.h"

// Newline-delimited text protocol, one command per line:
//
//   NEW <id> <BUY|SELL> <LIMIT|MARKET> <qty> [price] [TIF=GTC|IOC|FOK] [STOP=<price>] [PEAK=<qty>]
//   CANCEL <id>
//   MODIFY <id> <price> <qty>
//
// Examples:
//   NEW 1 BUY LIMIT 100 101.25
//   NEW 2 SELL MARKET 50
//   NEW 3 BUY LIMIT 500 99.50 TIF=FOK
//   NEW 4 SELL MARKET 100 STOP=98.00          (stop-market)
//   NEW 5 BUY LIMIT 100 102.00 STOP=101.50    (stop-limit)
//   NEW 6 SELL LIMIT 1000 103.00 PEAK=100     (iceberg, shows 100 at a time)

struct Command {
    enum class Kind { New, Cancel, Modify } kind = Kind::New;
    Order order;           // for New
    OrderId id = 0;        // for Cancel / Modify
    Price price = 0;       // for Modify
    Qty qty = 0;           // for Modify
    std::chrono::steady_clock::time_point received{};
};

bool parseCommand(const std::string& line, Command& out, std::string& err);
