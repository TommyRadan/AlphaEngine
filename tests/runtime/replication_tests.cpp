// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <alpha/config.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/net/transport.hpp>
#include <core/os/os.hpp>
#if ALPHA_WITH_PHYSICS
#include <runtime/components/rigidbody_component.hpp>
#endif
#include <runtime/components/streaming_source_component.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/networking.hpp>
#include <runtime/node.hpp>
#include <runtime/replication/replicated_component.hpp>
#include <runtime/replication/replication.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

// A server's scene replicated to a client's in one process, over the
// loopback interface, the network hub driven with a time of the test's own.

namespace
{
    namespace net = core::net;
    namespace rep = runtime::replication;
    using core::math::vec3;

    constexpr std::uint64_t k_client_id = 77;

    runtime::node& replicated_node(runtime::scene& world,
                                   std::string_view name,
                                   std::string properties = "position, rotation",
                                   float relevancy = 0.0f)
    {
        runtime::node& made = world.create_node(core::string_id{name});
        runtime::replicated_component marker;
        marker.properties = std::move(properties);
        marker.relevancy = relevancy;
        made.add_component(std::move(marker));
        return made;
    }

    // A server and a client on the loopback interface, each with its scene and replicator.
    struct loopback_session
    {
        explicit loopback_session(rep::replication_settings settings = {}, float latency_ms = 0.0f)
        {
            runtime::network_settings network;
            network.key = net::key_to_hex(net::random_key());
            network.simulate_latency_ms = latency_ms;
            hub.init(network);
            server = hub.host("127.0.0.1", 0, 4);
            REQUIRE(server != nullptr);
            client = hub.join(server->address(), k_client_id);
            REQUIRE(client != nullptr);
            server_side = std::make_shared<rep::server_replicator>(server, server_scene, settings);
            client_side = std::make_shared<rep::client_replicator>(client, client_scene, settings);
            hub.replicate(server_side);
            hub.replicate(client_side);
            time = hub.now();
            for (int step = 0; step < 600 && client->status() != net::client::state::connected; ++step)
            {
                run(1);
            }
            REQUIRE(client->status() == net::client::state::connected);
        }

        void run(int frames)
        {
            for (int step = 0; step < frames; ++step)
            {
                time += 1.0 / 60.0;
                hub.update(time);
                server_scene.apply_deferred();
                client_scene.apply_deferred();
            }
        }

        runtime::network_hub hub;
        runtime::scene server_scene;
        runtime::scene client_scene;
        std::shared_ptr<net::server> server;
        std::shared_ptr<net::client> client;
        std::shared_ptr<rep::server_replicator> server_side;
        std::shared_ptr<rep::client_replicator> client_side;
        double time{0.0};
    };

    bool near(const vec3& a, const vec3& b)
    {
        return core::math::distance(a, b) < 1e-4f;
    }
} // namespace

TEST_CASE("replication: a property reads and writes a node's transform, active flag and component fields")
{
    runtime::scene world;
    runtime::node& target = world.create_node(core::string_id{"target"});
    runtime::streaming_source_component source;
    source.radius = 40.0f;
    target.add_component(source);

    CHECK(rep::write_property(target, "position", runtime::field_value{vec3{1.0f, 2.0f, 3.0f}}, nullptr));
    CHECK(near(target.transform.get_position(), vec3{1.0f, 2.0f, 3.0f}));
    const std::optional<runtime::field_value> radius = rep::read_property(target, "streaming_source.radius");
    REQUIRE(radius.has_value());
    CHECK(std::get<float>(*radius) == doctest::Approx(40.0f));
    CHECK(rep::write_property(target, "streaming_source.radius", runtime::field_value{12.0f}, nullptr));
    CHECK(target.get_component<runtime::streaming_source_component>()->radius == doctest::Approx(12.0f));
    CHECK(rep::write_property(target, "active", runtime::field_value{false}, nullptr));
    CHECK_FALSE(target.is_active());

    CHECK_FALSE(rep::read_property(target, "nothing").has_value());
    CHECK_FALSE(rep::read_property(target, "streaming_source.nothing").has_value());
    CHECK_FALSE(rep::read_property(target, "no_such_type.radius").has_value());
    CHECK_FALSE(rep::write_property(target, "position", runtime::field_value{true}, nullptr));
}

TEST_CASE("replication: a server's nodes reach the client's nodes of the same path, and stop costing once still")
{
    loopback_session session;
    runtime::node& crate = replicated_node(session.server_scene, "crate", "position, rotation, active");
    runtime::node& barrel = replicated_node(session.server_scene, "barrel");
    runtime::node& client_crate = replicated_node(session.client_scene, "crate", "position, rotation, active");
    runtime::node& client_barrel = replicated_node(session.client_scene, "barrel");

    crate.transform.set_position(vec3{1.0f, 2.0f, 3.0f});
    barrel.transform.set_position(vec3{-4.0f, 0.0f, 0.5f});
    session.run(60);
    CHECK(near(client_crate.transform.get_position(), vec3{1.0f, 2.0f, 3.0f}));
    CHECK(near(client_barrel.transform.get_position(), vec3{-4.0f, 0.0f, 0.5f}));
    REQUIRE(session.server_side->find(crate.get_component<runtime::replicated_component>()->network_id) == &crate);
    CHECK(client_crate.get_component<runtime::replicated_component>()->network_id ==
          crate.get_component<runtime::replicated_component>()->network_id);
    CHECK(session.client_side->stats().nodes == 2);

    // A move is sent as the values that changed, eased on the client.
    for (int step = 0; step < 30; ++step)
    {
        crate.transform.set_position(vec3{1.0f + static_cast<float>(step) * 0.1f, 2.0f, 3.0f});
        session.run(1);
    }
    session.run(30);
    CHECK(near(client_crate.transform.get_position(), crate.transform.get_position()));
    const rep::replication_stats moved = session.server_side->stats();
    CHECK(moved.entries > moved.full_entries);

    crate.set_active(false);
    session.run(30);
    CHECK_FALSE(client_crate.is_active());

    // Nothing changes: no more snapshots.
    session.run(30);
    const std::uint64_t still = session.server_side->stats().snapshots;
    session.run(60);
    CHECK(session.server_side->stats().snapshots == still);
    CHECK(session.server_side->stats().rejected == 0);
    CHECK(session.client_side->stats().rejected == 0);
}

TEST_CASE("replication: the game's own messages still reach it beside replication's")
{
    loopback_session session;
    replicated_node(session.server_scene, "crate");
    replicated_node(session.client_scene, "crate");
    const std::string text = "hello";
    std::vector<std::byte> payload(text.size());
    std::memcpy(payload.data(), text.data(), text.size());
    REQUIRE(session.client->send(net::delivery::reliable, payload));
    std::optional<net::message> received;
    for (int step = 0; step < 120 && !received; ++step)
    {
        session.run(1);
        received = session.server->receive();
    }
    REQUIRE(received.has_value());
    CHECK(received->payload == payload);
    session.run(30);
    CHECK_FALSE(session.client->receive().has_value());
    CHECK(session.client_side->stats().snapshots > 0);
}

TEST_CASE("replication: a snapshot stays within its share of the bandwidth, the waiting nodes going next")
{
    rep::replication_settings settings;
    settings.rate_hz = 20.0f;
    settings.bytes_per_second = 4000;
    loopback_session session{settings};
    REQUIRE(session.server_side->snapshot_budget() == 200);
    std::vector<runtime::node*> moving;
    std::vector<runtime::node*> mirrored;
    for (int i = 0; i < 60; ++i)
    {
        const std::string name = "box_" + std::to_string(i);
        moving.push_back(&replicated_node(session.server_scene, name));
        mirrored.push_back(&replicated_node(session.client_scene, name));
    }
    for (int step = 0; step < 120; ++step)
    {
        for (std::size_t i = 0; i < moving.size(); ++i)
        {
            moving[i]->transform.set_position(vec3{static_cast<float>(i), static_cast<float>(step) * 0.05f, 0.0f});
        }
        session.run(1);
    }
    const rep::replication_stats& sent = session.server_side->stats();
    CHECK(sent.largest_snapshot <= 200);
    CHECK(sent.deferred_entries > 0);
    // Once they stop, every node arrives in the end.
    session.run(240);
    for (std::size_t i = 0; i < moving.size(); ++i)
    {
        CHECK(near(mirrored[i]->transform.get_position(), moving[i]->transform.get_position()));
    }
}

TEST_CASE("replication: a node of owner authority follows its owning client, and relevancy follows its distance")
{
    loopback_session session;
    runtime::node& avatar = replicated_node(session.server_scene, "avatar");
    runtime::replicated_component& marker = *avatar.get_component<runtime::replicated_component>();
    marker.owner = k_client_id;
    marker.authority = runtime::replication_authority::owner;
    runtime::node& lamp = replicated_node(session.server_scene, "lamp", "position", 5.0f);
    lamp.transform.set_position(vec3{3.0f, 0.0f, 0.0f});

    runtime::node& client_avatar = replicated_node(session.client_scene, "avatar");
    runtime::node& client_lamp = replicated_node(session.client_scene, "lamp", "position", 5.0f);
    session.run(60);
    CHECK(client_avatar.get_component<runtime::replicated_component>()->owner == k_client_id);
    CHECK(client_avatar.get_component<runtime::replicated_component>()->authority ==
          runtime::replication_authority::owner);
    CHECK(near(client_lamp.transform.get_position(), vec3{3.0f, 0.0f, 0.0f}));
    CHECK(client_lamp.is_active());

    // The client moves what it owns; the server follows, and the server's own writes do not reach the owner.
    client_avatar.transform.set_position(vec3{20.0f, 0.0f, 0.0f});
    session.run(60);
    CHECK(near(avatar.transform.get_position(), vec3{20.0f, 0.0f, 0.0f}));
    CHECK(near(client_avatar.transform.get_position(), vec3{20.0f, 0.0f, 0.0f}));

    // Out of the lamp's reach, it leaves the client (inactive, a node of its scene) and comes back near.
    CHECK_FALSE(client_lamp.is_active());
    client_avatar.transform.set_position(vec3{1.0f, 0.0f, 0.0f});
    session.run(60);
    CHECK(client_lamp.is_active());
    CHECK(near(client_lamp.transform.get_position(), vec3{3.0f, 0.0f, 0.0f}));
}

TEST_CASE("replication: a node destroyed on the server is destroyed on the client")
{
    loopback_session session;
    runtime::node& crate = replicated_node(session.server_scene, "crate");
    replicated_node(session.client_scene, "crate");
    session.run(60);
    REQUIRE(session.client_side->stats().nodes == 1);
    const std::uint32_t id = crate.get_component<runtime::replicated_component>()->network_id;
    REQUIRE(session.client_side->find(id) != nullptr);

    session.server_scene.destroy_node(crate);
    session.run(60);
    CHECK(session.client_side->find(id) == nullptr);
    CHECK(session.client_scene.find(core::string_id{"crate"}) == nullptr);
}

TEST_CASE("replication: a node the client cannot make is refused and the rest still arrive")
{
    loopback_session session;
    runtime::node& lost = replicated_node(session.server_scene, "only_on_the_server");
    runtime::node& crate = replicated_node(session.server_scene, "crate");
    runtime::node& client_crate = replicated_node(session.client_scene, "crate");
    lost.transform.set_position(vec3{1.0f, 0.0f, 0.0f});
    crate.transform.set_position(vec3{0.0f, 2.0f, 0.0f});
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        session.run(60);
    }
    CHECK(near(client_crate.transform.get_position(), vec3{0.0f, 2.0f, 0.0f}));
    CHECK(session.client_side->stats().rejected > 0);
    CHECK(session.client_side->stats().nodes == 1);
}

TEST_CASE("replication: a node spawned from a prefab is made from it on the client, with its owner, and removed")
{
    tests::temporary_directory directory;
    const std::filesystem::path prefab = directory.path() / "player.prefab.json";
    {
        runtime::scene builder;
        runtime::node& root = replicated_node(builder, "player", "position, rotation, scale");
        builder.create_node(core::string_id{"camera"}, &root);
        REQUIRE(runtime::save_subtree(root).write(prefab));
    }
    const std::string reference = core::os::path_to_utf8(prefab);

    loopback_session session;
    runtime::node& beside = session.client_scene.create_node(core::string_id{"beside"});
    beside.transform.set_position(vec3{40.0f, 0.0f, 0.0f});
    session.client_side->set_spawn_parent(&beside);
    runtime::node* player = runtime::instantiate_prefab(reference, session.server_scene.root);
    REQUIRE(player != nullptr);
    player->get_component<runtime::replicated_component>()->owner = k_client_id;
    player->transform.set_position(vec3{5.0f, 6.0f, 0.0f});
    player->transform.set_scale(vec3{2.0f, 2.0f, 2.0f});
    session.run(60);

    const std::uint32_t id = player->get_component<runtime::replicated_component>()->network_id;
    runtime::node* copy = session.client_side->find(id);
    REQUIRE(copy != nullptr);
    CHECK(copy != player);
    CHECK(copy->owning_scene() == &session.client_scene);
    CHECK(copy->children().size() == 1);
    CHECK(copy->parent() == &beside);
    CHECK(copy->get_component<runtime::replicated_component>()->owner == k_client_id);
    CHECK(near(copy->transform.get_position(), vec3{5.0f, 6.0f, 0.0f}));
    CHECK(near(copy->transform.get_scale(), vec3{2.0f, 2.0f, 2.0f}));

    session.server_scene.destroy_node(*player);
    session.run(60);
    CHECK(session.client_side->find(id) == nullptr);
    CHECK(session.client_side->stats().nodes == 0);
}

#if ALPHA_WITH_PHYSICS
TEST_CASE("replication: a client makes a dynamic rigidbody of a node the server decides kinematic")
{
    loopback_session session;
    runtime::node& crate =
        replicated_node(session.server_scene, "crate", "position, rotation, rigidbody.linear_velocity");
    crate.add_component(runtime::rigidbody_component{runtime::physics::body_type::dynamic_body});
    runtime::node& client_crate =
        replicated_node(session.client_scene, "crate", "position, rotation, rigidbody.linear_velocity");
    client_crate.add_component(runtime::rigidbody_component{runtime::physics::body_type::dynamic_body});
    crate.transform.set_position(vec3{0.0f, 0.0f, 4.0f});
    session.run(60);
    CHECK(client_crate.get_component<runtime::rigidbody_component>()->type() ==
          runtime::physics::body_type::kinematic_body);
    CHECK(crate.get_component<runtime::rigidbody_component>()->type() == runtime::physics::body_type::dynamic_body);
    CHECK(near(client_crate.transform.get_position(), vec3{0.0f, 0.0f, 4.0f}));
    CHECK(session.client_side->stats().rejected == 0);
}
#endif

TEST_CASE("replication: remote calls carry a name, a node and arguments each way, reliable or not")
{
    loopback_session session;
    runtime::node& door = replicated_node(session.server_scene, "door");
    runtime::node& client_door = replicated_node(session.client_scene, "door");
    session.run(60);
    REQUIRE(session.client_side->find(door.get_component<runtime::replicated_component>()->network_id) == &client_door);

    const std::vector<runtime::field_value> arguments{
        std::int64_t{3}, 2.5f, std::string{"open"}, vec3{1.0f, 2.0f, 3.0f}};
    REQUIRE(session.client_side->call(&client_door, "use", arguments));
    REQUIRE(session.client_side->call(nullptr, "ping", {}, net::delivery::unreliable));
    REQUIRE(session.server_side->call(0, &door, "opened", std::vector<runtime::field_value>{true}) == 1);
    REQUIRE(session.server_side->call(
                k_client_id, nullptr, "score", std::vector<runtime::field_value>{std::int64_t{10}}) == 1);
    CHECK(session.server_side->call(k_client_id + 1, nullptr, "nobody", {}) == 0);
    session.run(30);

    std::optional<rep::rpc_call> use = session.server_side->receive_call();
    REQUIRE(use.has_value());
    CHECK(use->name == "use");
    CHECK(use->sender == k_client_id);
    CHECK(use->target.get() == &door);
    CHECK(use->channel == net::delivery::reliable);
    REQUIRE(use->arguments.size() == arguments.size());
    for (std::size_t i = 0; i < arguments.size(); ++i)
    {
        CHECK(rep::same_value(use->arguments[i], arguments[i]));
    }
    std::optional<rep::rpc_call> ping = session.server_side->receive_call();
    REQUIRE(ping.has_value());
    CHECK(ping->name == "ping");
    CHECK(ping->node_id == 0);
    CHECK(ping->target.get() == nullptr);
    CHECK(ping->channel == net::delivery::unreliable);
    CHECK_FALSE(session.server_side->receive_call().has_value());

    std::optional<rep::rpc_call> opened = session.client_side->receive_call();
    std::optional<rep::rpc_call> score = session.client_side->receive_call();
    REQUIRE(opened.has_value());
    REQUIRE(score.has_value());
    CHECK(opened->name == "opened");
    CHECK(opened->sender == 0);
    CHECK(opened->target.get() == &client_door);
    CHECK(score->name == "score");
    CHECK(std::get<std::int64_t>(score->arguments.at(0)) == 10);
    CHECK(session.server_side->stats().calls_sent == 2);
    CHECK(session.client_side->stats().calls_received == 2);

    // A call that is not one, or about a node with no network id, is not sent.
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    runtime::node& loose = session.client_scene.create_node(core::string_id{"loose"});
    CHECK_FALSE(session.client_side->call(&loose, "use", {}));
    CHECK_FALSE(session.client_side->call(nullptr, "", {}));
    CHECK_FALSE(session.client_side->call(nullptr, std::string(rep::max_call_name + 1, 'x'), {}));
    const std::vector<runtime::field_value> too_many(rep::max_call_arguments + 1, runtime::field_value{true});
    CHECK(session.server_side->call(0, nullptr, "many", too_many) == 0);
}

TEST_CASE("replication: a replicator whose scene is unloaded does nothing more")
{
    loopback_session session;
    runtime::node& crate = replicated_node(session.server_scene, "crate");
    replicated_node(session.client_scene, "crate");
    session.run(60);
    REQUIRE(session.client_side->stats().nodes == 1);
    CHECK(session.server_side->scene_loaded());

    auto scene = std::make_unique<runtime::scene>();
    rep::client_replicator orphan{session.client, *scene};
    CHECK(orphan.scene_loaded());
    scene.reset();
    CHECK_FALSE(orphan.scene_loaded());
    crate.transform.set_position(vec3{1.0f, 0.0f, 0.0f});
    orphan.update(session.time);
    CHECK(orphan.stats().nodes == 0);
}

namespace
{
    constexpr float k_speed = 4.0f;
    constexpr double k_step = 1.0 / 60.0;

    // The simulation both sides share in the prediction tests: an input's vec2 moves the node along x and y at
    // k_speed, and a wall at limit (when set) stops it.
    rep::simulation walking(std::optional<float> limit = std::nullopt)
    {
        return [limit](runtime::node& target, std::span<const runtime::field_value> input, double delta)
        {
            const auto* move = input.empty() ? nullptr : std::get_if<core::math::vec2>(&input.front());
            if (move == nullptr)
            {
                return;
            }
            vec3 position = target.transform.get_position();
            position.x += move->x * k_speed * static_cast<float>(delta);
            position.y += move->y * k_speed * static_cast<float>(delta);
            if (limit)
            {
                position.x = std::min(position.x, *limit);
            }
            target.transform.set_position(position);
        };
    }

    // A node the client predicts, owned by it, on both sides.
    std::pair<runtime::node*, runtime::node*> predicted_pair(loopback_session& session)
    {
        runtime::node& avatar = replicated_node(session.server_scene, "avatar", "position");
        runtime::replicated_component& marker = *avatar.get_component<runtime::replicated_component>();
        marker.authority = runtime::replication_authority::predicted;
        marker.owner = k_client_id;
        runtime::node& copy = replicated_node(session.client_scene, "avatar", "position");
        session.run(90);
        return {&avatar, &copy};
    }
} // namespace

TEST_CASE("replication: at 150 ms latency the owner's predicted node moves at once and the server follows it")
{
    loopback_session session{{}, 150.0f};
    session.server_side->set_simulation(walking());
    session.client_side->set_simulation(walking());
    auto [avatar, copy] = predicted_pair(session);
    REQUIRE(session.client_side->find(avatar->get_component<runtime::replicated_component>()->network_id) == copy);
    CHECK(copy->get_component<runtime::replicated_component>()->authority == runtime::replication_authority::predicted);

    // The first input moves the client's node before anything has crossed the network.
    REQUIRE(session.client_side->input(copy, {core::math::vec2{1.0f, 0.0f}}, k_step));
    CHECK(copy->transform.get_position().x == doctest::Approx(k_speed * k_step));
    CHECK(avatar->transform.get_position().x == doctest::Approx(0.0f));
    session.run(1);
    for (int frame = 1; frame < 60; ++frame)
    {
        REQUIRE(session.client_side->input(copy, {core::math::vec2{1.0f, 0.0f}}, k_step));
        session.run(1);
    }
    // A second of walking: the client is there, the server still a round trip behind.
    CHECK(copy->transform.get_position().x == doctest::Approx(k_speed).epsilon(1e-4));
    CHECK(avatar->transform.get_position().x < k_speed - 0.5f);

    session.run(90);
    CHECK(avatar->transform.get_position().x == doctest::Approx(k_speed).epsilon(1e-4));
    CHECK(copy->transform.get_position().x == doctest::Approx(k_speed).epsilon(1e-4));
    const rep::replication_stats& client = session.client_side->stats();
    const rep::replication_stats& server = session.server_side->stats();
    CHECK(client.inputs_predicted == 60);
    CHECK(server.inputs_applied == 60);
    CHECK(server.inputs_refused == 0);
    // The same simulation on both sides: reconciliation never moved it.
    CHECK(client.corrections == 0);

    // Only the owner predicts a node, and only one it predicts.
    runtime::node& crate = replicated_node(session.server_scene, "crate");
    runtime::node& client_crate = replicated_node(session.client_scene, "crate");
    session.run(60);
    CHECK_FALSE(session.client_side->input(&client_crate, {core::math::vec2{1.0f, 0.0f}}, k_step));
    CHECK_FALSE(session.client_side->input(copy, {core::math::vec2{1.0f, 0.0f}}, 0.0));
    CHECK_FALSE(session.client_side->input(copy, {core::math::vec2{1.0f, 0.0f}}, rep::max_input_delta * 2.0));
    CHECK(crate.transform.get_position().x == doctest::Approx(0.0f));
}

TEST_CASE("replication: where the server's simulation decides otherwise, reconciliation corrects the prediction")
{
    loopback_session session{{}, 150.0f};
    // The server has a wall at x = 2 the client does not know of.
    session.server_side->set_simulation(walking(2.0f));
    session.client_side->set_simulation(walking());
    auto [avatar, copy] = predicted_pair(session);
    for (int frame = 0; frame < 60; ++frame)
    {
        REQUIRE(session.client_side->input(copy, {core::math::vec2{1.0f, 0.0f}}, k_step));
        session.run(1);
    }
    session.run(90);
    CHECK(avatar->transform.get_position().x == doctest::Approx(2.0f));
    CHECK(copy->transform.get_position().x == doctest::Approx(2.0f));
    CHECK(session.client_side->stats().corrections > 0);
    CHECK(session.client_side->stats().largest_correction > 0.0f);
}

TEST_CASE("replication: a client's inputs may not run ahead of real time")
{
    loopback_session session{{}, 150.0f};
    session.server_side->set_simulation(walking());
    session.client_side->set_simulation(walking());
    auto [avatar, copy] = predicted_pair(session);
    // Each frame claims a fifth of a second: twelve times faster than the frames go.
    for (int frame = 0; frame < 60; ++frame)
    {
        REQUIRE(session.client_side->input(copy, {core::math::vec2{1.0f, 0.0f}}, 0.2));
        session.run(1);
    }
    session.run(90);
    CHECK(session.server_side->stats().inputs_refused > 0);
    // At most the real time that passed plus the server's half second of slack was walked.
    CHECK(avatar->transform.get_position().x < k_speed * (1.0f + 0.5f + 0.5f));
    CHECK(copy->transform.get_position().x == doctest::Approx(avatar->transform.get_position().x).epsilon(1e-4));
}

TEST_CASE("replication: at 150 ms latency remote nodes show smoothly as they were at the view time, and a shot at "
          "what the client saw hits when the server rewinds to it")
{
    loopback_session session{{}, 150.0f};
    runtime::node& target = replicated_node(session.server_scene, "target", "position");
    target.get_component<runtime::replicated_component>()->hit_radius = 0.5f;
    target.transform.set_position(vec3{0.0f, 10.0f, 0.0f});
    runtime::node& seen = replicated_node(session.client_scene, "target", "position");
    session.run(60);
    const std::uint32_t id = target.get_component<runtime::replicated_component>()->network_id;
    REQUIRE(session.client_side->find(id) == &seen);

    // The target crosses the shooter's view at 6 m/s.
    const auto place = [&target](double at)
    { target.transform.set_position(vec3{static_cast<float>(-6.0 + 6.0 * at), 10.0f, 0.0f}); };
    double start = session.time;
    float last_seen = -1000.0f;
    int checked = 0;
    int hits = 0;
    int misses_now = 0;
    for (int frame = 0; frame < 120; ++frame)
    {
        place(session.time - start);
        session.run(1);
        if (frame < 40)
        {
            continue;
        }
        const double view = session.client_side->view_time();
        REQUIRE(view > 0.0);
        CHECK(view < session.server_side->time());
        const std::optional<vec3> then = session.server_side->position_at(id, view);
        REQUIRE(then.has_value());
        // What the client shows is where the server had it at the view time, and it only moves forward.
        CHECK(core::math::distance(seen.transform.get_position(), *then) < 0.05f);
        CHECK(seen.transform.get_position().x >= last_seen - 1e-4f);
        last_seen = static_cast<float>(seen.transform.get_position().x);
        ++checked;

        // The client shoots from the origin at the target where it sees it.
        const vec3 aim = seen.transform.get_position();
        if (session.server_side->raycast_at(view, vec3{0.0f}, aim, 100.0f).has_value())
        {
            ++hits;
        }
        if (!session.server_side->raycast_at(session.server_side->time(), vec3{0.0f}, aim, 100.0f).has_value())
        {
            ++misses_now;
        }
    }
    CHECK(checked == 80);
    CHECK(hits == checked);
    // Without the rewind the same shots would have missed: the target is more than a metre on by then.
    CHECK(misses_now == checked);
    CHECK(core::math::distance(target.world_position(), seen.transform.get_position()) > 1.0f);
    CHECK(session.server_side->stats().rewinds == static_cast<std::uint64_t>(2 * checked));

    const std::optional<rep::rewind_hit> hit = session.server_side->raycast_at(
        session.client_side->view_time(), vec3{0.0f}, seen.transform.get_position(), 100.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->node_id == id);
    CHECK(hit->target.get() == &target);
    CHECK(hit->distance == doctest::Approx(core::math::length(hit->point)));
    CHECK_FALSE(
        session.server_side
            ->raycast_at(session.client_side->view_time(), vec3{0.0f}, seen.transform.get_position(), 100.0f, id)
            .has_value());
    CHECK_FALSE(
        session.server_side->raycast_at(session.server_side->time(), vec3{0.0f}, vec3{0.0f, -1.0f, 0.0f}, 100.0f)
            .has_value());
    // A time older than the window is the oldest pose kept.
    CHECK(session.server_side->position_at(id, 0.0).has_value());
}
