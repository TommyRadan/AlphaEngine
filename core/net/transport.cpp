// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "net"

#include <core/net/transport.hpp>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <utility>

#include <yojimbo.h>

#include <core/log.hpp>

namespace core::net
{
    namespace
    {
        constexpr int k_reliable_channel = 0;
        constexpr int k_unreliable_channel = 1;

        int channel_index(delivery value) noexcept
        {
            return value == delivery::reliable ? k_reliable_channel : k_unreliable_channel;
        }

        delivery channel_delivery(int index) noexcept
        {
            return index == k_reliable_channel ? delivery::reliable : delivery::unreliable;
        }

        // yojimbo's log, and netcode's and reliable's, as the engine's: errors and warnings at their level, the rest
        // at debug, each without its trailing newline.
        ALPHAENGINE_PRINTF_FORMAT(1, 2) int log_printf(const char* format, ...)
        {
            char text[1024];
            va_list arguments;
            va_start(arguments, format);
            const int length = std::vsnprintf(text, sizeof(text), format, arguments);
            va_end(arguments);
            std::string_view line{
                text, length < 0 ? 0 : std::min<std::size_t>(static_cast<std::size_t>(length), sizeof(text) - 1)};
            while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
            {
                line.remove_suffix(1);
            }
            if (line.starts_with("error") || line.starts_with("assert"))
            {
                LOG_ERR("yojimbo: %.*s", static_cast<int>(line.size()), line.data());
            }
            else if (line.starts_with("warning"))
            {
                LOG_WRN("yojimbo: %.*s", static_cast<int>(line.size()), line.data());
            }
            else
            {
                LOG_DBG("yojimbo: %.*s", static_cast<int>(line.size()), line.data());
            }
            return length;
        }

        // yojimbo is initialised while any server, client or key generation needs it, and shut down after.
        std::mutex g_library_mutex;
        int g_library_users = 0;

        bool acquire_library()
        {
            const std::lock_guard lock{g_library_mutex};
            if (g_library_users == 0)
            {
                yojimbo_set_printf_function(log_printf);
                yojimbo_log_level(YOJIMBO_LOG_LEVEL_INFO);
                if (!InitializeYojimbo())
                {
                    LOG_ERR("the network library failed to initialise");
                    return false;
                }
            }
            ++g_library_users;
            return true;
        }

        void release_library()
        {
            const std::lock_guard lock{g_library_mutex};
            if (g_library_users == 0)
            {
                return;
            }
            --g_library_users;
            if (g_library_users == 0)
            {
                ShutdownYojimbo();
            }
        }

        // A payload of up to inline_capacity bytes, carried in the message.
        class payload_message final : public yojimbo::Message
        {
        public:
            int size{0};
            std::uint8_t data[inline_capacity]{};

            template<typename Stream>
            bool Serialize(Stream& stream)
            {
                serialize_int(stream, size, 0, static_cast<int>(inline_capacity));
                if (size > 0)
                {
                    serialize_bytes(stream, data, size);
                }
                return true;
            }

            YOJIMBO_VIRTUAL_SERIALIZE_FUNCTIONS()
        };

        // A larger payload, on the reliable channel: the block attached to it, fragmented across packets.
        class block_message final : public yojimbo::BlockMessage
        {
        public:
            template<typename Stream>
            bool Serialize(Stream&)
            {
                return true;
            }

            YOJIMBO_VIRTUAL_SERIALIZE_FUNCTIONS()
        };

        enum message_type
        {
            payload_message_type,
            block_message_type,
            message_type_count,
        };

        YOJIMBO_MESSAGE_FACTORY_START(payload_factory, message_type_count);
        YOJIMBO_DECLARE_MESSAGE_TYPE(payload_message_type, payload_message);
        YOJIMBO_DECLARE_MESSAGE_TYPE(block_message_type, block_message);
        YOJIMBO_MESSAGE_FACTORY_FINISH();

        yojimbo::ClientServerConfig make_config(const transport_settings& settings)
        {
            yojimbo::ClientServerConfig config;
            config.protocolId = settings.protocol_id;
            config.timeout = settings.timeout_seconds;
            const int memory = static_cast<int>(settings.connection_memory_bytes);
            config.clientMemory = memory;
            config.serverPerClientMemory = memory;
            config.serverGlobalMemory = memory;
            config.networkSimulator = true;
            config.numChannels = 2;
            yojimbo::ChannelConfig& reliable = config.channel[k_reliable_channel];
            reliable.type = yojimbo::CHANNEL_TYPE_RELIABLE_ORDERED;
            reliable.maxBlockSize = static_cast<int>(settings.max_block_bytes);
            reliable.messageSendQueueSize = settings.queue_size;
            reliable.messageReceiveQueueSize = settings.queue_size;
            yojimbo::ChannelConfig& unreliable = config.channel[k_unreliable_channel];
            unreliable.type = yojimbo::CHANNEL_TYPE_UNRELIABLE_UNORDERED;
            unreliable.disableBlocks = true;
            unreliable.messageSendQueueSize = settings.queue_size;
            unreliable.messageReceiveQueueSize = settings.queue_size;
            return config;
        }

        link_stats to_stats(const yojimbo::NetworkInfo& info)
        {
            link_stats stats;
            stats.rtt_ms = info.RTT;
            stats.min_rtt_ms = info.minRTT;
            stats.jitter_ms = info.averageJitter;
            stats.packet_loss_percent = info.packetLoss;
            stats.sent_kbps = info.sentBandwidth;
            stats.received_kbps = info.receivedBandwidth;
            stats.acked_kbps = info.ackedBandwidth;
            stats.packets_sent = info.numPacketsSent;
            stats.packets_received = info.numPacketsReceived;
            stats.packets_acked = info.numPacketsAcked;
            return stats;
        }

        void fill(payload_message& made, std::span<const std::byte> payload)
        {
            made.size = static_cast<int>(payload.size());
            if (!payload.empty())
            {
                std::memcpy(made.data, payload.data(), payload.size());
            }
        }

        void fail(std::string* error, std::string message)
        {
            LOG_WRN("%s", message.c_str());
            if (error != nullptr)
            {
                *error = std::move(message);
            }
        }

        // What a received message carries: its block, or its inline bytes.
        std::vector<std::byte> payload_of(const yojimbo::Message& received)
        {
            const std::uint8_t* bytes = nullptr;
            std::size_t size = 0;
            if (received.GetType() == block_message_type)
            {
                const auto& block = static_cast<const block_message&>(received);
                bytes = block.GetBlockData();
                size = static_cast<std::size_t>(block.GetBlockSize());
            }
            else
            {
                const auto& inline_payload = static_cast<const payload_message&>(received);
                bytes = inline_payload.data;
                size = static_cast<std::size_t>(inline_payload.size);
            }
            std::vector<std::byte> payload(size);
            if (size > 0)
            {
                std::memcpy(payload.data(), bytes, size);
            }
            return payload;
        }
    } // namespace

    // The state a server and a client share: the settings, the simulated conditions, the adapter yojimbo calls
    // back, and what came in.
    class transport_core final : public yojimbo::Adapter
    {
    public:
        explicit transport_core(transport_settings settings) : settings{settings}
        {
            library = acquire_library();
        }

        ~transport_core() override
        {
            server.reset();
            client.reset();
            if (library)
            {
                release_library();
            }
        }

        transport_core(const transport_core&) = delete;
        transport_core& operator=(const transport_core&) = delete;
        transport_core(transport_core&&) = delete;
        transport_core& operator=(transport_core&&) = delete;

        // Queues a message for receive() unless the filter takes it.
        void take(message received)
        {
            if (filter && filter(received))
            {
                return;
            }
            inbox.push_back(std::move(received));
        }

        yojimbo::MessageFactory* CreateMessageFactory(yojimbo::Allocator& allocator) override
        {
            return YOJIMBO_NEW(allocator, payload_factory, allocator);
        }

        void OnServerClientConnected(int client_index) override
        {
            events.push_back({peer_event::kind::connected, client_index, server->GetClientId(client_index)});
        }

        void OnServerClientDisconnected(int client_index) override
        {
            events.push_back({peer_event::kind::disconnected, client_index, server->GetClientId(client_index)});
        }

        // Applies the simulated conditions to the side this core runs.
        template<typename Side>
        void apply_conditions(Side& side) const
        {
            side.SetLatency(simulated.latency_ms);
            side.SetJitter(simulated.jitter_ms);
            side.SetPacketLoss(simulated.loss_percent);
            side.SetDuplicates(simulated.duplicate_percent);
        }

        transport_settings settings;
        conditions simulated;
        bool library{false};
        std::unique_ptr<yojimbo::Server> server;
        std::unique_ptr<yojimbo::Client> client;
        std::deque<message> inbox;
        std::deque<peer_event> events;
        message_filter filter;
        // The id a client last connected as.
        std::uint64_t client_id{0};
        std::string failure;
        // The last client state reported, to log a change once.
        client::state reported{client::state::disconnected};
    };

    key random_key()
    {
        key made{};
        if (acquire_library())
        {
            yojimbo_random_bytes(made.data(), static_cast<int>(made.size()));
            release_library();
        }
        return made;
    }

    std::string key_to_hex(const key& value)
    {
        static constexpr char k_digits[] = "0123456789abcdef";
        std::string text;
        text.reserve(value.size() * 2);
        for (const std::uint8_t byte : value)
        {
            text.push_back(k_digits[byte >> 4]);
            text.push_back(k_digits[byte & 0xf]);
        }
        return text;
    }

    std::optional<key> key_from_hex(std::string_view text)
    {
        if (text.size() != key_size * 2)
        {
            return std::nullopt;
        }
        const auto digit = [](char c) -> int
        {
            if (c >= '0' && c <= '9')
            {
                return c - '0';
            }
            if (c >= 'a' && c <= 'f')
            {
                return c - 'a' + 10;
            }
            if (c >= 'A' && c <= 'F')
            {
                return c - 'A' + 10;
            }
            return -1;
        };
        key value{};
        for (std::size_t index = 0; index < key_size; ++index)
        {
            const int high = digit(text[index * 2]);
            const int low = digit(text[index * 2 + 1]);
            if (high < 0 || low < 0)
            {
                return std::nullopt;
            }
            value[index] = static_cast<std::uint8_t>(high * 16 + low);
        }
        return value;
    }

    std::string_view delivery_name(delivery value) noexcept
    {
        return value == delivery::reliable ? "reliable" : "unreliable";
    }

    std::string_view state_name(client::state value) noexcept
    {
        switch (value)
        {
        case client::state::disconnected:
            return "disconnected";
        case client::state::connecting:
            return "connecting";
        case client::state::connected:
            return "connected";
        case client::state::failed:
            return "failed";
        }
        return "disconnected";
    }

    // -- server -----------------------------------------------------------------------------------

    server::server(transport_settings settings) : m_core{std::make_unique<transport_core>(settings)} {}

    server::~server()
    {
        if (m_core != nullptr)
        {
            stop();
        }
    }

    server::server(server&&) noexcept = default;
    server& server::operator=(server&&) noexcept = default;

    bool server::start(std::string_view address, std::uint16_t port, const key& secret, double time, std::string* error)
    {
        stop();
        if (!m_core->library)
        {
            fail(error, "the network library is not available");
            return false;
        }
        if (m_core->settings.max_clients < 1 || m_core->settings.max_clients > yojimbo::MaxClients)
        {
            fail(error, "a server takes from 1 to " + std::to_string(yojimbo::MaxClients) + " clients");
            return false;
        }
        const std::string host{address};
        yojimbo::Address bind{host.c_str(), port};
        if (!bind.IsValid())
        {
            fail(error, "'" + host + "' is not an IPv4 or IPv6 address");
            return false;
        }
        const auto listen = [this, &secret, time](const yojimbo::Address& on)
        {
            m_core->server = std::make_unique<yojimbo::Server>(
                yojimbo::GetDefaultAllocator(), secret.data(), on, make_config(m_core->settings), *m_core, time);
            m_core->server->Start(m_core->settings.max_clients);
            if (!m_core->server->IsRunning())
            {
                m_core->server.reset();
            }
            return m_core->server != nullptr;
        };
        // netcode checks a connect token against the port it was given, not the one the system picked for port
        // 0: the server starts again on the port it got.
        bool listening = listen(bind);
        if (listening && port == 0)
        {
            bind.SetPort(m_core->server->GetAddress().GetPort());
            m_core->server->Stop();
            m_core->server.reset();
            listening = listen(bind);
        }
        if (!listening)
        {
            fail(error, "the server could not listen on " + host + ":" + std::to_string(port));
            return false;
        }
        m_core->apply_conditions(*m_core->server);
        LOG_INF("server listening on %s for %d clients", this->address().c_str(), m_core->settings.max_clients);
        return true;
    }

    void server::stop()
    {
        if (m_core->server != nullptr)
        {
            m_core->server->Stop();
            m_core->server.reset();
            LOG_INF("server stopped");
        }
        m_core->inbox.clear();
        m_core->events.clear();
    }

    bool server::running() const noexcept
    {
        return m_core->server != nullptr && m_core->server->IsRunning();
    }

    std::uint16_t server::port() const noexcept
    {
        return running() ? m_core->server->GetAddress().GetPort() : 0;
    }

    std::string server::address() const
    {
        if (!running())
        {
            return {};
        }
        char text[yojimbo::MaxAddressLength];
        return m_core->server->GetAddress().ToString(text, sizeof(text));
    }

    void server::update(double time)
    {
        if (!running())
        {
            return;
        }
        yojimbo::Server& side = *m_core->server;
        side.SendPackets();
        side.ReceivePackets();
        side.AdvanceTime(time);
        for (int peer = 0; peer < side.GetMaxClients(); ++peer)
        {
            if (!side.IsClientConnected(peer))
            {
                continue;
            }
            for (int channel = 0; channel < 2; ++channel)
            {
                while (yojimbo::Message* received = side.ReceiveMessage(peer, channel))
                {
                    m_core->take(message{peer, channel_delivery(channel), payload_of(*received)});
                    side.ReleaseMessage(peer, received);
                }
            }
        }
    }

    bool server::send(int peer, delivery channel, std::span<const std::byte> payload)
    {
        if (!connected(peer))
        {
            return false;
        }
        yojimbo::Server& side = *m_core->server;
        const int index = channel_index(channel);
        const bool block = payload.size() > inline_capacity;
        if ((block && (channel != delivery::reliable || payload.size() > m_core->settings.max_block_bytes)) ||
            !side.CanSendMessage(peer, index))
        {
            return false;
        }
        yojimbo::Message* made = side.CreateMessage(peer, block ? block_message_type : payload_message_type);
        if (made == nullptr)
        {
            return false;
        }
        if (block)
        {
            std::uint8_t* data = side.AllocateBlock(peer, static_cast<int>(payload.size()));
            if (data == nullptr)
            {
                side.ReleaseMessage(peer, made);
                return false;
            }
            std::memcpy(data, payload.data(), payload.size());
            side.AttachBlockToMessage(peer, made, data, static_cast<int>(payload.size()));
        }
        else
        {
            fill(static_cast<payload_message&>(*made), payload);
        }
        side.SendMessage(peer, index, made);
        return true;
    }

    int server::broadcast(delivery channel, std::span<const std::byte> payload)
    {
        int sent = 0;
        for (int peer = 0; peer < m_core->settings.max_clients; ++peer)
        {
            if (connected(peer) && send(peer, channel, payload))
            {
                ++sent;
            }
        }
        return sent;
    }

    void server::set_message_filter(message_filter filter)
    {
        m_core->filter = std::move(filter);
    }

    std::optional<message> server::receive()
    {
        if (m_core->inbox.empty())
        {
            return std::nullopt;
        }
        message next = std::move(m_core->inbox.front());
        m_core->inbox.pop_front();
        return next;
    }

    std::optional<peer_event> server::poll_event()
    {
        if (m_core->events.empty())
        {
            return std::nullopt;
        }
        const peer_event next = m_core->events.front();
        m_core->events.pop_front();
        return next;
    }

    bool server::connected(int peer) const noexcept
    {
        return running() && peer >= 0 && peer < m_core->server->GetMaxClients() &&
               m_core->server->IsClientConnected(peer);
    }

    int server::connected_count() const noexcept
    {
        return running() ? m_core->server->GetNumConnectedClients() : 0;
    }

    std::uint64_t server::client_id(int peer) const noexcept
    {
        return connected(peer) ? m_core->server->GetClientId(peer) : 0;
    }

    void server::disconnect(int peer)
    {
        if (connected(peer))
        {
            m_core->server->DisconnectClient(peer);
        }
    }

    link_stats server::stats(int peer) const
    {
        if (!connected(peer))
        {
            return {};
        }
        yojimbo::NetworkInfo info{};
        m_core->server->GetNetworkInfo(peer, info);
        return to_stats(info);
    }

    void server::set_conditions(const conditions& value)
    {
        m_core->simulated = value;
        if (m_core->server != nullptr)
        {
            m_core->apply_conditions(*m_core->server);
        }
    }

    const conditions& server::simulated() const noexcept
    {
        return m_core->simulated;
    }

    const transport_settings& server::settings() const noexcept
    {
        return m_core->settings;
    }

    // -- client -----------------------------------------------------------------------------------

    client::client(transport_settings settings) : m_core{std::make_unique<transport_core>(settings)} {}

    client::~client()
    {
        if (m_core != nullptr)
        {
            disconnect();
        }
    }

    client::client(client&&) noexcept = default;
    client& client::operator=(client&&) noexcept = default;

    bool client::connect(
        std::string_view address, const key& secret, std::uint64_t client_id, double time, std::string* error)
    {
        disconnect();
        m_core->failure.clear();
        if (!m_core->library)
        {
            fail(error, "the network library is not available");
            return false;
        }
        if (client_id == 0)
        {
            fail(error, "a client connects with an id other than 0");
            return false;
        }
        const std::string text{address};
        const yojimbo::Address server_address{text.c_str()};
        if (!server_address.IsValid() || server_address.GetPort() == 0)
        {
            fail(error, "'" + text + "' is not an address and port (\"127.0.0.1:40000\", \"[::1]:40000\")");
            return false;
        }
        const yojimbo::Address local{server_address.GetType() == yojimbo::ADDRESS_IPV6 ? "::" : "0.0.0.0"};
        m_core->client = std::make_unique<yojimbo::Client>(
            yojimbo::GetDefaultAllocator(), local, make_config(m_core->settings), *m_core, time);
        m_core->client->InsecureConnect(secret.data(), client_id, server_address);
        m_core->client_id = client_id;
        if (m_core->client->ConnectionFailed())
        {
            std::string reason = yojimbo::GetClientDisconnectReasonString(m_core->client->GetDisconnectReason());
            m_core->client.reset();
            fail(error, "cannot connect to " + text + ": " + reason);
            return false;
        }
        // The simulator is made with the connection.
        m_core->apply_conditions(*m_core->client);
        m_core->reported = state::connecting;
        LOG_INF("connecting to %s as client %llu", text.c_str(), static_cast<unsigned long long>(client_id));
        return true;
    }

    void client::disconnect()
    {
        if (m_core->client != nullptr)
        {
            if (!m_core->client->IsDisconnected())
            {
                m_core->client->Disconnect();
                LOG_INF("disconnected from the server");
            }
            m_core->client.reset();
        }
        m_core->inbox.clear();
        m_core->failure.clear();
        m_core->reported = state::disconnected;
    }

    client::state client::status() const noexcept
    {
        const yojimbo::Client* side = m_core->client.get();
        if (side == nullptr)
        {
            return m_core->failure.empty() ? state::disconnected : state::failed;
        }
        if (side->IsConnected())
        {
            return state::connected;
        }
        if (side->IsConnecting())
        {
            return state::connecting;
        }
        return side->ConnectionFailed() || !m_core->failure.empty() ? state::failed : state::disconnected;
    }

    const std::string& client::failure() const noexcept
    {
        return m_core->failure;
    }

    void client::update(double time)
    {
        yojimbo::Client* side = m_core->client.get();
        if (side == nullptr)
        {
            return;
        }
        side->SendPackets();
        side->ReceivePackets();
        side->AdvanceTime(time);
        if (side->IsConnected())
        {
            for (int channel = 0; channel < 2; ++channel)
            {
                while (yojimbo::Message* received = side->ReceiveMessage(channel))
                {
                    m_core->take(message{-1, channel_delivery(channel), payload_of(*received)});
                    side->ReleaseMessage(received);
                }
            }
        }
        const state now = status();
        if (now == m_core->reported)
        {
            return;
        }
        if (now == state::connected)
        {
            LOG_INF("connected to the server as client slot %d", side->GetClientIndex());
        }
        else if (now == state::failed || (now == state::disconnected && m_core->reported == state::connected))
        {
            m_core->failure = yojimbo::GetClientDisconnectReasonString(side->GetDisconnectReason());
            LOG_WRN("the connection to the server ended: %s", m_core->failure.c_str());
        }
        m_core->reported = status();
    }

    bool client::send(delivery channel, std::span<const std::byte> payload)
    {
        yojimbo::Client* side = m_core->client.get();
        if (side == nullptr || !side->IsConnected())
        {
            return false;
        }
        const int index = channel_index(channel);
        const bool block = payload.size() > inline_capacity;
        if ((block && (channel != delivery::reliable || payload.size() > m_core->settings.max_block_bytes)) ||
            !side->CanSendMessage(index))
        {
            return false;
        }
        yojimbo::Message* made = side->CreateMessage(block ? block_message_type : payload_message_type);
        if (made == nullptr)
        {
            return false;
        }
        if (block)
        {
            std::uint8_t* data = side->AllocateBlock(static_cast<int>(payload.size()));
            if (data == nullptr)
            {
                side->ReleaseMessage(made);
                return false;
            }
            std::memcpy(data, payload.data(), payload.size());
            side->AttachBlockToMessage(made, data, static_cast<int>(payload.size()));
        }
        else
        {
            fill(static_cast<payload_message&>(*made), payload);
        }
        side->SendMessage(index, made);
        return true;
    }

    std::uint64_t client::id() const noexcept
    {
        return m_core->client_id;
    }

    void client::set_message_filter(message_filter filter)
    {
        m_core->filter = std::move(filter);
    }

    std::optional<message> client::receive()
    {
        if (m_core->inbox.empty())
        {
            return std::nullopt;
        }
        message next = std::move(m_core->inbox.front());
        m_core->inbox.pop_front();
        return next;
    }

    link_stats client::stats() const
    {
        const yojimbo::Client* side = m_core->client.get();
        if (side == nullptr || !side->IsConnected())
        {
            return {};
        }
        yojimbo::NetworkInfo info{};
        side->GetNetworkInfo(info);
        return to_stats(info);
    }

    void client::set_conditions(const conditions& value)
    {
        m_core->simulated = value;
        if (m_core->client != nullptr)
        {
            m_core->apply_conditions(*m_core->client);
        }
    }

    const conditions& client::simulated() const noexcept
    {
        return m_core->simulated;
    }

    const transport_settings& client::settings() const noexcept
    {
        return m_core->settings;
    }
} // namespace core::net
