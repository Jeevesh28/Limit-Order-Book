#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>

#include "exchange.h"
#include "tcp_server.h"

namespace {

volatile std::sig_atomic_t gStop = 0;
void onSignal(int) { gStop = 1; }

void usage(const char* prog) {
    std::printf(
        "usage: %s [--port N] [--snapshot PATH] [--trades PATH] [--interval-ms N] [--fresh]\n"
        "  --port         TCP port to listen on (default 8080)\n"
        "  --snapshot     binary snapshot file (default book.snap)\n"
        "  --trades       append-only trade log (default trades.log)\n"
        "  --interval-ms  snapshot interval (default 3000)\n"
        "  --fresh        ignore any existing snapshot\n"
        "Stop with Ctrl+C: the queue is drained and a final snapshot is written.\n",
        prog);
}

}  // namespace

int main(int argc, char** argv) {
    ExchangeConfig cfg;
    int port = 8080;
    bool fresh = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> const char* {
            if (i + 1 >= argc) { usage(argv[0]); std::exit(2); }
            return argv[++i];
        };
        if (a == "--port") port = std::atoi(next());
        else if (a == "--snapshot") cfg.snapshotPath = next();
        else if (a == "--trades") cfg.tradeLogPath = next();
        else if (a == "--interval-ms") cfg.snapshotIntervalMs = std::atoi(next());
        else if (a == "--fresh") fresh = true;
        else { usage(argv[0]); return a == "--help" || a == "-h" ? 0 : 2; }
    }

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    std::signal(SIGPIPE, SIG_IGN);

    Exchange ex(cfg);
    if (!fresh) {
        std::string msg;
        if (ex.recover(&msg)) std::printf("[recovery] %s\n", msg.c_str());
        else std::printf("[recovery] starting with an empty book (%s)\n", msg.c_str());
    }
    ex.start();

    TcpServer server(ex);
    std::string err;
    if (!server.start(static_cast<std::uint16_t>(port), &err)) {
        std::fprintf(stderr, "[network] %s\n", err.c_str());
        ex.stop();
        return 1;
    }
    std::printf("[network] listening on port %d, snapshots every %d ms to %s\n", port,
                cfg.snapshotIntervalMs, cfg.snapshotPath.c_str());
    std::fflush(stdout);

    while (!gStop) std::this_thread::sleep_for(std::chrono::milliseconds(100));

    std::printf("\n[shutdown] stopping network, draining queue, writing final snapshot...\n");
    server.stop();
    ex.stop();
    std::printf("[network] connections accepted: %llu, unparseable lines: %llu\n",
                static_cast<unsigned long long>(server.connectionsAccepted()),
                static_cast<unsigned long long>(server.parseErrors()));
    ex.printSummary();
    return 0;
}
// Updated implementation
