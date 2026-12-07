// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file transport.hpp
 * @brief The network transport: a server and its clients exchanging
 *        messages over UDP, reliably and in order or unreliably, on
 *        encrypted connections, with simulated network conditions and
 *        per-connection statistics.
 *
 * Built on yojimbo (cmake/networking.cmake), with the engine's networking
 * (@c ALPHA_WITH_NETWORKING). A @ref server listens on an address and port
 * for up to @ref transport_settings::max_clients clients; a @ref client
 * connects to one. Both sides must use the same settings and the same
 * @ref key: a client builds its connect token from the key itself, and the
 * server only accepts tokens made with its key and naming its address, so
 * the server binds the address its clients reach it by (127.0.0.1 for a
 * game hosting and joining on one machine). Every packet after the
 * handshake is encrypted with per-connection keys (ChaCha20-Poly1305).
 *
 * **Messages.** A message is a byte payload sent on one of two channels:
 * - @ref delivery::reliable messages arrive exactly once, in the order they
 *   were sent, resent until acknowledged; a payload larger than
 *   @ref inline_capacity goes as a block, split into fragments that are
 *   resent until the whole block is in, up to
 *   @ref transport_settings::max_block_bytes;
 * - @ref delivery::unreliable messages are sent once and may arrive late,
 *   twice, out of order or not at all; a payload is at most
 *   @ref inline_capacity bytes.
 *
 * A packet larger than the network's usual MTU is split into fragments and
 * put back together on the other side, so neither kind of message is bound
 * to one datagram.
 *
 * **Time.** Neither side reads a clock: @ref server::update and
 * @ref client::update take the time, in seconds, which must not go back.
 * Each update sends what was queued since the last one, receives what
 * arrived, advances the connections to the time (resends, timeouts, the
 * simulator's delayed packets) and queues the messages and connection
 * events that came in, for @ref server::receive / @ref client::receive and
 * @ref server::poll_event to hand out. A connection that hears nothing for
 * @ref transport_settings::timeout_seconds times out.
 *
 * **Simulated conditions.** @ref conditions add latency, jitter, packet
 * loss and duplicated packets to what a side sends (the other side's
 * conditions apply to what it sends back), at any time, so a game is
 * tested under a bad network on one machine. Reliable messages arrive
 * through any loss short of 100%; unreliable ones are lost with their
 * packets.
 *
 * Not thread-safe: each server and client is used from one thread.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace core::net
{
    /** @brief The size of a @ref key, in bytes. */
    inline constexpr std::size_t key_size = 32;

    /** @brief The secret a server and its clients share; connect tokens are made and checked with it. */
    using key = std::array<std::uint8_t, key_size>;

    /** @brief A key of random bytes from the operating system's generator. */
    ALPHA_API key random_key();

    /** @brief @p value as 64 hexadecimal digits. */
    ALPHA_API std::string key_to_hex(const key& value);

    /** @brief The key 64 hexadecimal digits (in any case) spell, or nothing. */
    ALPHA_API std::optional<key> key_from_hex(std::string_view text);

    /** @brief The largest payload a message carries inline: every unreliable message, and a reliable one that is not a
     * block. */
    inline constexpr std::size_t inline_capacity = 1024;

    /** @brief The channel a message is sent on. */
    enum class delivery : std::uint8_t
    {
        /** @brief Exactly once, in the order sent; resent until acknowledged. */
        reliable,
        /** @brief At most once (or twice, when the network duplicates it), in any order. */
        unreliable,
    };

    /** @brief The name of @p value (@c "reliable" ...). */
    ALPHA_API std::string_view delivery_name(delivery value) noexcept;

    /** @brief Simulated network conditions on what one side sends (see the file notes). */
    struct conditions
    {
        /** @brief Delay added to every packet, in milliseconds. */
        float latency_ms{0.0f};
        /** @brief Up to this much more or less delay, at random per packet, in milliseconds. */
        float jitter_ms{0.0f};
        /** @brief The share of packets dropped, in percent. */
        float loss_percent{0.0f};
        /** @brief The share of packets sent twice, in percent. */
        float duplicate_percent{0.0f};

        /** @brief Whether any condition is set. */
        bool any() const noexcept
        {
            return latency_ms > 0.0f || jitter_ms > 0.0f || loss_percent > 0.0f || duplicate_percent > 0.0f;
        }
    };

    /**
     * @brief One connection's statistics, smoothed over its recent packets;
     *        the bandwidth over the older half of the last 256 packets, so it
     *        reads 0 for the first few seconds of a connection.
     */
    struct link_stats
    {
        /** @brief The round trip time, in milliseconds. */
        float rtt_ms{0.0f};
        /** @brief The shortest recent round trip, in milliseconds. */
        float min_rtt_ms{0.0f};
        /** @brief The average jitter of the round trip, in milliseconds. */
        float jitter_ms{0.0f};
        /** @brief The share of the packets sent that were not acknowledged, in percent. */
        float packet_loss_percent{0.0f};
        /** @brief Bandwidth sent, received, and of the sent packets acknowledged, in kilobits per second. */
        float sent_kbps{0.0f};
        float received_kbps{0.0f};
        float acked_kbps{0.0f};
        /** @brief Packets sent, received and acknowledged since the connection began. */
        std::uint64_t packets_sent{0};
        std::uint64_t packets_received{0};
        std::uint64_t packets_acked{0};
    };

    /** @brief What both sides of a connection must agree on, and how much memory each side sets aside. */
    struct transport_settings
    {
        /** @brief A server only accepts clients with the same id: the game, and its protocol's version. */
        std::uint64_t protocol_id{0x416c706861456e67ull};
        /** @brief The server's client slots. */
        int max_clients{8};
        /** @brief Seconds without a packet before a connection times out; negative never times out. */
        int timeout_seconds{10};
        /** @brief The largest reliable payload, sent as a block when larger than @ref inline_capacity. */
        std::size_t max_block_bytes{256 * 1024};
        /** @brief Messages each channel holds before sending more fails, per connection and direction. */
        int queue_size{1024};
        /** @brief Memory each client, and the server for each client slot, sets aside for packets and messages. */
        std::size_t connection_memory_bytes{4 * 1024 * 1024};
    };

    /** @brief A message received: who sent it (a server's client slot; -1 for the server, on a client), on which
     * channel, and its payload. */
    struct message
    {
        int peer{-1};
        delivery channel{delivery::reliable};
        std::vector<std::byte> payload;
    };

    /** @brief A client connecting to or leaving a server. */
    struct peer_event
    {
        enum class kind : std::uint8_t
        {
            connected,
            disconnected,
        };
        kind what{kind::connected};
        /** @brief The client's slot on the server. */
        int peer{-1};
        /** @brief The id the client connected with. */
        std::uint64_t client_id{0};
    };

    /**
     * @brief Sees each message as an @ref server::update or
     *        @ref client::update receives it, before it is queued for
     *        @c receive: true takes it, so @c receive never returns it. What
     *        a layer over the transport (replication,
     *        runtime/replication/replication.hpp) reads its own messages with,
     *        leaving the rest to the game.
     */
    using message_filter = std::function<bool(message& received)>;

    class transport_core;

    /** @brief The listening side of the transport (see the file notes). */
    class ALPHA_API server
    {
    public:
        explicit server(transport_settings settings = {});
        ~server();

        server(const server&) = delete;
        server& operator=(const server&) = delete;
        server(server&&) noexcept;
        server& operator=(server&&) noexcept;

        /**
         * @brief Starts listening on @p address (an IPv4 or IPv6 address, the
         *        one clients connect to) and @p port (0 for one the system
         *        picks, @ref port tells which), accepting clients whose
         *        tokens were made with @p secret.
         * @return false, with @p error saying why, when the socket cannot be
         *         opened (the port is taken, say) or the address is invalid.
         */
        bool start(
            std::string_view address, std::uint16_t port, const key& secret, double time, std::string* error = nullptr);

        /** @brief Disconnects every client and closes the socket; the queued messages and events go. */
        void stop();

        bool running() const noexcept;

        /** @brief The port it listens on; 0 when it is not running. */
        std::uint16_t port() const noexcept;

        /** @brief The address it listens on, as @c "address:port"; empty when it is not running. */
        std::string address() const;

        /** @brief Sends what was queued, receives, and advances the connections to @p time (see the file notes). */
        void update(double time);

        /**
         * @brief Queues @p payload for the client in slot @p peer on @p channel,
         *        sent at the next @ref update.
         * @return false (nothing queued) when the client is not connected, the
         *         payload is too large for the channel, or its queue is full.
         */
        bool send(int peer, delivery channel, std::span<const std::byte> payload);

        /** @brief @ref send to every connected client; the number it was queued for. */
        int broadcast(delivery channel, std::span<const std::byte> payload);

        /** @brief The oldest message received and not yet taken, or nothing. */
        std::optional<message> receive();

        /** @brief The oldest connection event not yet taken, or nothing. */
        std::optional<peer_event> poll_event();

        /** @brief Sets the filter received messages pass first (see @ref message_filter); empty for none. */
        void set_message_filter(message_filter filter);

        bool connected(int peer) const noexcept;

        /** @brief The clients connected now. */
        int connected_count() const noexcept;

        /** @brief The id the client in slot @p peer connected with; 0 when the slot is free. */
        std::uint64_t client_id(int peer) const noexcept;

        /** @brief Disconnects the client in slot @p peer. */
        void disconnect(int peer);

        /** @brief The connection to the client in slot @p peer, or zeros when it is free. */
        link_stats stats(int peer) const;

        /** @brief Simulates @p value on what the server sends, from now on. */
        void set_conditions(const conditions& value);

        const conditions& simulated() const noexcept;

        const transport_settings& settings() const noexcept;

    private:
        std::unique_ptr<transport_core> m_core;
    };

    /** @brief The connecting side of the transport (see the file notes). */
    class ALPHA_API client
    {
    public:
        enum class state : std::uint8_t
        {
            disconnected,
            connecting,
            connected,
            /** @brief The connection was refused, timed out, could not be set up or was ended by the server; @ref
               failure says why. */
            failed,
        };

        explicit client(transport_settings settings = {});
        ~client();

        client(const client&) = delete;
        client& operator=(const client&) = delete;
        client(client&&) noexcept;
        client& operator=(client&&) noexcept;

        /**
         * @brief Starts connecting, as @p client_id (a player's id; not 0), to
         *        the server at @p address (@c "address:port"), with a connect
         *        token made with @p secret, which the server must share.
         * @return false, with @p error saying why, when the address is not one
         *         or the token cannot be made; otherwise the connection is in
         *         progress, and @ref status follows it at each @ref update.
         */
        bool connect(std::string_view address,
                     const key& secret,
                     std::uint64_t client_id,
                     double time,
                     std::string* error = nullptr);

        /** @brief Leaves the server (telling it), or stops connecting; the queued messages go. */
        void disconnect();

        state status() const noexcept;

        /** @brief The id it last connected as; 0 before it connected. */
        std::uint64_t id() const noexcept;

        /** @brief Why the last connection failed or ended, when it did; empty otherwise. */
        const std::string& failure() const noexcept;

        /** @brief Sends what was queued, receives, and advances the connection to @p time (see the file notes). */
        void update(double time);

        /** @brief Queues @p payload for the server on @p channel; false as @ref server::send. */
        bool send(delivery channel, std::span<const std::byte> payload);

        /** @brief The oldest message received and not yet taken, or nothing. */
        std::optional<message> receive();

        /** @brief The connection, or zeros when there is none. */
        link_stats stats() const;

        /** @brief Sets the filter received messages pass first (see @ref message_filter); empty for none. */
        void set_message_filter(message_filter filter);

        /** @brief Simulates @p value on what the client sends, from now on. */
        void set_conditions(const conditions& value);

        const conditions& simulated() const noexcept;

        const transport_settings& settings() const noexcept;

    private:
        std::unique_ptr<transport_core> m_core;
    };

    /** @brief The name of @p value (@c "connected" ...). */
    ALPHA_API std::string_view state_name(client::state value) noexcept;
} // namespace core::net
