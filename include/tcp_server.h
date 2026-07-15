#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

#include "exchange.h"

// One listener thread multiplexes every client socket with poll(), splits the
// byte stream into lines (handling partial reads), parses each command and
// pushes it onto the exchange queue. It never touches the order book, so slow
// or bursty clients cannot block matching.
class TcpServer {
public:
    explicit TcpServer(Exchange& ex) : ex_(ex) {}
    ~TcpServer() { stop(); }

    bool start(std::uint16_t port, std::string* err);
    void stop();

    std::uint64_t connectionsAccepted() const { return accepted_.load(); }
    std::uint64_t parseErrors() const { return parseErrors_.load(); }

private:
    void run();

    Exchange& ex_;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::intptr_t listenFd_ = -1;
    std::atomic<std::uint64_t> accepted_{0}, parseErrors_{0};
};
