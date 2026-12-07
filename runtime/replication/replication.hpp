// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file replication.hpp
 * @brief Replication: a server's scene mirrored to its clients through the
 *        network transport, node by node, for the nodes a
 *        @c replicated component marks
 *        (runtime/replication/replicated_component.hpp).
 *
 * A @ref server_replicator gives each replicated node of its scene a
 * network id and, @ref replication_settings::rate_hz times a second, sends
 * each connected client a snapshot: an unreliable message holding the nodes
 * relevant to that client whose replicated properties changed since the
 * state the client last acknowledged, each written as the values that
 * differ from that state (runtime/replication/replication_codec.hpp). The
 * first entry for a node also says how to make it: as an instance of its
 * prefab (a node spawned from one at run time), or as the node of the same
 * path in the client's scene (a node the level placed), with its owner and
 * authority. A node destroyed, or no longer relevant, is named in every
 * snapshot as removed until one of them is acknowledged.
 *
 * A @ref client_replicator applies the snapshots to its scene: it makes the
 * nodes it has not seen, writes the properties (easing the position and
 * rotation of a node that interpolates over the time between snapshots),
 * makes a dynamic rigidbody kinematic so the server's simulation drives it,
 * removes the nodes named removed, and acknowledges each snapshot with the
 * newest sequence number it applied and a bit mask of the 32 before it.
 *
 * **Bandwidth.** Each snapshot to a client holds at most
 * @ref replication_settings::bytes_per_second / @ref replication_settings::rate_hz
 * bytes (and no more than a message carries). When the changed nodes do
 * not fit, those that waited longest, scaled by their
 * @ref replicated_component::priority, go first and the rest wait for the
 * next one, so what a client receives stays within the bound however many
 * nodes move. A node that did not change costs nothing.
 *
 * **Authority.** A node with @ref replication_authority::owner authority
 * is decided by the client that owns it: that client's replicator sends
 * the node's properties to the server with each acknowledgement, and the
 * server applies them (from the owner only) and sends them on to the
 * others; it no longer sends the node to its owner once the owner has it.
 *
 * **Relevancy.** A node with a @ref replicated_component::relevancy is
 * relevant to a client while it is within that distance of a node the
 * client owns (always, for a client that owns none); a node the client owns
 * always is.
 *
 * Replication messages are told apart from the game's own by their first
 * bytes, and the replicators take them through the transport's message
 * filter (@c core::net::message_filter), so the game's @c receive never
 * sees them. A server or a client has one replicator at a time.
 *
 * The network hub updates the replicators it was given
 * (@c runtime::network_hub::replicate) after its servers and clients, once a
 * frame; what a replicator sends goes out at the next update.
 * A replicator whose scene is unloaded does nothing more (@ref replicator::scene_loaded).
 *
 * **Remote calls** (@ref rpc_call) go each way beside the snapshots, on
 * the channel their caller picks: @ref server_replicator::call to one
 * client or every client, @ref client_replicator::call to the server.
 * The receiver takes them with @ref replicator::receive_call.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <core/export.hpp>
#include <core/math/math.hpp>
#include <core/net/transport.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/reflection.hpp>
#include <runtime/replication/replicated_component.hpp>
#include <runtime/replication/replication_codec.hpp>
#include <runtime/replication/replication_settings.hpp>

namespace runtime
{
    struct node;
    struct scene;
} // namespace runtime

namespace runtime::replication
{
    /** @brief What a replicator has done since it was made. */
    struct replication_stats
    {
        /** @brief Snapshots sent (server, to every client) or applied (client). */
        std::uint64_t snapshots{0};
        /** @brief The bytes of those snapshots, and of the largest one. */
        std::uint64_t snapshot_bytes{0};
        std::size_t largest_snapshot{0};
        /** @brief Node entries written (server) or applied (client), and those written in full. */
        std::uint64_t entries{0};
        std::uint64_t full_entries{0};
        /** @brief Entries a snapshot had no room for, sent in a later one (server). */
        std::uint64_t deferred_entries{0};
        /** @brief Nodes replicated now: given an id (server) or made or matched (client). */
        std::size_t nodes{0};
        /** @brief Snapshots or entries that could not be read or applied, and nodes that could not be made. */
        std::uint64_t rejected{0};
        /** @brief Remote calls sent (one per client a server sent one to) and received. */
        std::uint64_t calls_sent{0};
        std::uint64_t calls_received{0};
    };

    /** @brief The longest name of a remote call, in bytes, and the most arguments it carries. */
    inline constexpr std::size_t max_call_name = 64;
    inline constexpr std::size_t max_call_arguments = 16;

    /**
     * @brief A remote procedure call one side made of the other: a name, the
     *        node it is about (by network id; none for 0) and its arguments.
     *
     * A call goes on the channel its caller chose: reliable (arrives once,
     * in order with the side's other reliable calls and messages) or
     * unreliable (may be lost, newest wins). It names a node by its network
     * id, so a call about a node the receiving side has not made yet (its
     * snapshot still on its way) arrives with the id and no node. What a
     * call may do is for the receiver to decide: a server gets the id of
     * the client that made it (@ref sender) and the node's owner, so it
     * refuses a call about a node the caller does not own when it matters.
     */
    struct rpc_call
    {
        std::string name;
        /** @brief The network id of the node it is about; 0 for none. */
        std::uint32_t node_id{0};
        /** @brief That node on this side; empty when there is none, or this side has not made it. */
        node_handle target;
        std::vector<field_value> arguments;
        /** @brief The id of the client that made it; 0 when the server did. */
        std::uint64_t sender{0};
        core::net::delivery channel{core::net::delivery::reliable};
    };

    /**
     * @brief The value of @p property (see @ref replicated_component::properties)
     *        on @p target, or nothing when it has none: what replication reads.
     */
    ALPHA_API std::optional<field_value> read_property(node& target, std::string_view property);

    /**
     * @brief Writes @p value to @p property of @p target; false when it has no
     *        such property or refused the value. @p services go to the setter.
     */
    ALPHA_API bool
    write_property(node& target, std::string_view property, const field_value& value, const engine_services* services);

    /** @brief What the hub updates: a server's or a client's replicator. */
    class ALPHA_API replicator
    {
    public:
        explicit replicator(scene& world);
        virtual ~replicator() = default;

        replicator(const replicator&) = delete;
        replicator& operator=(const replicator&) = delete;
        replicator(replicator&&) = delete;
        replicator& operator=(replicator&&) = delete;

        /** @brief Reads what arrived, applies or sends what is due at @p time (seconds, the transport's clock). */
        virtual void update(double time) = 0;

        const replication_stats& stats() const noexcept
        {
            return m_stats;
        }

        /**
         * @brief The oldest remote call received and not yet taken, or nothing.
         *        At most 1024 wait; past that the oldest is dropped, with a
         *        warning.
         */
        std::optional<rpc_call> receive_call();

        /**
         * @brief Whether its scene is still loaded. Once it is not, the
         *        replicator does nothing more: it sends nothing and applies
         *        nothing, and its nodes are gone.
         */
        bool scene_loaded() const noexcept;

    protected:
        void queue_call(rpc_call call);

        replication_stats m_stats;
        // The scene, and its root, by which the replicator tells whether the scene is still loaded.
        scene* m_scene;
        node_handle m_root;
        std::deque<rpc_call> m_calls;
        bool m_dropped_calls{false};
    };

    /** @brief The server's side (see the file notes). */
    class ALPHA_API server_replicator final : public replicator
    {
    public:
        /** @brief Replicates the nodes of @p world over @p transport, whose received messages it filters from now on.
         */
        server_replicator(std::shared_ptr<core::net::server> transport,
                          scene& world,
                          replication_settings settings = {});
        ~server_replicator() override;

        server_replicator(const server_replicator&) = delete;
        server_replicator& operator=(const server_replicator&) = delete;
        server_replicator(server_replicator&&) = delete;
        server_replicator& operator=(server_replicator&&) = delete;

        void update(double time) override;

        /** @brief The node of network id @p id, or null. */
        node* find(std::uint32_t id) const;

        const replication_settings& settings() const noexcept
        {
            return m_settings;
        }

        /** @brief The bytes a snapshot may hold: its share of @ref replication_settings::bytes_per_second. */
        std::size_t snapshot_budget() const noexcept;

        /**
         * @brief Calls @p name with @p arguments on the client connected as
         *        @p client, or on every connected client for 0, about
         *        @p target (a node of the scene with a network id; null for
         *        none) on @p channel.
         * @return The clients it was queued for: 0 when the name or the
         *         arguments are not a call's (empty, too long, too many), the
         *         node has no network id yet (it gets one at the next
         *         snapshot), there is no such client, or the call does not fit
         *         its channel.
         */
        int call(std::uint64_t client,
                 node* target,
                 std::string_view name,
                 std::span<const field_value> arguments,
                 core::net::delivery channel = core::net::delivery::reliable);

    private:
        struct entity;
        struct client_view;

        void receive();
        void track_clients();
        void gather();
        void send_snapshots(double elapsed);
        void apply_upstream(client_view& view, byte_reader& in);
        void take_call(const client_view& view, byte_reader& in, core::net::delivery channel);
        void acknowledge(client_view& view, std::uint16_t latest, std::uint32_t mask);
        bool relevant(const entity& item, const client_view& view) const;

        std::shared_ptr<core::net::server> m_transport;
        replication_settings m_settings;
        std::shared_ptr<std::deque<core::net::message>> m_filtered;
        std::unordered_map<std::uint32_t, std::unique_ptr<entity>> m_entities;
        std::vector<std::unique_ptr<client_view>> m_clients;
        std::uint32_t m_next_id{1};
        double m_last_time{-1.0};
        double m_since_snapshot{0.0};
    };

    /** @brief The client's side (see the file notes). */
    class ALPHA_API client_replicator final : public replicator
    {
    public:
        /** @brief Applies to @p world what the server sends over @p transport, whose received messages it filters. */
        client_replicator(std::shared_ptr<core::net::client> transport,
                          scene& world,
                          replication_settings settings = {});
        ~client_replicator() override;

        client_replicator(const client_replicator&) = delete;
        client_replicator& operator=(const client_replicator&) = delete;
        client_replicator(client_replicator&&) = delete;
        client_replicator& operator=(client_replicator&&) = delete;

        void update(double time) override;

        /** @brief The node of network id @p id, or null. */
        node* find(std::uint32_t id) const;

        /** @brief The newest snapshot applied (its sequence number), or nothing yet. */
        std::optional<std::uint16_t> latest_snapshot() const noexcept;

        /**
         * @brief Makes the nodes spawned from a prefab from now on under
         *        @p parent (a node of the scene), the scene's root for null or
         *        once @p parent is destroyed. Their replicated position is
         *        their local one, so a parent away from the origin shows the
         *        server's world moved by its pose: what one process playing
         *        both sides keeps the two worlds apart with.
         */
        void set_spawn_parent(node* parent);

        /**
         * @brief Calls @p name with @p arguments on the server, about
         *        @p target (a node the server replicates here; null for none)
         *        on @p channel.
         * @return false (nothing sent) as @ref server_replicator::call, or
         *         when the client is not connected.
         */
        bool call(node* target,
                  std::string_view name,
                  std::span<const field_value> arguments,
                  core::net::delivery channel = core::net::delivery::reliable);

    private:
        struct entity;

        void apply_snapshot(std::span<const std::byte> payload, double time);
        void take_call(std::span<const std::byte> payload, core::net::delivery channel);
        bool apply_entry(std::uint32_t id, byte_reader& in, std::uint16_t sequence, double time);
        entity* make(std::uint32_t id,
                     std::uint8_t kind,
                     const std::string& key,
                     std::uint64_t owner,
                     replication_authority authority);
        void remove(std::uint32_t id, bool destroyed);
        void interpolate(double time);
        void send_update();

        std::shared_ptr<core::net::client> m_transport;
        replication_settings m_settings;
        std::shared_ptr<std::deque<core::net::message>> m_filtered;
        std::unordered_map<std::uint32_t, std::unique_ptr<entity>> m_entities;
        std::optional<std::uint16_t> m_latest;
        node_handle m_spawn_parent;
        std::uint32_t m_received_mask{0};
        std::uint16_t m_upstream_sequence{0};
        double m_since_upstream{0.0};
        double m_last_time{-1.0};
        bool m_acknowledge{false};
    };

    /** @brief Whether @p payload is a replication message (by its first bytes). */
    ALPHA_API bool is_replication_message(std::span<const std::byte> payload) noexcept;
} // namespace runtime::replication
