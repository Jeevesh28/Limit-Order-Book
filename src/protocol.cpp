#include "protocol.h"

#include <cstdlib>
#include <sstream>
#include <vector>

namespace {

bool parseU64(const std::string& s, std::uint64_t& v) {
    if (s.empty() || s[0] == '-') return false;
    char* end = nullptr;
    v = std::strtoull(s.c_str(), &end, 10);
    return end && *end == '\0';
}

bool parseQty(const std::string& s, Qty& v) {
    std::uint64_t u;
    if (!parseU64(s, u) || u == 0) return false;
    v = static_cast<Qty>(u);
    return true;
}

bool parsePrice(const std::string& s, Price& v) {
    char* end = nullptr;
    double d = std::strtod(s.c_str(), &end);
    if (s.empty() || !end || *end != '\0' || !(d > 0)) return false;
    v = toTicks(d);
    return v > 0;
}

}  // namespace

bool parseCommand(const std::string& line, Command& out, std::string& err) {
    std::istringstream ss(line);
    std::vector<std::string> t;
    for (std::string w; ss >> w;) t.push_back(w);
    if (t.empty()) return err = "empty line", false;

    out = Command{};
    if (t[0] == "CANCEL") {
        if (t.size() != 2 || !parseU64(t[1], out.id)) return err = "usage: CANCEL <id>", false;
        out.kind = Command::Kind::Cancel;
        return true;
    }
    if (t[0] == "MODIFY") {
        if (t.size() != 4 || !parseU64(t[1], out.id) || !parsePrice(t[2], out.price) ||
            !parseQty(t[3], out.qty))
            return err = "usage: MODIFY <id> <price> <qty>", false;
        out.kind = Command::Kind::Modify;
        return true;
    }
    if (t[0] != "NEW") return err = "unknown command " + t[0], false;

    out.kind = Command::Kind::New;
    Order& o = out.order;
    if (t.size() < 5) return err = "usage: NEW <id> <BUY|SELL> <LIMIT|MARKET> <qty> [price] [opts]", false;
    if (!parseU64(t[1], o.id)) return err = "bad id", false;

    if (t[2] == "BUY") o.side = Side::Buy;
    else if (t[2] == "SELL") o.side = Side::Sell;
    else return err = "side must be BUY or SELL", false;

    if (t[3] == "LIMIT") o.type = OrderType::Limit;
    else if (t[3] == "MARKET") o.type = OrderType::Market;
    else return err = "type must be LIMIT or MARKET", false;

    if (!parseQty(t[4], o.remaining)) return err = "bad quantity", false;
    o.visible = o.remaining;

    std::size_t i = 5;
    if (o.type == OrderType::Limit) {
        if (t.size() < 6 || !parsePrice(t[5], o.price)) return err = "limit order needs a price", false;
        i = 6;
    }
    for (; i < t.size(); ++i) {
        const std::string& kv = t[i];
        if (kv == "TIF=GTC") o.tif = TimeInForce::GTC;
        else if (kv == "TIF=IOC") o.tif = TimeInForce::IOC;
        else if (kv == "TIF=FOK") o.tif = TimeInForce::FOK;
        else if (kv.rfind("STOP=", 0) == 0) {
            if (!parsePrice(kv.substr(5), o.stopPrice)) return err = "bad stop price", false;
        } else if (kv.rfind("PEAK=", 0) == 0) {
            if (!parseQty(kv.substr(5), o.peak)) return err = "bad peak", false;
        } else {
            return err = "unknown option " + kv, false;
        }
    }
    return true;
}
