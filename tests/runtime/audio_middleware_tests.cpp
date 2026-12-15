// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <core/audio/audio.hpp>
#include <core/math/math.hpp>
#include <core/math/quat.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/audio_middleware.hpp>
#include <runtime/components/audio_event_component.hpp>
#include <runtime/components/audio_listener_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    namespace math = core::math;

    // An audio middleware that plays nothing and records what the engine asks of it.
    class recording_middleware final : public runtime::audio_middleware
    {
    public:
        struct instance
        {
            std::string event;
            bool playing{false};
            bool paused{false};
            bool faded{false};
            float volume{1.0f};
            std::map<std::string, float, std::less<>> parameters;
            runtime::audio_3d_attributes attributes;
            int placed{0};
        };

        std::string_view name() const override
        {
            return "recording";
        }

        bool init(const runtime::audio_middleware_context&, std::string&) override
        {
            return true;
        }

        void quit() override
        {
            instances.clear();
        }

        bool load_bank(std::string_view path) override
        {
            banks.emplace_back(path);
            return true;
        }

        void unload_bank(std::string_view path) override
        {
            std::erase(banks, std::string{path});
        }

        runtime::audio_event_handle create_event(std::string_view event) override
        {
            if (event == "event:/missing")
            {
                return 0;
            }
            const runtime::audio_event_handle handle = next++;
            instances[handle].event = std::string{event};
            return handle;
        }

        void start_event(runtime::audio_event_handle handle) override
        {
            if (instance* found = find(handle))
            {
                found->playing = true;
                found->faded = false;
            }
        }

        void stop_event(runtime::audio_event_handle handle, bool allow_fadeout) override
        {
            if (instance* found = find(handle))
            {
                found->playing = false;
                found->faded = allow_fadeout;
            }
        }

        void release_event(runtime::audio_event_handle handle) override
        {
            instances.erase(handle);
            released.push_back(handle);
        }

        bool is_event_playing(runtime::audio_event_handle handle) const override
        {
            const auto found = instances.find(handle);
            return found != instances.end() && found->second.playing;
        }

        void set_event_paused(runtime::audio_event_handle handle, bool paused) override
        {
            if (instance* found = find(handle))
            {
                found->paused = paused;
            }
        }

        void set_event_volume(runtime::audio_event_handle handle, float volume) override
        {
            if (instance* found = find(handle))
            {
                found->volume = volume;
            }
        }

        void set_event_3d_attributes(runtime::audio_event_handle handle,
                                     const runtime::audio_3d_attributes& attributes) override
        {
            if (instance* found = find(handle))
            {
                found->attributes = attributes;
                ++found->placed;
            }
        }

        void set_event_parameter(runtime::audio_event_handle handle, std::string_view parameter, float value) override
        {
            if (instance* found = find(handle))
            {
                found->parameters[std::string{parameter}] = value;
            }
        }

        void set_global_parameter(std::string_view parameter, float value) override
        {
            globals[std::string{parameter}] = value;
        }

        void set_listener(const runtime::audio_3d_attributes& attributes) override
        {
            listener = attributes;
            ++listener_updates;
        }

        void update(double real_delta_seconds, double time_scale) override
        {
            updates.emplace_back(real_delta_seconds, time_scale);
        }

        instance* find(runtime::audio_event_handle handle)
        {
            const auto found = instances.find(handle);
            return found != instances.end() ? &found->second : nullptr;
        }

        std::map<runtime::audio_event_handle, instance> instances;
        std::vector<runtime::audio_event_handle> released;
        std::vector<std::string> banks;
        std::map<std::string, float, std::less<>> globals;
        runtime::audio_3d_attributes listener;
        int listener_updates{0};
        std::vector<std::pair<double, double>> updates;
        runtime::audio_event_handle next{1};
    };

    // Scenes whose services hold a mixer with no device and, unless told otherwise, the recording middleware.
    struct middleware_fixture
    {
        explicit middleware_fixture(bool with_middleware = true)
        {
            services.audio = &mixer;
            services.audio_middleware = with_middleware ? &middleware : nullptr;
            services.scenes = &scenes;
            scenes.init();
        }

        ~middleware_fixture()
        {
            scenes.quit();
        }

        middleware_fixture(const middleware_fixture&) = delete;
        middleware_fixture& operator=(const middleware_fixture&) = delete;

        runtime::scene& scene()
        {
            return scenes.persistent_scene();
        }

        // A frame of @p seconds: the poses settle, then the driver feeds the middleware.
        void frame(double seconds, double time_scale = 1.0)
        {
            scenes.apply_deferred();
            scenes.propagate_transforms();
            driver.update(scenes, mixer, middleware, seconds, time_scale);
        }

        core::audio mixer{nullptr, nullptr};
        recording_middleware middleware;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
        runtime::audio_middleware_driver driver;
    };

    runtime::audio_event_component event_of(std::string event, bool play_on_attach = true)
    {
        runtime::audio_event_component::config settings;
        settings.event = std::move(event);
        settings.play_on_attach = play_on_attach;
        settings.volume = 0.5f;
        settings.parameters = {{"RPM", 1200.0f}};
        return runtime::audio_event_component{settings};
    }

    bool near(const math::vec3& a, const math::vec3& b)
    {
        return math::length(a - b) < 1e-4f;
    }
} // namespace

TEST_CASE("audio middleware: event parameters read from and write to their scene-file text")
{
    const std::vector<runtime::audio_event_parameter> read =
        runtime::parse_audio_event_parameters(" RPM = 1200, Surface=2.5,,bad, =3, x=y ");
    REQUIRE(read.size() == 2);
    CHECK(read[0].name == "RPM");
    CHECK(read[0].value == 1200.0f);
    CHECK(read[1].name == "Surface");
    CHECK(read[1].value == 2.5f);
    CHECK(runtime::format_audio_event_parameters(read) == "RPM=1200, Surface=2.5");
    CHECK(runtime::parse_audio_event_parameters("").empty());

    const std::vector<runtime::audio_event_parameter> fine = {{"Speed", 0.123456789f}};
    CHECK(runtime::parse_audio_event_parameters(runtime::format_audio_event_parameters(fine))[0].value ==
          fine[0].value);
}

TEST_CASE("audio middleware: an event plays one instance with its volume, parameters and place, and releases it")
{
    middleware_fixture fixture;
    runtime::node& engine_node = fixture.scene().create_node(core::string_id{"mower"});
    engine_node.transform.set_position({3.0f, 4.0f, 5.0f});
    fixture.frame(0.0);
    runtime::audio_event_component& event = *engine_node.add_component(event_of("event:/Vehicles/Ride-on Mower"));

    REQUIRE(fixture.middleware.instances.size() == 1);
    const runtime::audio_event_handle handle = event.instance();
    recording_middleware::instance& played = fixture.middleware.instances.at(handle);
    CHECK(played.event == "event:/Vehicles/Ride-on Mower");
    CHECK(played.playing);
    CHECK(event.is_playing());
    CHECK(played.volume == 0.5f);
    CHECK(played.parameters.at("RPM") == 1200.0f);
    CHECK(near(played.attributes.position, {3.0f, 4.0f, 5.0f}));

    // A parameter or volume set later is kept and reaches the live instance.
    event.set_parameter("RPM", 3000.0f);
    event.set_parameter("Load", 0.25f);
    event.set_volume(0.75f);
    CHECK(played.parameters.at("RPM") == 3000.0f);
    CHECK(played.parameters.at("Load") == 0.25f);
    CHECK(played.volume == 0.75f);
    CHECK(event.parameter("Load") == 0.25f);
    CHECK_FALSE(event.parameter("Gear").has_value());

    // A stop fades it out and keeps the instance for the next play.
    event.stop();
    CHECK_FALSE(event.is_playing());
    CHECK(played.faded);
    event.play();
    CHECK(event.is_playing());
    CHECK(fixture.middleware.instances.size() == 1);

    // A disabled node pauses it, and enabling it again resumes it.
    engine_node.set_active(false);
    CHECK(played.paused);
    engine_node.set_active(true);
    CHECK_FALSE(played.paused);

    // A new event releases the old instance; the next play makes one of the new event.
    event.set_event("event:/Ambience/Country");
    CHECK(fixture.middleware.released == std::vector<runtime::audio_event_handle>{handle});
    event.play();
    REQUIRE(event.instance() != 0);
    CHECK(fixture.middleware.instances.at(event.instance()).event == "event:/Ambience/Country");
    CHECK(fixture.middleware.instances.at(event.instance()).parameters.at("Load") == 0.25f);

    // Destroying the node releases the instance.
    const runtime::audio_event_handle second = event.instance();
    fixture.scene().destroy_node(engine_node);
    fixture.scenes.apply_deferred();
    CHECK(fixture.middleware.released.back() == second);
    CHECK(fixture.middleware.instances.empty());
}

TEST_CASE("audio middleware: an unknown event plays nothing")
{
    middleware_fixture fixture;
    runtime::node& owner = fixture.scene().create_node(core::string_id{"missing"});
    runtime::audio_event_component& missing = *owner.add_component(event_of("event:/missing"));
    CHECK(missing.instance() == 0);
    CHECK_FALSE(missing.is_playing());
}

TEST_CASE("audio middleware: an event without middleware plays nothing")
{
    middleware_fixture without{false};
    runtime::node& silent = without.scene().create_node(core::string_id{"silent"});
    runtime::audio_event_component& event = *silent.add_component(event_of("event:/Ambience/Country"));
    event.play();
    CHECK(event.instance() == 0);
    CHECK_FALSE(event.is_playing());
    CHECK(without.middleware.instances.empty());
}

TEST_CASE("audio middleware: the driver places the active listener and the events where their nodes move")
{
    middleware_fixture fixture;
    runtime::node& ears = fixture.scene().create_node(core::string_id{"ears"});
    ears.add_component(runtime::audio_listener_component{});
    // Turned a quarter turn to the left about +Z: forward becomes +Y.
    ears.transform.set_quaternion(math::quat_from_basis({0.0f, 1.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}));
    runtime::node& radio = fixture.scene().create_node(core::string_id{"radio"});
    radio.transform.set_position({10.0f, 0.0f, 0.0f});
    runtime::audio_event_component& event = *radio.add_component(event_of("event:/Music/Radio"));
    fixture.frame(0.5, 0.25);

    CHECK(fixture.middleware.listener_updates == 1);
    CHECK(near(fixture.middleware.listener.position, {0.0f, 0.0f, 0.0f}));
    CHECK(near(fixture.middleware.listener.forward, {0.0f, 1.0f, 0.0f}));
    CHECK(near(fixture.middleware.listener.up, {0.0f, 0.0f, 1.0f}));
    REQUIRE(fixture.middleware.updates.size() == 1);
    CHECK(fixture.middleware.updates[0] == std::pair{0.5, 0.25});

    // Both move over half a second: their velocities are the distance over the time.
    ears.transform.set_position({1.0f, 0.0f, 0.0f});
    radio.transform.set_position({10.0f, 2.0f, 0.0f});
    fixture.frame(0.5);
    CHECK(near(fixture.middleware.listener.velocity, {2.0f, 0.0f, 0.0f}));
    const recording_middleware::instance& placed = fixture.middleware.instances.at(event.instance());
    CHECK(near(placed.attributes.position, {10.0f, 2.0f, 0.0f}));
    CHECK(near(placed.attributes.velocity, {0.0f, 4.0f, 0.0f}));

    // A non-spatial event is not placed.
    runtime::audio_event_component::config flat;
    flat.event = "event:/UI/Cancel";
    flat.spatial = false;
    flat.play_on_attach = true;
    runtime::node& ui = fixture.scene().create_node(core::string_id{"ui"});
    runtime::audio_event_component& click = *ui.add_component(runtime::audio_event_component{flat});
    fixture.frame(0.5);
    CHECK(fixture.middleware.instances.at(click.instance()).placed == 0);

    // With no listener the middleware's listener stays where it was.
    fixture.scene().destroy_node(ears);
    fixture.frame(0.5);
    CHECK(fixture.middleware.listener_updates == 3);
}

TEST_CASE("audio middleware: a node's attributes are its translation and its unit forward and up axes")
{
    const math::mat4 scaled = math::scale(math::translate(math::mat4{1.0f}, {1.0f, 2.0f, 3.0f}), {4.0f, 4.0f, 4.0f});
    const runtime::audio_3d_attributes attributes = runtime::audio_attributes_of(scaled, {0.0f, 0.0f, 1.0f});
    CHECK(near(attributes.position, {1.0f, 2.0f, 3.0f}));
    CHECK(near(attributes.forward, math::world_forward));
    CHECK(near(attributes.up, math::world_up));
    CHECK(near(attributes.velocity, {0.0f, 0.0f, 1.0f}));

    // A node scaled to nothing faces the unrotated axes.
    const runtime::audio_3d_attributes flat = runtime::audio_attributes_of(math::mat4{0.0f}, {});
    CHECK(near(flat.forward, math::world_forward));
    CHECK(std::abs(math::dot(flat.forward, flat.up)) < 1e-5f);
}
