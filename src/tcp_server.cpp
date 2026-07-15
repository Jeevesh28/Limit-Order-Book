#include "tcp_server.h"

#include <cstring>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>

using sock_t = int;
static constexpr sock_t kBadSock = -1;

static bool setNonBlocking(sock_t s) {
    int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
}
static bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK; }

namespace {
constexpr std::size_t kMaxLine = 1024;
constexpr int kPollTimeoutMs = 50;  // how quickly stop() is noticed
}  // namespace

bool TcpServer::start(std::uint16_t port, std::string* err) {
    sock_t s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s == kBadSock) {
        if (err) *err = "socket() failed";
        return false;
    }

    int yes = 1;
    ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(s);
        if (err) *err = "bind() failed on port " + std::to_string(port) + " (already in use?)";
        return false;
    }
    if (::listen(s, SOMAXCONN) != 0 || !setNonBlocking(s)) {
        ::close(s);
        if (err) *err = "listen() failed";
        return false;
    }
    listenFd_ = static_cast<std::intptr_t>(s);
    running_ = true;
    thread_ = std::thread(&TcpServer::run, this);
    return true;
}

void TcpServer::stop() {
    if (!running_.exchange(false)) return;
    if (thread_.joinable()) thread_.join();
}

void TcpServer::run() {
    const sock_t listener = static_cast<sock_t>(listenFd_);
    std::unordered_map<sock_t, std::string> buffers;  // partial line per client
    std::vector<pollfd> fds;
    char chunk[4096];

    auto drop = [&](sock_t c) {
        ::close(c);
        buffers.erase(c);
    };

    while (running_) {
        fds.clear();
        fds.push_back(pollfd{listener, POLLIN, 0});
        for (const auto& kv : buffers) fds.push_back(pollfd{kv.first, POLLIN, 0});

        int ready = ::poll(fds.data(), fds.size(), kPollTimeoutMs);
        if (ready <= 0) continue;

        if (fds[0].revents & POLLIN) {
            for (;;) {  // accept everything that is waiting
                sock_t c = ::accept(listener, nullptr, nullptr);
                if (c == kBadSock) break;
                setNonBlocking(c);
                int one = 1;
                ::setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
                buffers.emplace(c, std::string{});
                accepted_++;
            }
        }

        for (std::size_t i = 1; i < fds.size(); ++i) {
            if (!fds[i].revents) continue;
            const sock_t c = fds[i].fd;
            auto it = buffers.find(c);
            if (it == buffers.end()) continue;
            std::string& buf = it->second;

            bool closed = false;
            for (;;) {
                auto n = ::recv(c, chunk, sizeof(chunk), 0);
                if (n > 0) {
                    buf.append(chunk, static_cast<std::size_t>(n));
                    continue;
                }
                if (n < 0 && wouldBlock()) break;
                closed = true;  // orderly close (0) or real error
                break;
            }

            // Hand every complete line to the matching thread.
            std::size_t start = 0, nl;
            while ((nl = buf.find('\n', start)) != std::string::npos) {
                std::string line = buf.substr(start, nl - start);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                start = nl + 1;
                if (line.empty()) continue;
                Command cmd;
                std::string err;
                if (parseCommand(line, cmd, err)) ex_.submit(std::move(cmd));
                else parseErrors_++;
            }
            buf.erase(0, start);
            if (buf.size() > kMaxLine) {  // garbage with no newline: protect memory
                parseErrors_++;
                closed = true;
            }
            if (closed) drop(c);
        }
    }

    for (auto& kv : buffers) ::close(kv.first);
    ::close(listener);
}
