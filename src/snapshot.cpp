#include "snapshot.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

#include <unistd.h>

namespace snapshot {
namespace {

constexpr char kMagic[8] = {'L', 'O', 'B', 'S', 'N', 'A', 'P', '\0'};
constexpr std::uint32_t kVersion = 1;

class Writer {
public:
    template <typename T>
    void put(T v) {
        // Serialize integers byte by byte in little-endian order.
        using U = std::make_unsigned_t<T>;
        U u = static_cast<U>(v);
        for (std::size_t i = 0; i < sizeof(T); ++i) buf.push_back(static_cast<char>((u >> (8 * i)) & 0xFF));
    }
    void raw(const char* p, std::size_t n) { buf.insert(buf.end(), p, p + n); }
    std::vector<char> buf;
};

class Reader {
public:
    Reader(const std::vector<char>& b, std::size_t end) : buf(b), limit(end) {}
    template <typename T>
    bool get(T& v) {
        if (pos + sizeof(T) > limit) return false;
        using U = std::make_unsigned_t<T>;
        U u = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i)
            u |= static_cast<U>(static_cast<unsigned char>(buf[pos + i])) << (8 * i);
        v = static_cast<T>(u);
        pos += sizeof(T);
        return true;
    }
    bool raw(char* p, std::size_t n) {
        if (pos + n > limit) return false;
        std::memcpy(p, buf.data() + pos, n);
        pos += n;
        return true;
    }
    bool done() const { return pos == limit; }

private:
    const std::vector<char>& buf;
    std::size_t limit;
    std::size_t pos = 0;
};

std::uint64_t fnv1a(const char* p, std::size_t n) {
    std::uint64_t h = 1469598103934665603ULL;
    for (std::size_t i = 0; i < n; ++i) {
        h ^= static_cast<unsigned char>(p[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

void putOrder(Writer& w, const Order& o) {
    w.put<std::uint64_t>(o.id);
    w.put<std::uint8_t>(static_cast<std::uint8_t>(o.side));
    w.put<std::uint8_t>(static_cast<std::uint8_t>(o.type));
    w.put<std::uint8_t>(static_cast<std::uint8_t>(o.tif));
    w.put<std::int64_t>(o.price);
    w.put<std::int64_t>(o.remaining);
    w.put<std::int64_t>(o.visible);
    w.put<std::int64_t>(o.peak);
    w.put<std::int64_t>(o.stopPrice);
    w.put<std::uint64_t>(o.seq);
}

bool getOrder(Reader& r, Order& o) {
    std::uint8_t side, type, tif;
    bool ok = r.get(o.id) && r.get(side) && r.get(type) && r.get(tif) && r.get(o.price) &&
              r.get(o.remaining) && r.get(o.visible) && r.get(o.peak) && r.get(o.stopPrice) &&
              r.get(o.seq);
    if (!ok || side > 1 || type > 1 || tif > 2) return false;
    o.side = static_cast<Side>(side);
    o.type = static_cast<OrderType>(type);
    o.tif = static_cast<TimeInForce>(tif);
    return true;
}

void setErr(std::string* err, const std::string& msg) {
    if (err) *err = msg;
}

}  // namespace

bool write(const std::string& path, const EngineState& s, std::string* err) {
    Writer w;
    w.raw(kMagic, sizeof(kMagic));
    w.put<std::uint32_t>(kVersion);
    w.put<std::uint64_t>(s.nextSeq);
    w.put<std::int64_t>(s.lastTradePrice);
    w.put<std::int64_t>(s.totalVolume);
    w.put<std::int64_t>(s.totalNotional);
    w.put<std::uint64_t>(s.tradeCount);
    w.put<std::uint64_t>(s.resting.size());
    for (const Order& o : s.resting) putOrder(w, o);
    w.put<std::uint64_t>(s.stops.size());
    for (const Order& o : s.stops) putOrder(w, o);
    w.put<std::uint64_t>(fnv1a(w.buf.data(), w.buf.size()));

    const std::string tmp = path + ".tmp";
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return setErr(err, "cannot open " + tmp), false;
    bool ok = std::fwrite(w.buf.data(), 1, w.buf.size(), f) == w.buf.size();
    ok = ok && std::fflush(f) == 0;
    ok = ok && ::fsync(fileno(f)) == 0;
    ok = (std::fclose(f) == 0) && ok;
    if (!ok) return setErr(err, "write failed for " + tmp), false;

    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);  // atomic replace
    if (ec) return setErr(err, "rename failed: " + ec.message()), false;
    return true;
}

bool read(const std::string& path, EngineState& s, std::string* err) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return setErr(err, "no snapshot at " + path), false;
    std::vector<char> buf;
    char chunk[65536];
    std::size_t n;
    while ((n = std::fread(chunk, 1, sizeof(chunk), f)) > 0) buf.insert(buf.end(), chunk, chunk + n);
    std::fclose(f);

    if (buf.size() < sizeof(kMagic) + 8) return setErr(err, "snapshot too short"), false;
    const std::size_t body = buf.size() - 8;
    {
        // Read checksum from the last 8 bytes.
        std::vector<char> last(buf.end() - 8, buf.end());
        Reader cr(last, 8);
        std::uint64_t stored = 0;
        cr.get(stored);
        if (stored != fnv1a(buf.data(), body)) return setErr(err, "snapshot checksum mismatch"), false;
    }

    Reader r(buf, body);
    char magic[8];
    std::uint32_t version = 0;
    if (!r.raw(magic, 8) || std::memcmp(magic, kMagic, 8) != 0)
        return setErr(err, "bad snapshot magic"), false;
    if (!r.get(version) || version != kVersion) return setErr(err, "unsupported snapshot version"), false;

    EngineState out;
    std::uint64_t count = 0;
    if (!(r.get(out.nextSeq) && r.get(out.lastTradePrice) && r.get(out.totalVolume) &&
          r.get(out.totalNotional) && r.get(out.tradeCount) && r.get(count)))
        return setErr(err, "truncated snapshot header"), false;
    for (std::uint64_t i = 0; i < count; ++i) {
        Order o;
        if (!getOrder(r, o)) return setErr(err, "corrupt resting order"), false;
        out.resting.push_back(o);
    }
    if (!r.get(count)) return setErr(err, "truncated stop section"), false;
    for (std::uint64_t i = 0; i < count; ++i) {
        Order o;
        if (!getOrder(r, o)) return setErr(err, "corrupt stop order"), false;
        out.stops.push_back(o);
    }
    if (!r.done()) return setErr(err, "trailing bytes in snapshot"), false;
    s = std::move(out);
    return true;
}

}  // namespace snapshot
