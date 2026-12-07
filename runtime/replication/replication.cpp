// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/replication/replication.hpp>

#include <algorithm>
#include <cmath>
#include <span>
#include <typeindex>
#include <unordered_set>
#include <utility>

#include <core/log.hpp>
#include <runtime/behavior.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/prefab_instance_component.hpp>
#include <runtime/node.hpp>
#include <runtime/save_game.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_serializer.hpp>

namespace runtime::replication
{
    namespace
    {
        // Every replication message starts with these two bytes, then its kind.
        constexpr std::uint8_t k_magic_first = 0xFE;
        constexpr std::uint8_t k_magic_second = 0xA1;
        constexpr std::uint8_t k_snapshot = 1;
        constexpr std::uint8_t k_client_update = 2;
        constexpr std::uint8_t k_call = 3;
        // The calls that wait for a receive_call before the oldest is dropped.
        constexpr std::size_t k_max_waiting_calls = 1024;

        // An entry's flags: it carries how to make the node; its values are a delta against a baseline.
        constexpr std::uint8_t k_flag_spawn = 1;
        constexpr std::uint8_t k_flag_baseline = 2;

        // How a client makes a node: the node of the same path in its scene, or an instance of a prefab.
        constexpr std::uint8_t k_kind_path = 0;
        constexpr std::uint8_t k_kind_prefab = 1;

        // The snapshots a server remembers per client, to apply their acknowledgements.
        constexpr std::size_t k_history = 64;
        // How far back (in snapshots) a baseline may be. A client keeps more of each node's states than
        // this, so it always has the baseline a delta names.
        constexpr int k_baseline_window = 32;
        constexpr std::size_t k_client_history = 2 * k_baseline_window;
        // The most a snapshot holds, under the transport's inline capacity with room for the header.
        constexpr std::size_t k_max_snapshot = 1000;
        // The longest a client eases a node from one snapshot to the next.
        constexpr double k_max_interpolation = 0.25;

        void write_header(byte_writer& out, std::uint8_t kind)
        {
            out.u8(k_magic_first);
            out.u8(k_magic_second);
            out.u8(kind);
        }

        std::size_t varint_size(std::uint64_t value)
        {
            std::size_t size = 1;
            while (value >= 0x80)
            {
                value >>= 7;
                ++size;
            }
            return size;
        }

        // The component or behaviour of @p target that @p type_name names, with its type.
        std::pair<const type_info*, void*> object_of(node& target, std::string_view type_name)
        {
            if (type_name == "script")
            {
                type_name = "lua_behavior";
            }
            const type_info* info = default_type_registry().find(type_name);
            if (info == nullptr)
            {
                return {nullptr, nullptr};
            }
            if (info->category == type_category::component)
            {
                return {info, info->find ? info->find(target) : nullptr};
            }
            if (info->category == type_category::behavior)
            {
                if (const behavior_component* holder = target.get_component<behavior_component>())
                {
                    for (std::size_t i = 0; i < holder->size(); ++i)
                    {
                        behavior* logic = holder->at(i);
                        if (logic != nullptr && default_type_registry().find(std::type_index{typeid(*logic)}) == info)
                        {
                            return {info, dynamic_cast<void*>(logic)};
                        }
                    }
                }
            }
            return {info, nullptr};
        }

        // The field @p name of @p object (its type's own, or one of its instance fields).
        std::optional<field_info> field_of(const type_info& info, const void* object, std::string_view name)
        {
            if (const field_info* own = info.find_field(name))
            {
                if (own->get && own->applies_to(object))
                {
                    return *own;
                }
                return std::nullopt;
            }
            for (field_info& extra : info.extra_fields(object))
            {
                if (extra.name == name && extra.get)
                {
                    return std::move(extra);
                }
            }
            return std::nullopt;
        }

        bool apply_rotation(node& target, const field_value& value)
        {
            if (const auto* rotation = std::get_if<core::math::quat>(&value))
            {
                target.transform.set_quaternion(*rotation);
                return true;
            }
            return false;
        }

        bool apply_vec3(const field_value& value, core::math::vec3& out)
        {
            if (const auto* vector = std::get_if<core::math::vec3>(&value))
            {
                out = *vector;
                return true;
            }
            return false;
        }

        // The rigidbody type value that names a kinematic body, when the build has rigidbodies.
        std::optional<std::int64_t> kinematic_body_value()
        {
            const type_info* body = default_type_registry().find(std::string_view{"rigidbody"});
            const field_info* type = body != nullptr ? body->find_field("type") : nullptr;
            if (type == nullptr)
            {
                return std::nullopt;
            }
            for (const enum_entry& entry : type->enumerators)
            {
                if (entry.name == "kinematic")
                {
                    return entry.value;
                }
            }
            return std::nullopt;
        }

        // Makes a dynamic rigidbody on @p target kinematic, so what replication writes drives it.
        void make_kinematic(node& target, const engine_services* services)
        {
            const std::optional<std::int64_t> kinematic = kinematic_body_value();
            const std::optional<field_value> current = read_property(target, "rigidbody.type");
            if (!kinematic || !current)
            {
                return;
            }
            const type_info* body = default_type_registry().find(std::string_view{"rigidbody"});
            const field_info* type = body->find_field("type");
            for (const enum_entry& entry : type->enumerators)
            {
                if (entry.name == "dynamic" && std::get_if<std::int64_t>(&*current) != nullptr &&
                    std::get<std::int64_t>(*current) == entry.value)
                {
                    write_property(target, "rigidbody.type", field_value{*kinematic}, services);
                }
            }
        }

        // The node under @p world whose save key is @p key, or null.
        node* find_by_key(scene& world, const std::string& key)
        {
            for (const scene::level_node& placed : world.level_nodes())
            {
                if (placed.key == key)
                {
                    if (node* found = placed.node.get())
                    {
                        return found;
                    }
                }
            }
            std::vector<node*> pending{world.root.children().begin(), world.root.children().end()};
            while (!pending.empty())
            {
                node* current = pending.back();
                pending.pop_back();
                if (current == nullptr)
                {
                    continue;
                }
                if (save_key_of(*current) == key)
                {
                    return current;
                }
                pending.insert(pending.end(), current->children().begin(), current->children().end());
            }
            return nullptr;
        }

        // Writes a remote call: its node's id, its name and its arguments. False when it is not one.
        bool encode_call(byte_writer& out,
                         std::uint32_t node_id,
                         std::string_view name,
                         std::span<const field_value> arguments)
        {
            if (name.empty() || name.size() > max_call_name || arguments.size() > max_call_arguments)
            {
                return false;
            }
            write_header(out, k_call);
            out.varint(node_id);
            out.text(name);
            out.varint(arguments.size());
            for (const field_value& argument : arguments)
            {
                encode_value(out, argument);
            }
            return true;
        }

        // Reads what encode_call wrote (after the header); nothing when the bytes are not a call.
        std::optional<rpc_call> decode_call(byte_reader& in)
        {
            rpc_call call;
            std::uint64_t node_id = 0;
            std::uint64_t count = 0;
            if (!in.varint(node_id) || node_id > 0xFFFFFFFFu || !in.text(call.name) || call.name.empty() ||
                call.name.size() > max_call_name || !in.varint(count) || count > max_call_arguments)
            {
                return std::nullopt;
            }
            call.node_id = static_cast<std::uint32_t>(node_id);
            call.arguments.reserve(static_cast<std::size_t>(count));
            for (std::uint64_t i = 0; i < count; ++i)
            {
                std::optional<field_value> argument = decode_value(in);
                if (!argument)
                {
                    return std::nullopt;
                }
                call.arguments.push_back(std::move(*argument));
            }
            if (!in.done())
            {
                return std::nullopt;
            }
            return call;
        }

        // The message kind of a replication message (its third byte).
        std::uint8_t kind_of(std::span<const std::byte> payload) noexcept
        {
            return payload.size() >= 3 ? static_cast<std::uint8_t>(payload[2]) : 0;
        }

        // The messages @p data starts like a replication message of.
        bool starts_replication(std::span<const std::byte> data) noexcept
        {
            return data.size() >= 3 && static_cast<std::uint8_t>(data[0]) == k_magic_first &&
                   static_cast<std::uint8_t>(data[1]) == k_magic_second;
        }
    } // namespace

    bool is_replication_message(std::span<const std::byte> payload) noexcept
    {
        return starts_replication(payload);
    }

    std::optional<field_value> read_property(node& target, std::string_view property)
    {
        if (property == "position")
        {
            return field_value{target.transform.get_position()};
        }
        if (property == "rotation")
        {
            return field_value{target.transform.get_quaternion()};
        }
        if (property == "scale")
        {
            return field_value{target.transform.get_scale()};
        }
        if (property == "active")
        {
            return field_value{target.is_active()};
        }
        const std::size_t dot = property.find('.');
        if (dot == std::string_view::npos)
        {
            return std::nullopt;
        }
        const auto [info, object] = object_of(target, property.substr(0, dot));
        if (info == nullptr || object == nullptr)
        {
            return std::nullopt;
        }
        const std::optional<field_info> field = field_of(*info, object, property.substr(dot + 1));
        if (!field)
        {
            return std::nullopt;
        }
        return field->get(object);
    }

    bool
    write_property(node& target, std::string_view property, const field_value& value, const engine_services* services)
    {
        core::math::vec3 vector{};
        if (property == "position")
        {
            if (!apply_vec3(value, vector))
            {
                return false;
            }
            target.transform.set_position(vector);
            return true;
        }
        if (property == "rotation")
        {
            return apply_rotation(target, value);
        }
        if (property == "scale")
        {
            if (!apply_vec3(value, vector))
            {
                return false;
            }
            target.transform.set_scale(vector);
            return true;
        }
        if (property == "active")
        {
            const bool* active = std::get_if<bool>(&value);
            if (active == nullptr)
            {
                return false;
            }
            if (target.is_active() != *active)
            {
                target.set_active(*active);
            }
            return true;
        }
        const std::size_t dot = property.find('.');
        if (dot == std::string_view::npos)
        {
            return false;
        }
        const auto [info, object] = object_of(target, property.substr(0, dot));
        if (info == nullptr || object == nullptr)
        {
            return false;
        }
        const std::optional<field_info> field = field_of(*info, object, property.substr(dot + 1));
        if (!field || !field->set)
        {
            return false;
        }
        // Writing an unchanged value can have side effects (a rigidbody's type rebuilds its body).
        if (same_value(field->get(object), value))
        {
            return true;
        }
        return field->set(object, value, services);
    }

    // ---------------------------------------------------------------- both

    replicator::replicator(scene& world) : m_scene{&world}, m_root{world.root.handle()} {}

    bool replicator::scene_loaded() const noexcept
    {
        const node* root = m_root.get();
        return root != nullptr && root->scene() == m_scene;
    }

    std::optional<rpc_call> replicator::receive_call()
    {
        if (m_calls.empty())
        {
            return std::nullopt;
        }
        rpc_call next = std::move(m_calls.front());
        m_calls.pop_front();
        return next;
    }

    void replicator::queue_call(rpc_call call)
    {
        ++m_stats.calls_received;
        if (m_calls.size() >= k_max_waiting_calls)
        {
            m_calls.pop_front();
            if (!m_dropped_calls)
            {
                LOG_WRN("replication: more than %zu remote calls wait; the oldest are dropped", k_max_waiting_calls);
                m_dropped_calls = true;
            }
        }
        m_calls.push_back(std::move(call));
    }

    // ---------------------------------------------------------------- server

    struct server_replicator::entity
    {
        std::uint32_t id{0};
        node_handle target;
        std::vector<std::string> properties;
        std::uint8_t kind{k_kind_path};
        std::string key;
        std::uint64_t owner{0};
        replication_authority authority{replication_authority::server};
        float priority{1.0f};
        float relevancy{0.0f};
        bool interpolate{true};
        entity_state state;
        bool seen{false};
    };

    struct server_replicator::client_view
    {
        // What the server knows a client holds of one node.
        struct node_view
        {
            // The client acknowledged a snapshot that made the node, so it has it.
            bool known{false};
            // Sent since it last became relevant.
            bool sent{false};
            std::optional<std::uint16_t> baseline_sequence;
            entity_state baseline;
            // Acknowledgements of snapshots before this one say nothing of the node any more.
            std::uint16_t since{0};
            float waiting{0.0f};
        };

        // What one snapshot sent: each node's state and the removals.
        struct record
        {
            std::uint16_t sequence{0};
            bool acknowledged{false};
            std::vector<std::pair<std::uint32_t, entity_state>> states;
            std::vector<std::uint32_t> removals;
        };

        int peer{-1};
        std::uint64_t client_id{0};
        std::uint16_t next_sequence{0};
        std::unordered_map<std::uint32_t, node_view> nodes;
        // Nodes to name as removed until a snapshot naming them is acknowledged; true when destroyed.
        std::unordered_map<std::uint32_t, bool> removals;
        std::deque<record> history;
        std::optional<std::uint16_t> upstream;
    };

    server_replicator::server_replicator(std::shared_ptr<core::net::server> transport,
                                         scene& world,
                                         replication_settings settings)
        : replicator{world}, m_transport{std::move(transport)}, m_settings{settings},
          m_filtered{std::make_shared<std::deque<core::net::message>>()}
    {
        if (m_settings.rate_hz <= 0.0f)
        {
            m_settings.rate_hz = 20.0f;
        }
        if (m_transport != nullptr)
        {
            m_transport->set_message_filter(
                [inbox = m_filtered](core::net::message& received)
                {
                    if (!starts_replication(received.payload))
                    {
                        return false;
                    }
                    inbox->push_back(std::move(received));
                    return true;
                });
        }
    }

    server_replicator::~server_replicator()
    {
        if (m_transport != nullptr)
        {
            m_transport->set_message_filter({});
        }
    }

    node* server_replicator::find(std::uint32_t id) const
    {
        const auto found = m_entities.find(id);
        return found != m_entities.end() ? found->second->target.get() : nullptr;
    }

    std::size_t server_replicator::snapshot_budget() const noexcept
    {
        const double share = static_cast<double>(std::max(m_settings.bytes_per_second, 0)) / m_settings.rate_hz;
        return std::clamp(static_cast<std::size_t>(share), std::size_t{64}, k_max_snapshot);
    }

    void server_replicator::update(double time)
    {
        const double elapsed = m_last_time < 0.0 ? 0.0 : std::max(time - m_last_time, 0.0);
        m_last_time = time;
        if (m_transport == nullptr || !m_transport->running() || !scene_loaded())
        {
            m_filtered->clear();
            m_entities.clear();
            m_stats.nodes = 0;
            return;
        }
        track_clients();
        receive();
        const double interval = 1.0 / m_settings.rate_hz;
        m_since_snapshot += elapsed;
        if (m_stats.snapshots > 0 && m_since_snapshot < interval)
        {
            return;
        }
        m_since_snapshot = m_since_snapshot >= 2.0 * interval ? 0.0 : std::max(m_since_snapshot - interval, 0.0);
        gather();
        send_snapshots(interval);
    }

    void server_replicator::track_clients()
    {
        const int slots = m_transport->settings().max_clients;
        std::erase_if(m_clients,
                      [this](const std::unique_ptr<client_view>& view) {
                          return !m_transport->connected(view->peer) ||
                                 m_transport->client_id(view->peer) != view->client_id;
                      });
        for (int peer = 0; peer < slots; ++peer)
        {
            if (!m_transport->connected(peer))
            {
                continue;
            }
            const bool tracked =
                std::any_of(m_clients.begin(),
                            m_clients.end(),
                            [peer](const std::unique_ptr<client_view>& view) { return view->peer == peer; });
            if (!tracked)
            {
                auto view = std::make_unique<client_view>();
                view->peer = peer;
                view->client_id = m_transport->client_id(peer);
                m_clients.push_back(std::move(view));
            }
        }
    }

    void server_replicator::receive()
    {
        while (!m_filtered->empty())
        {
            const core::net::message received = std::move(m_filtered->front());
            m_filtered->pop_front();
            const auto view = std::find_if(m_clients.begin(),
                                           m_clients.end(),
                                           [&received](const std::unique_ptr<client_view>& candidate)
                                           { return candidate->peer == received.peer; });
            if (view == m_clients.end())
            {
                continue;
            }
            byte_reader in{received.payload};
            std::uint8_t ignored = 0;
            std::uint8_t kind = 0;
            in.u8(ignored);
            in.u8(ignored);
            in.u8(kind);
            if (kind == k_call)
            {
                take_call(**view, in, received.channel);
                continue;
            }
            std::uint8_t has_ack = 0;
            if (kind != k_client_update || !in.u8(has_ack))
            {
                ++m_stats.rejected;
                continue;
            }
            if (has_ack != 0)
            {
                std::uint16_t latest = 0;
                std::uint32_t mask = 0;
                if (!in.u16(latest) || !in.u32(mask))
                {
                    ++m_stats.rejected;
                    continue;
                }
                acknowledge(**view, latest, mask);
            }
            apply_upstream(**view, in);
        }
    }

    void server_replicator::take_call(const client_view& view, byte_reader& in, core::net::delivery channel)
    {
        std::optional<rpc_call> call = decode_call(in);
        if (!call)
        {
            ++m_stats.rejected;
            return;
        }
        call->sender = view.client_id;
        call->channel = channel;
        if (node* target = find(call->node_id))
        {
            call->target = target->handle();
        }
        queue_call(std::move(*call));
    }

    int server_replicator::call(std::uint64_t client,
                                node* target,
                                std::string_view name,
                                std::span<const field_value> arguments,
                                core::net::delivery channel)
    {
        if (m_transport == nullptr || !m_transport->running())
        {
            return 0;
        }
        std::uint32_t node_id = 0;
        if (target != nullptr)
        {
            const replicated_component* component = target->get_component<replicated_component>();
            node_id = component != nullptr ? component->network_id : 0;
            if (node_id == 0 || find(node_id) != target)
            {
                LOG_WRN("replication: the call '%.*s' is about a node with no network id yet",
                        static_cast<int>(name.size()),
                        name.data());
                return 0;
            }
        }
        byte_writer out;
        if (!encode_call(out, node_id, name, arguments))
        {
            LOG_WRN("replication: '%.*s' is not a remote call: a name of 1 to %zu bytes and at most %zu arguments",
                    static_cast<int>(std::min(name.size(), max_call_name)),
                    name.data(),
                    max_call_name,
                    max_call_arguments);
            return 0;
        }
        int sent = 0;
        if (client == 0)
        {
            sent = m_transport->broadcast(channel, out.data());
        }
        else
        {
            for (int peer = 0; peer < m_transport->settings().max_clients; ++peer)
            {
                if (m_transport->connected(peer) && m_transport->client_id(peer) == client)
                {
                    sent = m_transport->send(peer, channel, out.data()) ? 1 : 0;
                    break;
                }
            }
        }
        m_stats.calls_sent += static_cast<std::uint64_t>(sent);
        return sent;
    }

    void server_replicator::acknowledge(client_view& view, std::uint16_t latest, std::uint32_t mask)
    {
        for (client_view::record& sent : view.history)
        {
            if (sent.acknowledged)
            {
                continue;
            }
            const int age = sequence_difference(latest, sent.sequence);
            const bool received = age == 0 || (age > 0 && age <= 32 && (mask & (1u << (age - 1))) != 0);
            if (!received)
            {
                continue;
            }
            sent.acknowledged = true;
            for (auto& [id, state] : sent.states)
            {
                const auto found = view.nodes.find(id);
                if (found == view.nodes.end() || sequence_difference(sent.sequence, found->second.since) < 0)
                {
                    continue;
                }
                client_view::node_view& known = found->second;
                if (!known.baseline_sequence || sequence_difference(sent.sequence, *known.baseline_sequence) > 0)
                {
                    known.baseline_sequence = sent.sequence;
                    known.baseline = state;
                    known.known = true;
                }
            }
            for (const std::uint32_t id : sent.removals)
            {
                const auto node_view = view.nodes.find(id);
                if (node_view == view.nodes.end() || !node_view->second.sent)
                {
                    view.removals.erase(id);
                }
            }
        }
    }

    void server_replicator::apply_upstream(client_view& view, byte_reader& in)
    {
        std::uint16_t sequence = 0;
        std::uint64_t count = 0;
        if (!in.u16(sequence) || !in.varint(count))
        {
            ++m_stats.rejected;
            return;
        }
        if (view.upstream && sequence_difference(sequence, *view.upstream) <= 0)
        {
            return;
        }
        view.upstream = sequence;
        byte_reader& entries = in;
        for (std::uint64_t i = 0; i < count; ++i)
        {
            std::uint64_t id = 0;
            std::uint64_t length = 0;
            if (!entries.varint(id) || !entries.varint(length) || length > entries.remaining())
            {
                ++m_stats.rejected;
                return;
            }
            byte_reader body{entries.take_span(static_cast<std::size_t>(length))};
            const auto found = m_entities.find(static_cast<std::uint32_t>(id));
            if (found == m_entities.end())
            {
                continue;
            }
            const entity& item = *found->second;
            node* target = item.target.get();
            // Only the owner decides a node of owner authority; anything else is refused.
            if (target == nullptr || item.authority != replication_authority::owner || item.owner != view.client_id)
            {
                ++m_stats.rejected;
                continue;
            }
            const std::optional<entity_state> state = decode_delta(body, nullptr);
            if (!state || state->size() != item.properties.size())
            {
                ++m_stats.rejected;
                continue;
            }
            for (std::size_t p = 0; p < item.properties.size(); ++p)
            {
                write_property(*target, item.properties[p], (*state)[p], m_scene->services());
            }
        }
    }

    void server_replicator::gather()
    {
        for (auto& [id, item] : m_entities)
        {
            item->seen = false;
        }
        std::unordered_set<const node*> level;
        bool level_listed = false;
        std::vector<std::pair<node*, replicated_component*>> marked;
        m_scene->each<replicated_component>([&marked](node& owner, replicated_component& component)
                                            { marked.emplace_back(&owner, &component); });
        for (auto [owner, component] : marked)
        {
            if (owner->is_destroy_pending())
            {
                continue;
            }
            auto found = m_entities.find(component->network_id);
            if (component->network_id == 0 || found == m_entities.end() || found->second->target.get() != owner)
            {
                if (!level_listed)
                {
                    for (const scene::level_node& placed : m_scene->level_nodes())
                    {
                        level.insert(placed.node.get());
                    }
                    level_listed = true;
                }
                auto made = std::make_unique<entity>();
                made->id = m_next_id++;
                made->target = owner->handle();
                made->properties = component->property_names();
                const prefab_instance_component* prefab = owner->get_component<prefab_instance_component>();
                if (prefab != nullptr && !prefab->reference.empty() && !level.contains(owner))
                {
                    made->kind = k_kind_prefab;
                    made->key = prefab->reference;
                }
                else
                {
                    made->kind = k_kind_path;
                    made->key = save_key_of(*owner);
                }
                component->network_id = made->id;
                found = m_entities.emplace(made->id, std::move(made)).first;
            }
            entity& item = *found->second;
            item.seen = true;
            item.owner = component->owner;
            item.authority = component->authority;
            item.priority = std::max(component->priority, 0.0f);
            item.relevancy = component->relevancy;
            item.interpolate = component->interpolate;
            item.state.resize(item.properties.size(), field_value{false});
            for (std::size_t p = 0; p < item.properties.size(); ++p)
            {
                if (std::optional<field_value> value = read_property(*owner, item.properties[p]))
                {
                    item.state[p] = std::move(*value);
                }
            }
        }
        for (auto it = m_entities.begin(); it != m_entities.end();)
        {
            if (it->second->seen)
            {
                ++it;
                continue;
            }
            for (const std::unique_ptr<client_view>& view : m_clients)
            {
                const auto known = view->nodes.find(it->first);
                if (known != view->nodes.end())
                {
                    if (known->second.sent)
                    {
                        view->removals[it->first] = true;
                    }
                    view->nodes.erase(known);
                }
            }
            it = m_entities.erase(it);
        }
        m_stats.nodes = m_entities.size();
    }

    bool server_replicator::relevant(const entity& item, const client_view& view) const
    {
        if (item.owner == view.client_id || item.relevancy <= 0.0f)
        {
            return true;
        }
        node* target = item.target.get();
        if (target == nullptr)
        {
            return false;
        }
        const core::math::vec3 position = target->world_position();
        bool owns_any = false;
        for (const auto& [id, other] : m_entities)
        {
            if (other->owner != view.client_id)
            {
                continue;
            }
            node* viewpoint = other->target.get();
            if (viewpoint == nullptr)
            {
                continue;
            }
            owns_any = true;
            if (core::math::distance(viewpoint->world_position(), position) <= item.relevancy)
            {
                return true;
            }
        }
        return !owns_any;
    }

    void server_replicator::send_snapshots(double elapsed)
    {
        const std::size_t budget = snapshot_budget();
        for (const std::unique_ptr<client_view>& view_pointer : m_clients)
        {
            client_view& view = *view_pointer;
            const std::uint16_t sequence = view.next_sequence;

            // The nodes due: relevant ones the client lacks or holds an older state of, longest waiting first.
            std::vector<std::pair<float, entity*>> due;
            for (auto& [id, item_pointer] : m_entities)
            {
                entity& item = *item_pointer;
                client_view::node_view& known = view.nodes[id];
                if (!relevant(item, view))
                {
                    if (known.sent)
                    {
                        view.removals[id] = false;
                    }
                    known = client_view::node_view{};
                    known.since = sequence;
                    continue;
                }
                if (known.sent)
                {
                    view.removals.erase(id);
                }
                if (known.baseline_sequence &&
                    sequence_difference(sequence, *known.baseline_sequence) >= k_baseline_window)
                {
                    known.baseline_sequence.reset();
                }
                const bool mine = item.authority == replication_authority::owner && item.owner == view.client_id;
                if (known.known && mine)
                {
                    continue;
                }
                bool changed = !known.known || !known.baseline_sequence || known.baseline.size() != item.state.size();
                for (std::size_t p = 0; !changed && p < item.state.size(); ++p)
                {
                    changed = !same_value(known.baseline[p], item.state[p]);
                }
                if (!changed)
                {
                    known.waiting = 0.0f;
                    continue;
                }
                known.waiting += std::max(item.priority, 0.001f) * static_cast<float>(elapsed);
                due.emplace_back(known.waiting, &item);
            }
            if (due.empty() && view.removals.empty())
            {
                continue;
            }
            std::stable_sort(due.begin(), due.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

            byte_writer out;
            write_header(out, k_snapshot);
            out.u16(sequence);
            client_view::record sent;
            sent.sequence = sequence;
            out.varint(view.removals.size());
            for (const auto& [id, destroyed] : view.removals)
            {
                out.varint(id);
                out.u8(destroyed ? 1 : 0);
                sent.removals.push_back(id);
            }

            byte_writer entries;
            std::uint64_t written = 0;
            for (const auto& [waiting, item] : due)
            {
                client_view::node_view& known = view.nodes[item->id];
                byte_writer body;
                std::uint8_t flags = 0;
                const bool spawn = !known.known;
                const bool delta = known.known && known.baseline_sequence.has_value();
                flags |= spawn ? k_flag_spawn : 0;
                flags |= delta ? k_flag_baseline : 0;
                body.u8(flags);
                if (spawn)
                {
                    body.u8(item->kind);
                    body.text(item->key);
                    body.varint(item->owner);
                    body.u8(static_cast<std::uint8_t>(item->authority));
                    body.u8(item->interpolate ? 1 : 0);
                }
                if (delta)
                {
                    body.u16(*known.baseline_sequence);
                }
                encode_delta(body, delta ? &known.baseline : nullptr, item->state);
                const std::size_t entry_size = varint_size(item->id) + varint_size(body.size()) + body.size();
                // The entry count's varint takes at most three bytes for what fits in a snapshot.
                if (out.size() + 3 + entries.size() + entry_size > budget)
                {
                    ++m_stats.deferred_entries;
                    continue;
                }
                entries.varint(item->id);
                entries.varint(body.size());
                entries.bytes(body.data());
                sent.states.emplace_back(item->id, item->state);
                known.sent = true;
                known.waiting = 0.0f;
                ++written;
                ++m_stats.entries;
                m_stats.full_entries += delta ? 0 : 1;
            }
            if (written == 0 && sent.removals.empty())
            {
                continue;
            }
            out.varint(written);
            out.bytes(entries.data());
            if (!m_transport->send(view.peer, core::net::delivery::unreliable, out.data()))
            {
                continue;
            }
            view.next_sequence = static_cast<std::uint16_t>(sequence + 1);
            ++m_stats.snapshots;
            m_stats.snapshot_bytes += out.size();
            m_stats.largest_snapshot = std::max(m_stats.largest_snapshot, out.size());
            view.history.push_back(std::move(sent));
            while (view.history.size() > k_history)
            {
                view.history.pop_front();
            }
        }
    }

    // ---------------------------------------------------------------- client

    struct client_replicator::entity
    {
        std::uint32_t id{0};
        node_handle target;
        std::vector<std::string> properties;
        std::uint8_t kind{k_kind_path};
        std::uint64_t owner{0};
        replication_authority authority{replication_authority::server};
        bool interpolate{true};
        bool applied{false};
        // The states of the snapshots that carried the node, newest last: the baselines a delta names.
        std::deque<std::pair<std::uint16_t, entity_state>> history;
        // Where the position and rotation are among the properties, if they are.
        std::optional<std::size_t> position_index;
        std::optional<std::size_t> rotation_index;
        // The ease under way: from where the node was to where the last snapshot put it.
        core::math::vec3 from_position{0.0f};
        core::math::vec3 to_position{0.0f};
        core::math::quat from_rotation{1.0f, 0.0f, 0.0f, 0.0f};
        core::math::quat to_rotation{1.0f, 0.0f, 0.0f, 0.0f};
        double ease_start{0.0};
        double ease_duration{0.0};
        double last_snapshot{-1.0};
        bool easing{false};
    };

    client_replicator::client_replicator(std::shared_ptr<core::net::client> transport,
                                         scene& world,
                                         replication_settings settings)
        : replicator{world}, m_transport{std::move(transport)}, m_settings{settings},
          m_filtered{std::make_shared<std::deque<core::net::message>>()}
    {
        if (m_settings.rate_hz <= 0.0f)
        {
            m_settings.rate_hz = 20.0f;
        }
        if (m_transport != nullptr)
        {
            m_transport->set_message_filter(
                [inbox = m_filtered](core::net::message& received)
                {
                    if (!starts_replication(received.payload))
                    {
                        return false;
                    }
                    inbox->push_back(std::move(received));
                    return true;
                });
        }
    }

    client_replicator::~client_replicator()
    {
        if (m_transport != nullptr)
        {
            m_transport->set_message_filter({});
        }
    }

    node* client_replicator::find(std::uint32_t id) const
    {
        const auto found = m_entities.find(id);
        return found != m_entities.end() ? found->second->target.get() : nullptr;
    }

    std::optional<std::uint16_t> client_replicator::latest_snapshot() const noexcept
    {
        return m_latest;
    }

    void client_replicator::set_spawn_parent(node* parent)
    {
        m_spawn_parent = parent != nullptr ? parent->handle() : node_handle{};
    }

    void client_replicator::update(double time)
    {
        const double elapsed = m_last_time < 0.0 ? 0.0 : std::max(time - m_last_time, 0.0);
        m_last_time = time;
        while (!m_filtered->empty())
        {
            const core::net::message received = std::move(m_filtered->front());
            m_filtered->pop_front();
            if (!scene_loaded())
            {
                continue;
            }
            if (kind_of(received.payload) == k_call)
            {
                take_call(received.payload, received.channel);
            }
            else
            {
                apply_snapshot(received.payload, time);
            }
        }
        if (!scene_loaded())
        {
            m_entities.clear();
            m_stats.nodes = 0;
            return;
        }
        interpolate(time);
        if (m_transport == nullptr || m_transport->status() != core::net::client::state::connected)
        {
            return;
        }
        m_since_upstream += elapsed;
        const double interval = 1.0 / m_settings.rate_hz;
        if (m_acknowledge || m_since_upstream >= interval)
        {
            send_update();
            m_since_upstream = 0.0;
            m_acknowledge = false;
        }
    }

    void client_replicator::take_call(std::span<const std::byte> payload, core::net::delivery channel)
    {
        byte_reader in{payload.subspan(3)};
        std::optional<rpc_call> call = decode_call(in);
        if (!call)
        {
            ++m_stats.rejected;
            return;
        }
        call->channel = channel;
        if (node* target = find(call->node_id))
        {
            call->target = target->handle();
        }
        queue_call(std::move(*call));
    }

    bool client_replicator::call(node* target,
                                 std::string_view name,
                                 std::span<const field_value> arguments,
                                 core::net::delivery channel)
    {
        if (m_transport == nullptr || m_transport->status() != core::net::client::state::connected)
        {
            return false;
        }
        std::uint32_t node_id = 0;
        if (target != nullptr)
        {
            const replicated_component* component = target->get_component<replicated_component>();
            node_id = component != nullptr ? component->network_id : 0;
            if (node_id == 0 || find(node_id) != target)
            {
                LOG_WRN("replication: the call '%.*s' is about a node the server does not replicate here",
                        static_cast<int>(name.size()),
                        name.data());
                return false;
            }
        }
        byte_writer out;
        if (!encode_call(out, node_id, name, arguments))
        {
            LOG_WRN("replication: '%.*s' is not a remote call: a name of 1 to %zu bytes and at most %zu arguments",
                    static_cast<int>(std::min(name.size(), max_call_name)),
                    name.data(),
                    max_call_name,
                    max_call_arguments);
            return false;
        }
        if (!m_transport->send(channel, out.data()))
        {
            return false;
        }
        ++m_stats.calls_sent;
        return true;
    }

    void client_replicator::apply_snapshot(std::span<const std::byte> payload, double time)
    {
        byte_reader in{payload};
        std::uint8_t ignored = 0;
        std::uint8_t kind = 0;
        std::uint16_t sequence = 0;
        in.u8(ignored);
        in.u8(ignored);
        if (!in.u8(kind) || kind != k_snapshot || !in.u16(sequence))
        {
            ++m_stats.rejected;
            return;
        }
        // An older snapshot than one applied says nothing newer; unreliable messages may come out of order.
        if (m_latest && sequence_difference(sequence, *m_latest) <= 0)
        {
            return;
        }
        std::uint64_t removed = 0;
        if (!in.varint(removed))
        {
            ++m_stats.rejected;
            return;
        }
        for (std::uint64_t i = 0; i < removed; ++i)
        {
            std::uint64_t id = 0;
            std::uint8_t destroyed = 0;
            if (!in.varint(id) || !in.u8(destroyed))
            {
                ++m_stats.rejected;
                return;
            }
            remove(static_cast<std::uint32_t>(id), destroyed != 0);
        }
        std::uint64_t count = 0;
        if (!in.varint(count))
        {
            ++m_stats.rejected;
            return;
        }
        for (std::uint64_t i = 0; i < count; ++i)
        {
            std::uint64_t id = 0;
            std::uint64_t length = 0;
            if (!in.varint(id) || !in.varint(length) || length > in.remaining())
            {
                ++m_stats.rejected;
                return;
            }
            byte_reader body{in.take_span(static_cast<std::size_t>(length))};
            if (!apply_entry(static_cast<std::uint32_t>(id), body, sequence, time))
            {
                ++m_stats.rejected;
            }
            ++m_stats.entries;
        }

        if (m_latest)
        {
            const int age = sequence_difference(sequence, *m_latest);
            m_received_mask = age > 32 ? 0u : ((age == 32 ? 0u : m_received_mask << age) | (1u << (age - 1)));
        }
        m_latest = sequence;
        m_acknowledge = true;
        ++m_stats.snapshots;
        m_stats.snapshot_bytes += payload.size();
        m_stats.largest_snapshot = std::max(m_stats.largest_snapshot, payload.size());
        m_stats.nodes = m_entities.size();
    }

    bool client_replicator::apply_entry(std::uint32_t id, byte_reader& in, std::uint16_t sequence, double time)
    {
        std::uint8_t flags = 0;
        if (!in.u8(flags))
        {
            return false;
        }
        auto found = m_entities.find(id);
        entity* item = found != m_entities.end() ? found->second.get() : nullptr;
        if ((flags & k_flag_spawn) != 0)
        {
            std::uint8_t kind = 0;
            std::string key;
            std::uint64_t owner = 0;
            std::uint8_t authority = 0;
            std::uint8_t interpolate = 0;
            if (!in.u8(kind) || !in.text(key) || !in.varint(owner) || !in.u8(authority) || !in.u8(interpolate) ||
                authority > static_cast<std::uint8_t>(replication_authority::owner))
            {
                return false;
            }
            if (item == nullptr || item->target.get() == nullptr)
            {
                if (item != nullptr)
                {
                    m_entities.erase(id);
                }
                item = make(id, kind, key, owner, static_cast<replication_authority>(authority));
                if (item == nullptr)
                {
                    ++m_stats.full_entries;
                    return false;
                }
                item->interpolate = interpolate != 0;
            }
            ++m_stats.full_entries;
        }
        if (item == nullptr)
        {
            return false;
        }
        const entity_state* baseline = nullptr;
        if ((flags & k_flag_baseline) != 0)
        {
            std::uint16_t baseline_sequence = 0;
            if (!in.u16(baseline_sequence))
            {
                return false;
            }
            for (const auto& [held, state] : item->history)
            {
                if (held == baseline_sequence)
                {
                    baseline = &state;
                }
            }
            if (baseline == nullptr)
            {
                LOG_WRN("replication: node %u's snapshot names a state it does not hold", id);
                return false;
            }
        }
        std::optional<entity_state> state = decode_delta(in, baseline);
        if (!state)
        {
            return false;
        }
        node* target = item->target.get();
        if (target == nullptr)
        {
            return false;
        }
        const bool mine = item->authority == replication_authority::owner && m_transport != nullptr &&
                          item->owner == m_transport->id();
        if (!(mine && item->applied))
        {
            const std::size_t count = std::min(state->size(), item->properties.size());
            const bool ease = item->interpolate && item->applied;
            for (std::size_t p = 0; p < count; ++p)
            {
                if (ease && (p == item->position_index || p == item->rotation_index))
                {
                    continue;
                }
                write_property(*target, item->properties[p], (*state)[p], m_scene->services());
            }
            if (ease)
            {
                item->from_position = target->transform.get_position();
                item->from_rotation = target->transform.get_quaternion();
                item->to_position = item->from_position;
                item->to_rotation = item->from_rotation;
                if (item->position_index && *item->position_index < count)
                {
                    apply_vec3((*state)[*item->position_index], item->to_position);
                }
                if (item->rotation_index && *item->rotation_index < count)
                {
                    if (const auto* rotation = std::get_if<core::math::quat>(&(*state)[*item->rotation_index]))
                    {
                        item->to_rotation = *rotation;
                    }
                }
                const double gap = item->last_snapshot < 0.0 ? 1.0 / m_settings.rate_hz : time - item->last_snapshot;
                item->ease_start = time;
                item->ease_duration = std::clamp(gap, 1.0 / m_settings.rate_hz, k_max_interpolation);
                item->easing = true;
            }
            item->applied = true;
        }
        item->last_snapshot = time;
        item->history.emplace_back(sequence, std::move(*state));
        while (item->history.size() > k_client_history)
        {
            item->history.pop_front();
        }
        return true;
    }

    client_replicator::entity* client_replicator::make(std::uint32_t id,
                                                       std::uint8_t kind,
                                                       const std::string& key,
                                                       std::uint64_t owner,
                                                       replication_authority authority)
    {
        node* target = nullptr;
        if (kind == k_kind_prefab)
        {
            node* parent = m_spawn_parent.get();
            target = instantiate_prefab(key, parent != nullptr ? *parent : m_scene->root);
        }
        else if (kind == k_kind_path)
        {
            target = find_by_key(*m_scene, key);
            if (target != nullptr && !target->is_active())
            {
                target->set_active(true);
            }
        }
        if (target == nullptr)
        {
            LOG_WRN("replication: cannot make node %u (%s '%s')",
                    id,
                    kind == k_kind_prefab ? "prefab" : "path",
                    key.c_str());
            return nullptr;
        }
        replicated_component* component = target->get_component<replicated_component>();
        if (component == nullptr)
        {
            LOG_WRN("replication: node %u ('%s') has no replicated component here", id, key.c_str());
            if (kind == k_kind_prefab)
            {
                m_scene->destroy_node(*target);
            }
            return nullptr;
        }
        component->network_id = id;
        component->owner = owner;
        component->authority = authority;

        auto made = std::make_unique<entity>();
        made->id = id;
        made->target = target->handle();
        made->properties = component->property_names();
        made->kind = kind;
        made->owner = owner;
        made->authority = authority;
        for (std::size_t p = 0; p < made->properties.size(); ++p)
        {
            if (made->properties[p] == "position")
            {
                made->position_index = p;
            }
            else if (made->properties[p] == "rotation")
            {
                made->rotation_index = p;
            }
        }
        const bool mine =
            authority == replication_authority::owner && m_transport != nullptr && owner == m_transport->id();
        if (!mine)
        {
            make_kinematic(*target, m_scene->services());
        }
        entity* result = made.get();
        m_entities[id] = std::move(made);
        return result;
    }

    void client_replicator::remove(std::uint32_t id, bool destroyed)
    {
        const auto found = m_entities.find(id);
        if (found == m_entities.end())
        {
            return;
        }
        if (node* target = found->second->target.get())
        {
            if (destroyed || found->second->kind == k_kind_prefab)
            {
                m_scene->destroy_node(*target);
            }
            else if (target->is_active())
            {
                target->set_active(false);
            }
        }
        m_entities.erase(found);
        m_stats.nodes = m_entities.size();
    }

    void client_replicator::interpolate(double time)
    {
        for (auto& [id, item] : m_entities)
        {
            if (!item->easing)
            {
                continue;
            }
            node* target = item->target.get();
            if (target == nullptr)
            {
                item->easing = false;
                continue;
            }
            const double t =
                item->ease_duration > 0.0 ? std::clamp((time - item->ease_start) / item->ease_duration, 0.0, 1.0) : 1.0;
            const float blend = static_cast<float>(t);
            if (item->position_index)
            {
                target->transform.set_position(core::math::lerp(item->from_position, item->to_position, blend));
            }
            if (item->rotation_index)
            {
                target->transform.set_quaternion(core::math::slerp(item->from_rotation, item->to_rotation, blend));
            }
            item->easing = t < 1.0;
        }
    }

    void client_replicator::send_update()
    {
        byte_writer out;
        write_header(out, k_client_update);
        out.u8(m_latest ? 1 : 0);
        if (m_latest)
        {
            out.u16(*m_latest);
            out.u32(m_received_mask);
        }
        out.u16(m_upstream_sequence);
        m_upstream_sequence = static_cast<std::uint16_t>(m_upstream_sequence + 1);

        byte_writer entries;
        std::uint64_t count = 0;
        const std::uint64_t self = m_transport->id();
        for (const auto& [id, item] : m_entities)
        {
            node* target = item->target.get();
            if (item->authority != replication_authority::owner || item->owner != self || target == nullptr ||
                !item->applied)
            {
                continue;
            }
            entity_state state;
            state.reserve(item->properties.size());
            for (const std::string& property : item->properties)
            {
                std::optional<field_value> value = read_property(*target, property);
                state.push_back(value ? std::move(*value) : field_value{false});
            }
            byte_writer body;
            encode_delta(body, nullptr, state);
            if (out.size() + 3 + entries.size() + body.size() + 8 > k_max_snapshot)
            {
                break;
            }
            entries.varint(id);
            entries.varint(body.size());
            entries.bytes(body.data());
            ++count;
        }
        out.varint(count);
        out.bytes(entries.data());
        m_transport->send(core::net::delivery::unreliable, out.data());
    }
} // namespace runtime::replication
