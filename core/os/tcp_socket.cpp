// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <core/os/tcp_socket.hpp>

#include <cstring>
#include <string>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace
{
#if defined(_WIN32)
    using native_socket = SOCKET;
    constexpr native_socket k_no_socket = INVALID_SOCKET;

    // Winsock is started once for the process, on first use, and left running until exit.
    bool start_sockets()
    {
        static const bool started = []
        {
            WSADATA data{};
            return WSAStartup(MAKEWORD(2, 2), &data) == 0;
        }();
        return started;
    }

    void close_native(native_socket socket)
    {
        closesocket(socket);
    }

    std::string last_error()
    {
        return "socket error " + std::to_string(WSAGetLastError());
    }

    int poll_native(native_socket socket, short events, int timeout_ms)
    {
        WSAPOLLFD entry{};
        entry.fd = socket;
        entry.events = events;
        const int ready = WSAPoll(&entry, 1, timeout_ms);
        return ready > 0 ? entry.revents : (ready == 0 ? 0 : -1);
    }

    constexpr int k_send_flags = 0;
#else
    using native_socket = int;
    constexpr native_socket k_no_socket = -1;

    bool start_sockets()
    {
        return true;
    }

    void close_native(native_socket socket)
    {
        ::close(socket);
    }

    std::string last_error()
    {
        return std::strerror(errno);
    }

    int poll_native(native_socket socket, short events, int timeout_ms)
    {
        pollfd entry{};
        entry.fd = socket;
        entry.events = events;
        int ready = 0;
        do
        {
            ready = ::poll(&entry, 1, timeout_ms);
        } while (ready < 0 && errno == EINTR);
        return ready > 0 ? entry.revents : (ready == 0 ? 0 : -1);
    }

    // A peer that went away must not raise SIGPIPE in the engine.
#if defined(MSG_NOSIGNAL)
    constexpr int k_send_flags = MSG_NOSIGNAL;
#else
    constexpr int k_send_flags = 0;
#endif
#endif

    native_socket to_native(std::intptr_t socket)
    {
        return static_cast<native_socket>(socket);
    }

    std::intptr_t from_native(native_socket socket)
    {
        return socket == k_no_socket ? -1 : static_cast<std::intptr_t>(socket);
    }

    void set_error(std::string* error, std::string message)
    {
        if (error != nullptr)
        {
            *error = std::move(message);
        }
    }

    // Small protocol messages go out at once rather than waiting to be coalesced.
    void disable_coalescing(native_socket socket)
    {
        int on = 1;
        setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
#if defined(__APPLE__)
        setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
    }
} // namespace

namespace core::os
{
    tcp_connection::~tcp_connection()
    {
        close();
    }

    tcp_connection::tcp_connection(tcp_connection&& other) noexcept : m_socket{std::exchange(other.m_socket, k_invalid)}
    {
    }

    tcp_connection& tcp_connection::operator=(tcp_connection&& other) noexcept
    {
        if (this != &other)
        {
            close();
            m_socket = std::exchange(other.m_socket, k_invalid);
        }
        return *this;
    }

    bool tcp_connection::send(std::string_view bytes)
    {
        while (!bytes.empty() && is_open())
        {
            const int chunk = static_cast<int>(bytes.size() > 65536 ? 65536 : bytes.size());
            const auto sent = ::send(to_native(m_socket), bytes.data(), chunk, k_send_flags);
            if (sent <= 0)
            {
#if !defined(_WIN32)
                if (sent < 0 && errno == EINTR)
                {
                    continue;
                }
#endif
                close();
                return false;
            }
            bytes.remove_prefix(static_cast<std::size_t>(sent));
        }
        return is_open();
    }

    bool tcp_connection::receive(std::string& out, int timeout_ms)
    {
        if (!is_open())
        {
            return false;
        }
        int wait = timeout_ms;
        for (;;)
        {
            const int ready = poll_native(to_native(m_socket), static_cast<short>(POLLIN), wait);
            if (ready < 0)
            {
                close();
                return false;
            }
            if (ready == 0)
            {
                return true;
            }
            char buffer[4096];
            const auto received = ::recv(to_native(m_socket), buffer, static_cast<int>(sizeof(buffer)), 0);
            if (received <= 0)
            {
#if !defined(_WIN32)
                if (received < 0 && errno == EINTR)
                {
                    continue;
                }
#endif
                close();
                return false;
            }
            out.append(buffer, static_cast<std::size_t>(received));
            // Whatever else has already arrived, without waiting again.
            wait = 0;
        }
    }

    void tcp_connection::close() noexcept
    {
        if (m_socket != k_invalid)
        {
            close_native(to_native(m_socket));
            m_socket = k_invalid;
        }
    }

    tcp_listener::~tcp_listener()
    {
        close();
    }

    tcp_listener::tcp_listener(tcp_listener&& other) noexcept
        : m_socket{std::exchange(other.m_socket, k_invalid)}, m_port{std::exchange(other.m_port, 0)}
    {
    }

    tcp_listener& tcp_listener::operator=(tcp_listener&& other) noexcept
    {
        if (this != &other)
        {
            close();
            m_socket = std::exchange(other.m_socket, k_invalid);
            m_port = std::exchange(other.m_port, 0);
        }
        return *this;
    }

    bool tcp_listener::listen(std::uint16_t port, std::string* error, bool every_interface)
    {
        close();
        if (!start_sockets())
        {
            set_error(error, "the socket library did not start");
            return false;
        }
        const native_socket socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (socket == k_no_socket)
        {
            set_error(error, last_error());
            return false;
        }
#if !defined(_WIN32)
        // A restarted engine can listen on the port again while the old connection lingers.
        int reuse = 1;
        setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
#endif
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(every_interface ? INADDR_ANY : INADDR_LOOPBACK);
        address.sin_port = htons(port);
        // The longest queue the system gives: clients connect faster than a server accepts them one by one, and Windows
        // refuses those a full queue has no room for.
        if (::bind(socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
            ::listen(socket, SOMAXCONN) != 0)
        {
            set_error(error, last_error());
            close_native(socket);
            return false;
        }
        sockaddr_in bound{};
        socklen_t length = sizeof(bound);
        if (::getsockname(socket, reinterpret_cast<sockaddr*>(&bound), &length) != 0)
        {
            set_error(error, last_error());
            close_native(socket);
            return false;
        }
        m_socket = from_native(socket);
        m_port = ntohs(bound.sin_port);
        return true;
    }

    std::optional<tcp_connection> tcp_listener::accept(int timeout_ms)
    {
        if (!is_listening())
        {
            return std::nullopt;
        }
        if (poll_native(to_native(m_socket), static_cast<short>(POLLIN), timeout_ms) <= 0)
        {
            return std::nullopt;
        }
        const native_socket client = ::accept(to_native(m_socket), nullptr, nullptr);
        if (client == k_no_socket)
        {
            return std::nullopt;
        }
        disable_coalescing(client);
        return tcp_connection{from_native(client)};
    }

    void tcp_listener::close() noexcept
    {
        if (m_socket != k_invalid)
        {
            close_native(to_native(m_socket));
            m_socket = k_invalid;
            m_port = 0;
        }
    }

    tcp_connection tcp_connect(std::string_view host, std::uint16_t port, std::string* error)
    {
        if (!start_sockets())
        {
            set_error(error, "the socket library did not start");
            return tcp_connection{};
        }
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        const std::string text{host};
        if (inet_pton(AF_INET, text.c_str(), &address.sin_addr) != 1)
        {
            // A host name: its first IPv4 address.
            addrinfo hints{};
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_STREAM;
            addrinfo* found = nullptr;
            if (getaddrinfo(text.c_str(), nullptr, &hints, &found) != 0 || found == nullptr)
            {
                set_error(error, "'" + text + "' is neither a numeric IPv4 address nor a name that resolves to one");
                return tcp_connection{};
            }
            address.sin_addr = reinterpret_cast<const sockaddr_in*>(found->ai_addr)->sin_addr;
            freeaddrinfo(found);
        }
        const native_socket socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (socket == k_no_socket)
        {
            set_error(error, last_error());
            return tcp_connection{};
        }
        if (::connect(socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0)
        {
            set_error(error, last_error());
            close_native(socket);
            return tcp_connection{};
        }
        disable_coalescing(socket);
        return tcp_connection{from_native(socket)};
    }
} // namespace core::os
