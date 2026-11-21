// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors

#include "transport/net.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace adb::net {

namespace {

#ifdef _WIN32
using NativeSocket = SOCKET;
constexpr std::intptr_t kInvalid = static_cast<std::intptr_t>(INVALID_SOCKET);

void ensure_winsock() noexcept {
    static std::once_flag once;
    std::call_once(once, [] {
        WSADATA data;
        static_cast<void>(WSAStartup(MAKEWORD(2, 2), &data));
    });
}

int last_error() noexcept {
    switch (WSAGetLastError()) {
    case WSAEWOULDBLOCK:
        return EWOULDBLOCK;
    case WSAETIMEDOUT:
        return ETIMEDOUT;
    case WSAECONNRESET:
    case WSAECONNABORTED:
    case WSAENETRESET:
        return ECONNRESET;
    case WSAECONNREFUSED:
        return ECONNREFUSED;
    case WSAEINTR:
        return EINTR;
    case WSAEINPROGRESS:
        return EINPROGRESS;
    default:
        return static_cast<int>(WSAGetLastError());
    }
}

void close_native(std::intptr_t handle) noexcept { closesocket(static_cast<NativeSocket>(handle)); }
bool set_nonblocking(std::intptr_t handle) noexcept {
    u_long mode = 1;
    return ioctlsocket(static_cast<NativeSocket>(handle), FIONBIO, &mode) == 0;
}
int poll_fds(WSAPOLLFD* fds, std::size_t count, int timeout_ms) noexcept {
    return WSAPoll(fds, static_cast<ULONG>(count), timeout_ms);
}
using PollFd = WSAPOLLFD;
#else
using NativeSocket = int;
constexpr std::intptr_t kInvalid = -1;

void ensure_winsock() noexcept {}
int last_error() noexcept { return errno; }
void close_native(std::intptr_t handle) noexcept { ::close(static_cast<NativeSocket>(handle)); }
bool set_nonblocking(std::intptr_t handle) noexcept {
    const int flags = fcntl(static_cast<NativeSocket>(handle), F_GETFL, 0);
    return flags >= 0 && fcntl(static_cast<NativeSocket>(handle), F_SETFL, flags | O_NONBLOCK) == 0;
}
int poll_fds(pollfd* fds, std::size_t count, int timeout_ms) noexcept {
    return ::poll(fds, static_cast<nfds_t>(count), timeout_ms);
}
using PollFd = pollfd;
#endif

bool would_block(int error) noexcept { return error == EWOULDBLOCK || error == EAGAIN; }

std::uint32_t remaining_ms(std::chrono::steady_clock::time_point deadline) noexcept {
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
        return 0U;
    }
    const auto left =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count() + 1;
    return static_cast<std::uint32_t>(std::min<long long>(left, 0x7FFFFFFF));
}

/* Waits for one event on one socket. Returns 1 ready, 0 timeout, -1 error. */
int wait_one(std::intptr_t handle, bool for_write, std::uint32_t timeout_ms) noexcept {
    PollFd fd{};
    fd.fd = static_cast<NativeSocket>(handle);
    fd.events = static_cast<short>(for_write ? POLLOUT : POLLIN);
    for (;;) {
        const int count = poll_fds(&fd, 1U, static_cast<int>(timeout_ms));
        if (count < 0 && last_error() == EINTR) {
            continue;
        }
        return count;
    }
}

} // namespace

Socket::~Socket() noexcept { close(); }

Socket::Socket(Socket&& other) noexcept : handle_(other.handle_) { other.handle_ = kInvalid; }

Socket& Socket::operator=(Socket&& other) noexcept {
    if (this != &other) {
        close();
        handle_ = other.handle_;
        other.handle_ = kInvalid;
    }
    return *this;
}

Socket Socket::adopt(const std::intptr_t handle) noexcept {
    Socket socket;
    socket.handle_ = handle;
    return socket;
}

bool Socket::valid() const noexcept { return handle_ != kInvalid; }

void Socket::close() noexcept {
    if (handle_ != kInvalid) {
        close_native(handle_);
        handle_ = kInvalid;
    }
}

int Socket::connect(const std::string& host, const std::uint16_t port,
                    const std::chrono::steady_clock::time_point deadline) noexcept {
    close();
    ensure_winsock();
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* list = nullptr;
    const std::string service = std::to_string(port);
    if (getaddrinfo(host.c_str(), service.c_str(), &hints, &list) != 0 || list == nullptr) {
        return EHOSTUNREACH;
    }
    int result = ECONNREFUSED;
    for (const addrinfo* candidate = list; candidate != nullptr; candidate = candidate->ai_next) {
        const NativeSocket native =
            ::socket(candidate->ai_family, candidate->ai_socktype, candidate->ai_protocol);
        if (native == static_cast<NativeSocket>(kInvalid)) {
            result = last_error();
            continue;
        }
        const std::intptr_t handle = static_cast<std::intptr_t>(native);
        if (!set_nonblocking(handle)) {
            result = last_error();
            close_native(handle);
            continue;
        }
        const int enabled = 1;
        static_cast<void>(::setsockopt(native, IPPROTO_TCP, TCP_NODELAY,
                                       reinterpret_cast<const char*>(&enabled), sizeof(enabled)));
#ifdef SO_NOSIGPIPE
        static_cast<void>(::setsockopt(native, SOL_SOCKET, SO_NOSIGPIPE,
                                       reinterpret_cast<const char*>(&enabled), sizeof(enabled)));
#endif
        const int connected =
            ::connect(native, candidate->ai_addr, static_cast<socklen_t>(candidate->ai_addrlen));
        int error = connected == 0 ? 0 : last_error();
        if (connected != 0 && (error == EINPROGRESS || would_block(error) || error == EINTR)) {
            const int ready = wait_one(handle, true, remaining_ms(deadline));
            if (ready == 0) {
                error = ETIMEDOUT;
            } else if (ready < 0) {
                error = last_error();
            } else {
                int status = 0;
#ifdef _WIN32
                int length = static_cast<int>(sizeof(status));
#else
                socklen_t length = sizeof(status);
#endif
                if (::getsockopt(native, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&status),
                                 &length) != 0) {
                    error = last_error();
                } else {
                    error = status;
                }
            }
        }
        if (error == 0) {
            handle_ = handle;
            freeaddrinfo(list);
            return 0;
        }
        result = error;
        close_native(handle);
        if (error == ETIMEDOUT) {
            break;
        }
    }
    freeaddrinfo(list);
    return result;
}

int Socket::send_all(const std::uint8_t* data, std::size_t length,
                     const std::chrono::steady_clock::time_point deadline,
                     std::size_t* sent_total) noexcept {
    *sent_total = 0U;
    if (!valid()) {
        return EPIPE;
    }
#ifdef MSG_NOSIGNAL
    constexpr int kFlags = MSG_NOSIGNAL;
#else
    constexpr int kFlags = 0;
#endif
    while (length > 0U) {
        const auto sent =
            ::send(static_cast<NativeSocket>(handle_), reinterpret_cast<const char*>(data),
#ifdef _WIN32
                   static_cast<int>(std::min<std::size_t>(length, 1U << 20)),
#else
                   length,
#endif
                   kFlags);
        if (sent > 0) {
            data += static_cast<std::size_t>(sent);
            length -= static_cast<std::size_t>(sent);
            *sent_total += static_cast<std::size_t>(sent);
            continue;
        }
        const int error = sent == 0 ? EPIPE : last_error();
        if (error == EINTR) {
            continue;
        }
        if (!would_block(error)) {
            return error == ECONNRESET ? EPIPE : error;
        }
        const std::uint32_t left = remaining_ms(deadline);
        if (left == 0U) {
            return ETIMEDOUT;
        }
        const int ready = wait_one(handle_, true, left);
        if (ready == 0) {
            return ETIMEDOUT;
        }
        if (ready < 0) {
            return last_error();
        }
    }
    return 0;
}

int Socket::receive_some(std::uint8_t* buffer, const std::size_t capacity, std::size_t* received,
                         const std::uint32_t timeout_ms) noexcept {
    *received = 0U;
    if (!valid()) {
        return ECONNRESET;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        const auto got = ::recv(static_cast<NativeSocket>(handle_), reinterpret_cast<char*>(buffer),
#ifdef _WIN32
                                static_cast<int>(std::min<std::size_t>(capacity, 1U << 20)),
#else
                                capacity,
#endif
                                0);
        if (got > 0) {
            *received = static_cast<std::size_t>(got);
            return 0;
        }
        if (got == 0) {
            return ECONNRESET;
        }
        const int error = last_error();
        if (error == EINTR) {
            continue;
        }
        if (!would_block(error)) {
            return ECONNRESET;
        }
        const int ready = wait_one(handle_, false, remaining_ms(deadline));
        if (ready == 0) {
            return ETIMEDOUT;
        }
        if (ready < 0) {
            return ECONNRESET;
        }
    }
}

int Socket::receive_exact(std::uint8_t* buffer, std::size_t length,
                          const std::chrono::steady_clock::time_point deadline) noexcept {
    while (length > 0U) {
        const std::uint32_t left = remaining_ms(deadline);
        if (left == 0U) {
            return ETIMEDOUT;
        }
        std::size_t received = 0U;
        const int result = receive_some(buffer, length, &received, left);
        if (result != 0) {
            return result;
        }
        buffer += received;
        length -= received;
    }
    return 0;
}

bool make_wake_pair(Socket* reader, Socket* writer) noexcept {
    ensure_winsock();
    const NativeSocket listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == static_cast<NativeSocket>(kInvalid)) {
        return false;
    }
    const auto fail = [&]() noexcept {
        close_native(static_cast<std::intptr_t>(listener));
        return false;
    };
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    if (::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
        ::listen(listener, 1) != 0) {
        return fail();
    }
#ifdef _WIN32
    int length = static_cast<int>(sizeof(address));
#else
    socklen_t length = sizeof(address);
#endif
    if (::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
        return fail();
    }
    const NativeSocket client = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (client == static_cast<NativeSocket>(kInvalid)) {
        return fail();
    }
    if (::connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        close_native(static_cast<std::intptr_t>(client));
        return fail();
    }
    const NativeSocket accepted = ::accept(listener, nullptr, nullptr);
    close_native(static_cast<std::intptr_t>(listener));
    if (accepted == static_cast<NativeSocket>(kInvalid)) {
        close_native(static_cast<std::intptr_t>(client));
        return false;
    }
    if (!set_nonblocking(static_cast<std::intptr_t>(client)) ||
        !set_nonblocking(static_cast<std::intptr_t>(accepted))) {
        close_native(static_cast<std::intptr_t>(client));
        close_native(static_cast<std::intptr_t>(accepted));
        return false;
    }
    *reader = Socket::adopt(static_cast<std::intptr_t>(accepted));
    *writer = Socket::adopt(static_cast<std::intptr_t>(client));
    return true;
}

int wait_readable(const Socket* const* sockets, bool* ready, const std::size_t count,
                  const std::uint32_t timeout_ms) noexcept {
    std::vector<PollFd> fds;
    try {
        fds.resize(count);
    } catch (...) {
        return -1;
    }
    for (std::size_t i = 0U; i < count; ++i) {
        fds[i] = PollFd{};
        fds[i].fd = static_cast<NativeSocket>(sockets[i]->native());
        fds[i].events = POLLIN;
    }
    int result = 0;
    for (;;) {
        result = poll_fds(fds.data(), count, static_cast<int>(timeout_ms));
        if (result < 0 && last_error() == EINTR) {
            continue;
        }
        break;
    }
    if (result < 0) {
        return -1;
    }
    int ready_count = 0;
    for (std::size_t i = 0U; i < count; ++i) {
        ready[i] = (fds[i].revents & (POLLIN | POLLHUP | POLLERR)) != 0;
        ready_count += ready[i] ? 1 : 0;
    }
    return ready_count;
}

} // namespace adb::net
