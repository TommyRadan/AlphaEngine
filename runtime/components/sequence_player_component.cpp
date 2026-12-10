// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "sequence"

#include <runtime/components/sequence_player_component.hpp>

#include <algorithm>
#include <filesystem>
#include <optional>
#include <utility>
#include <vector>

#include <alpha/config.hpp>
#include <assets/asset_database.hpp>
#include <core/event_engine.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/string_id.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/camera/camera.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#if ALPHA_WITH_AUDIO
#include <runtime/components/audio_source_component.hpp>
#include <runtime/dialogue.hpp>
#include <runtime/sound_player.hpp>
#endif

namespace runtime
{
    namespace
    {
        // The node of @p owner's scene named @p name, or null.
        node* find_target(node& owner, const std::string& name)
        {
            scene* where = owner.scene();
            if (where == nullptr || name.empty())
            {
                return nullptr;
            }
            return where->find(core::string_id{name});
        }

        // Poses the transform and active tracks on @p owner's scene.
        void pose_state_tracks(node& owner, const assets::sequence& sequence, float time)
        {
            for (const assets::sequence_track& track : sequence.tracks)
            {
                if (track.kind != assets::sequence_track_kind::transform &&
                    track.kind != assets::sequence_track_kind::active)
                {
                    continue;
                }
                node* target = find_target(owner, track.target);
                if (target == nullptr)
                {
                    continue;
                }
                if (track.kind == assets::sequence_track_kind::transform)
                {
                    const assets::sequence_transform pose = assets::sample_sequence_transform(track, time);
                    if (pose.position.has_value())
                    {
                        target->transform.set_position(*pose.position);
                    }
                    if (pose.rotation.has_value())
                    {
                        target->transform.set_quaternion(*pose.rotation);
                    }
                    if (pose.scale.has_value())
                    {
                        target->transform.set_scale(*pose.scale);
                    }
                }
                else if (const assets::sequence_key* key = assets::sequence_key_at(track, time))
                {
                    if (target->is_active() != key->flag)
                    {
                        target->set_active(key->flag);
                    }
                }
            }
        }

        // The camera node the camera tracks name at @p time: the latest key at or before it.
        const assets::sequence_key* camera_key_at(const assets::sequence& sequence, float time)
        {
            const assets::sequence_key* found = nullptr;
            for (const assets::sequence_track& track : sequence.tracks)
            {
                if (track.kind != assets::sequence_track_kind::camera)
                {
                    continue;
                }
                const assets::sequence_key* key = assets::sequence_key_at(track, time);
                if (key != nullptr && (found == nullptr || key->time >= found->time))
                {
                    found = key;
                }
            }
            return found;
        }

        rendering_engine::camera* camera_of(node* target)
        {
            camera_component* component = target != nullptr ? target->get_component<camera_component>() : nullptr;
            return component != nullptr ? component->get() : nullptr;
        }
    } // namespace

    sequence_player_component::sequence_player_component(std::shared_ptr<const assets::sequence> sequence,
                                                         std::string reference)
        : m_sequence{std::move(sequence)}, m_reference{std::move(reference)}
    {
    }

    sequence_player_component::~sequence_player_component()
    {
        restore_cameras();
    }

    // A copy plays the same sequence from the same time, but has raised no camera of its own.
    sequence_player_component::sequence_player_component(const sequence_player_component& other)
        : m_sequence{other.m_sequence}, m_reference{other.m_reference}, m_time{other.m_time},
          m_fired_to{other.m_fired_to}, m_speed{other.m_speed}, m_autoplay{other.m_autoplay}, m_loop{other.m_loop},
          m_playing{other.m_playing}, m_started{other.m_started}
    {
    }

    sequence_player_component& sequence_player_component::operator=(const sequence_player_component& other)
    {
        if (this != &other)
        {
            sequence_player_component copy{other};
            *this = std::move(copy);
        }
        return *this;
    }

    sequence_player_component::sequence_player_component(sequence_player_component&& other) noexcept
        : m_sequence{std::move(other.m_sequence)}, m_reference{std::move(other.m_reference)}, m_owner{other.m_owner},
          m_time{other.m_time}, m_fired_to{other.m_fired_to}, m_speed{other.m_speed}, m_autoplay{other.m_autoplay},
          m_loop{other.m_loop}, m_playing{other.m_playing}, m_started{other.m_started},
          m_camera{std::exchange(other.m_camera, {})}, m_camera_priority{other.m_camera_priority},
          m_camera_name{std::move(other.m_camera_name)}
    {
    }

    sequence_player_component& sequence_player_component::operator=(sequence_player_component&& other) noexcept
    {
        if (this != &other)
        {
            restore_cameras();
            m_sequence = std::move(other.m_sequence);
            m_reference = std::move(other.m_reference);
            m_owner = other.m_owner;
            m_time = other.m_time;
            m_fired_to = other.m_fired_to;
            m_speed = other.m_speed;
            m_autoplay = other.m_autoplay;
            m_loop = other.m_loop;
            m_playing = other.m_playing;
            m_started = other.m_started;
            m_camera = std::exchange(other.m_camera, {});
            m_camera_priority = other.m_camera_priority;
            m_camera_name = std::move(other.m_camera_name);
        }
        return *this;
    }

    void sequence_player_component::on_attach(node& owner)
    {
        m_owner = owner.handle();
    }

    void sequence_player_component::on_destroy()
    {
        restore_cameras();
        m_owner = {};
    }

    void sequence_player_component::on_active_changed(node&, bool active)
    {
        if (!active)
        {
            restore_cameras();
        }
    }

    void sequence_player_component::set_sequence(std::shared_ptr<const assets::sequence> sequence,
                                                 std::string reference)
    {
        stop();
        m_sequence = std::move(sequence);
        m_reference = std::move(reference);
        // A new sequence plays on its first frame when the player autoplays.
        m_started = false;
    }

    void sequence_player_component::set_speed(float speed) noexcept
    {
        m_speed = std::max(speed, 0.0f);
    }

    void sequence_player_component::play()
    {
        if (m_sequence == nullptr)
        {
            return;
        }
        if (m_time >= m_sequence->length)
        {
            m_time = 0.0f;
            m_fired_to = -1.0f;
        }
        m_playing = true;
        m_started = true;
    }

    void sequence_player_component::pause() noexcept
    {
        m_playing = false;
    }

    void sequence_player_component::stop()
    {
        m_playing = false;
        m_started = true;
        m_time = 0.0f;
        m_fired_to = -1.0f;
        restore_cameras();
    }

    void sequence_player_component::seek(float time)
    {
        m_started = true;
        m_time = std::clamp(time, 0.0f, length());
        // A seek to 0 leaves the keys at 0 to fire.
        m_fired_to = m_time > 0.0f ? m_time : -1.0f;
        if (node* owner = m_owner.get(); owner != nullptr && m_sequence != nullptr)
        {
            pose(*owner);
        }
    }

    void sequence_player_component::tick(node& owner, float delta_seconds)
    {
        if (m_sequence == nullptr)
        {
            return;
        }
        if (!m_started && m_autoplay)
        {
            play();
        }
        if (!m_playing)
        {
            return;
        }
        const float length = m_sequence->length;
        float time = m_time + delta_seconds * m_speed;
        if (time >= length && m_loop && length > 0.0f)
        {
            // The keys up to the end, then the keys from the start of each pass the frame began.
            while (time >= length)
            {
                fire(owner, m_fired_to, length);
                m_fired_to = -1.0f;
                time -= length;
            }
        }
        m_time = std::min(time, length);
        fire(owner, m_fired_to, m_time);
        m_fired_to = m_time;
        // A trigger key may have stopped it, or given it another sequence.
        if (m_sequence == nullptr || !m_playing)
        {
            return;
        }
        pose(owner);
        if (m_time >= length && !m_loop)
        {
            m_playing = false;
            restore_cameras();
        }
    }

    void sequence_player_component::pose(node& owner)
    {
        const std::shared_ptr<const assets::sequence> held = m_sequence;
        pose_state_tracks(owner, *held, m_time);
        const assets::sequence_key* camera = camera_key_at(*held, m_time);
        if (camera == nullptr)
        {
            restore_cameras();
        }
        else if (camera->name != m_camera_name || m_camera.get() == nullptr)
        {
            cut_to(owner, camera->name);
        }
    }

    void sequence_player_component::fire(node& owner, float from, float to)
    {
        // Held: an event's listener may set another sequence.
        const std::shared_ptr<const assets::sequence> held = m_sequence;
        const node_handle self = owner.handle();
        for (const assets::sequence_track& track : held->tracks)
        {
            if (assets::sequence_track_holds_state(track.kind))
            {
                continue;
            }
            for (const assets::sequence_key* key : assets::sequence_keys_between(track, from, to))
            {
                if (self.get() == nullptr)
                {
                    return;
                }
                if (track.kind == assets::sequence_track_kind::event)
                {
                    const engine_services* services = services_of(owner);
                    if (services != nullptr && services->events != nullptr)
                    {
                        services->events->emit<sequence_event>(sequence_event{&owner, key->name, key->time});
                    }
                    continue;
                }
                if (track.kind == assets::sequence_track_kind::dialogue)
                {
#if ALPHA_WITH_AUDIO
                    const engine_services* services = services_of(owner);
                    if (services != nullptr && services->dialogue != nullptr)
                    {
                        dialogue_say_options options;
                        if (!track.target.empty())
                        {
                            options.speaker = find_target(owner, track.target);
                            if (options.speaker == nullptr)
                            {
                                LOG_WRN("sequence on '%s': no node '%s' to say '%s' from; it is said in no place",
                                        owner.name().c_str(),
                                        track.target.c_str(),
                                        key->name.c_str());
                            }
                        }
                        services->dialogue->say(key->name, options);
                    }
#endif
                    continue;
                }
                node* target = find_target(owner, track.target);
                if (target == nullptr)
                {
                    LOG_WRN("sequence on '%s': no node '%s' for its %s track",
                            owner.name().c_str(),
                            track.target.c_str(),
                            std::string{assets::sequence_track_kind_name(track.kind)}.c_str());
                    continue;
                }
                if (track.kind == assets::sequence_track_kind::animation)
                {
                    animator_component* animator = target->get_component<animator_component>();
                    if (animator == nullptr ||
                        !animator->play(key->name, key->fade, key->flag ? playback::loop : playback::once))
                    {
                        LOG_WRN("sequence on '%s': '%s' has no animator with a clip '%s'",
                                owner.name().c_str(),
                                track.target.c_str(),
                                key->name.c_str());
                    }
                }
                else if (track.kind == assets::sequence_track_kind::audio)
                {
#if ALPHA_WITH_AUDIO
                    if (audio_source_component* source = target->get_component<audio_source_component>())
                    {
                        const engine_services* services = services_of(owner);
                        if (key->name.empty())
                        {
                            source->play();
                        }
                        else if (services != nullptr && services->sounds != nullptr)
                        {
                            source->play_sound(services->sounds->load(key->name));
                        }
                    }
                    else
                    {
                        LOG_WRN(
                            "sequence on '%s': '%s' has no audio source", owner.name().c_str(), track.target.c_str());
                    }
#endif
                }
            }
        }
    }

    void sequence_player_component::cut_to(node& owner, const std::string& name)
    {
        restore_cameras();
        node* target = find_target(owner, name);
        rendering_engine::camera* camera = camera_of(target);
        if (camera == nullptr)
        {
            LOG_WRN("sequence on '%s': no camera node '%s' to cut to", owner.name().c_str(), name.c_str());
            // Remembered, so the warning is not repeated every frame.
            m_camera_name = name;
            return;
        }
        m_camera = target->handle();
        m_camera_name = name;
        m_camera_priority = camera->get_priority();
        camera->set_priority(sequence_camera_priority);
        target->get_component<camera_component>()->cut();
    }

    void sequence_player_component::restore_cameras() noexcept
    {
        if (rendering_engine::camera* camera = camera_of(m_camera.get()))
        {
            camera->set_priority(m_camera_priority);
            m_camera.get()->get_component<camera_component>()->cut();
        }
        m_camera = {};
        m_camera_name.clear();
    }

    std::shared_ptr<const assets::sequence>
    load_sequence(std::string_view reference, const assets::asset_database* database, std::string* error)
    {
        const auto fail = [error](std::string message) -> std::shared_ptr<const assets::sequence>
        {
            if (error != nullptr)
            {
                *error = std::move(message);
            }
            return nullptr;
        };
        std::string path{reference};
        if (const std::optional<core::guid> id = core::guid::parse(reference))
        {
            const std::optional<std::string> found = database != nullptr ? database->path_of(*id) : std::nullopt;
            if (!found.has_value())
            {
                return fail(database == nullptr ? "no asset database to look up " + id->to_string() + " in"
                                                : "the asset database has no asset " + id->to_string());
            }
            path = *found;
        }
        std::string text;
        std::string problem;
        if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &problem))
        {
            return fail("cannot read " + path + ": " + problem);
        }
        std::optional<assets::sequence> sequence = assets::parse_sequence(text, path, problem);
        if (!sequence.has_value())
        {
            return fail(problem);
        }
        return std::make_shared<const assets::sequence>(std::move(*sequence));
    }

    std::string pose_sequence(node& owner, const assets::sequence& sequence, float time)
    {
        pose_state_tracks(owner, sequence, time);
        const assets::sequence_key* camera = camera_key_at(sequence, time);
        return camera != nullptr ? camera->name : std::string{};
    }

    void tick_sequence_players(scene_manager& scenes, float delta_seconds)
    {
        // Gathered first, then advanced outside the walk of the players' pool: a player shows and hides nodes,
        // which a scene refuses during a walk, and an event's listener may add or remove players.
        std::vector<node_handle> players;
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scene& each = scenes.scene_at(index);
            if (!scenes.is_enabled(each))
            {
                continue;
            }
            each.each<sequence_player_component>([&players](node& owner, sequence_player_component&)
                                                 { players.push_back(owner.handle()); });
        }
        for (const node_handle& handle : players)
        {
            node* owner = handle.get();
            if (owner == nullptr || !owner->is_effective_active() || owner->is_destroy_pending())
            {
                continue;
            }
            if (sequence_player_component* player = owner->get_component<sequence_player_component>())
            {
                player->tick(*owner, delta_seconds);
            }
        }
    }
} // namespace runtime
