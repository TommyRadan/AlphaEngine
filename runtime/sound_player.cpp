// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "audio"

#include <runtime/sound_player.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include <assets/audio_graph.hpp>
#include <assets/sound_container.hpp>
#include <core/audio/audio.hpp>
#include <core/audio/audio_clip.hpp>
#include <core/audio/audio_graph_voice.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

namespace runtime
{
    // --- sound_selection ----------------------------------------------------

    sound_selection::sound_selection(std::uint64_t seed) noexcept : m_state{seed} {}

    std::uint64_t sound_selection::next() noexcept
    {
        m_state += 0x9e3779b97f4a7c15ULL;
        std::uint64_t z = m_state;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    double sound_selection::unit() noexcept
    {
        return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0);
    }

    float sound_selection::draw(const assets::sound_range& range) noexcept
    {
        if (range.min == range.max)
        {
            return range.min;
        }
        return range.min + (range.max - range.min) * static_cast<float>(unit());
    }

    std::size_t sound_selection::choose_random(const assets::sound_node& node)
    {
        const std::size_t count = node.children.size();
        if (count <= 1)
        {
            return 0;
        }
        random_state& state = m_random[&node];
        const auto recent = [&state](std::size_t index)
        { return std::find(state.recent.begin(), state.recent.end(), index) != state.recent.end(); };
        const auto weighs = [&node](std::size_t index) { return node.children[index].weight > 0.0f; };

        std::size_t chosen = 0;
        if (node.shuffle)
        {
            // A bag of every child, each drawn once a round; a new round
            // leaves out the ones just played while others remain.
            if (state.bag.empty())
            {
                for (std::size_t index = 0; index < count; ++index)
                {
                    if (weighs(index) && !recent(index))
                    {
                        state.bag.push_back(index);
                    }
                }
                if (state.bag.empty())
                {
                    for (std::size_t index = 0; index < count; ++index)
                    {
                        if (weighs(index))
                        {
                            state.bag.push_back(index);
                        }
                    }
                }
            }
            const auto at = static_cast<std::size_t>(unit() * static_cast<double>(state.bag.size()));
            const std::size_t pick = std::min(at, state.bag.size() - 1);
            chosen = state.bag[pick];
            state.bag.erase(state.bag.begin() + static_cast<std::ptrdiff_t>(pick));
        }
        else
        {
            // By weight among the children not played lately, or among all
            // when the window holds every one.
            double total = 0.0;
            for (std::size_t index = 0; index < count; ++index)
            {
                total += weighs(index) && !recent(index) ? node.children[index].weight : 0.0;
            }
            const bool any_fresh = total > 0.0;
            if (!any_fresh)
            {
                for (std::size_t index = 0; index < count; ++index)
                {
                    total += weighs(index) ? node.children[index].weight : 0.0;
                }
            }
            double target = unit() * total;
            chosen = count;
            for (std::size_t index = 0; index < count; ++index)
            {
                if (!weighs(index) || (any_fresh && recent(index)))
                {
                    continue;
                }
                chosen = index;
                target -= node.children[index].weight;
                if (target < 0.0)
                {
                    break;
                }
            }
            chosen = std::min(chosen, count - 1);
        }
        if (node.avoid_repeat > 0)
        {
            state.recent.push_back(chosen);
            if (state.recent.size() > node.avoid_repeat)
            {
                state.recent.erase(state.recent.begin());
            }
        }
        return chosen;
    }

    std::size_t sound_selection::next_in_sequence(const assets::sound_node& node)
    {
        std::size_t& step = m_steps[&node];
        const std::size_t chosen = node.children.empty() ? 0 : step % node.children.size();
        ++step;
        return chosen;
    }

    std::optional<std::size_t> sound_selection::choose_case(const assets::sound_node& node,
                                                            std::string_view value) noexcept
    {
        const auto find = [&node](std::string_view wanted) -> std::optional<std::size_t>
        {
            for (std::size_t index = 0; index < node.children.size(); ++index)
            {
                if (node.children[index].case_value == wanted)
                {
                    return index;
                }
            }
            return std::nullopt;
        };
        if (!value.empty())
        {
            if (const std::optional<std::size_t> found = find(value))
            {
                return found;
            }
        }
        return node.default_case.empty() ? std::nullopt : find(node.default_case);
    }

    // --- sound_player -------------------------------------------------------

    // What the nodes above a clip have given it so far.
    struct sound_player::variation
    {
        float gain{1.0f};
        float pitch{1.0f};
        float start_offset{0.0f};
        double delay{0.0};
        std::optional<std::uint8_t> priority;
        std::string concurrency;
    };

    // A blend above a voice: the node and which of its children the voice is under.
    struct sound_player::blend_link
    {
        const assets::sound_node* node{nullptr};
        std::size_t child{0};
    };

    // A container played: its choices, and the clips it named, held while it is.
    struct sound_player::container_state
    {
        std::shared_ptr<const assets::sound_container> container;
        sound_selection selection;
        std::unordered_map<std::string, std::shared_ptr<core::audio_clip>> clips;
    };

    struct sound_player::instance
    {
        // A voice started: its gain from the tree, the blends above it, the
        // group it belongs to and the gain last handed to the mixer.
        struct voice_entry
        {
            core::audio_voice_id voice;
            float gain{1.0f};
            std::vector<blend_link> blends;
            std::uint32_t group{0};
            float posted_gain{-1.0f};
        };
        // A node waiting out its delay.
        struct pending_entry
        {
            double delay{0.0};
            const assets::sound_node* node{nullptr};
            variation varied;
            std::vector<blend_link> blends;
            std::uint32_t group{0};
        };
        // A chained sequence: its next child, which starts once the group
        // of the one before has ended and the gap has passed.
        struct chain_entry
        {
            const assets::sound_node* node{nullptr};
            std::size_t next{1};
            std::uint32_t waiting{0};
            double gap_left{0.0};
            variation varied;
            std::vector<blend_link> blends;
            std::uint32_t group{0};
        };

        bool active{false};
        std::uint32_t generation{1};
        container_state* state{nullptr};
        core::audio_play_params params;
        bool paused{false};
        std::unordered_map<std::string, float> parameters;
        std::unordered_map<std::string, std::string> switches;
        const std::unordered_map<std::string, std::string>* global_switches{nullptr};
        std::vector<voice_entry> voices;
        std::vector<pending_entry> pending;
        std::vector<chain_entry> chains;
        std::uint32_t next_group{1};
        // The world position its voices play at, and the mixer's origin when
        // they were last handed it.
        core::math::dvec3 world{};
        core::math::dvec3 posted_origin{};
    };

    sound_player::sound_player(core::audio& mixer, reference_resolver resolve)
        : m_mixer{&mixer}, m_resolve{std::move(resolve)}
    {
    }

    sound_player::~sound_player()
    {
        stop_all();
    }

    std::string sound_player::path_of(const std::string& reference) const
    {
        return m_resolve ? m_resolve(reference) : reference;
    }

    std::shared_ptr<const assets::sound_container> sound_player::load(const std::string& reference)
    {
        const std::string path = path_of(reference);
        if (path.empty())
        {
            LOG_WRN("sound player: '%s' names no sound container", reference.c_str());
            return nullptr;
        }
        const std::string key = core::default_vfs().canonical_key(core::os::utf8_path(path));
        if (const auto cached = m_containers.find(key); cached != m_containers.end())
        {
            if (std::shared_ptr<const assets::sound_container> held = cached->second.lock())
            {
                return held;
            }
        }
        std::string text;
        std::string error;
        if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &error))
        {
            LOG_ERR("sound player: cannot read the sound container '%s': %s", path.c_str(), error.c_str());
            return nullptr;
        }
        std::optional<assets::sound_container> parsed = assets::parse_sound_container(text, path, error);
        if (!parsed.has_value())
        {
            LOG_ERR("sound player: %s", error.c_str());
            return nullptr;
        }
        parsed->key = key;
        auto container = std::make_shared<const assets::sound_container>(std::move(*parsed));
        m_containers[key] = container;
        return container;
    }

    std::shared_ptr<const core::audio_graph_program> sound_player::load_graph(const std::string& reference)
    {
        const std::string path = path_of(reference);
        if (path.empty())
        {
            LOG_WRN("sound player: '%s' names no audio graph", reference.c_str());
            return nullptr;
        }
        const std::string key = core::default_vfs().canonical_key(core::os::utf8_path(path));
        if (const auto cached = m_graphs.find(key); cached != m_graphs.end())
        {
            if (std::shared_ptr<const core::audio_graph_program> held = cached->second.lock())
            {
                return held;
            }
        }
        std::string text;
        std::string error;
        if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &error))
        {
            LOG_ERR("sound player: cannot read the audio graph '%s': %s", path.c_str(), error.c_str());
            return nullptr;
        }
        std::optional<core::audio_graph_program> compiled = assets::load_audio_graph_program(text, path, error);
        if (!compiled.has_value())
        {
            LOG_ERR("sound player: %s", error.c_str());
            return nullptr;
        }
        compiled->key = key;
        auto program = std::make_shared<const core::audio_graph_program>(std::move(*compiled));
        m_graphs[key] = program;
        return program;
    }

    std::shared_ptr<core::audio_graph_instance>
    sound_player::instantiate_graph(const std::shared_ptr<const core::audio_graph_program>& program)
    {
        if (program == nullptr)
        {
            return nullptr;
        }
        std::vector<std::shared_ptr<core::audio_clip>> clips;
        clips.reserve(program->clips.size());
        for (const std::string& reference : program->clips)
        {
            std::shared_ptr<core::audio_clip> clip = m_mixer->load_clip(core::os::utf8_path(path_of(reference)));
            if (clip != nullptr && clip->stream.has_value())
            {
                LOG_WRN(
                    "sound player: the audio graph's clip '%s' streams, which a graph cannot play; it plays silence",
                    reference.c_str());
                clip = nullptr;
            }
            clips.push_back(std::move(clip));
        }
        m_seed = m_seed * 6364136223846793005ULL + 1442695040888963407ULL;
        return std::make_shared<core::audio_graph_instance>(program, std::move(clips), m_seed >> 11);
    }

    sound_player::container_state&
    sound_player::state_of(const std::shared_ptr<const assets::sound_container>& container)
    {
        std::unique_ptr<container_state>& state = m_states[container.get()];
        if (state == nullptr || state->container != container)
        {
            state = std::make_unique<container_state>();
            state->container = container;
            state->selection = sound_selection{m_seed + m_states.size()};
        }
        return *state;
    }

    sound_instance_id sound_player::play(const std::shared_ptr<const assets::sound_container>& container,
                                         const core::audio_play_params& params,
                                         const sound_controls& controls)
    {
        if (container == nullptr)
        {
            return {};
        }
        auto slot = std::find_if(m_instances.begin(),
                                 m_instances.end(),
                                 [](const std::unique_ptr<instance>& record) { return !record->active; });
        if (slot == m_instances.end())
        {
            m_instances.push_back(std::make_unique<instance>());
            slot = m_instances.end() - 1;
        }
        instance& record = **slot;
        const std::uint32_t generation = record.generation;
        record = instance{};
        record.generation = generation;
        record.active = true;
        record.state = &state_of(container);
        record.params = params;
        record.world = m_mixer->origin() + core::math::dvec3{params.position};
        record.posted_origin = m_mixer->origin();
        record.params.clip = nullptr;
        record.global_switches = &m_global_switches;
        record.parameters = controls.parameters;
        record.switches = controls.switches;
        start(record, container->root, variation{}, {}, 0);
        if (record.voices.empty() && record.pending.empty() && record.chains.empty())
        {
            record.active = false;
            return {};
        }
        return {static_cast<std::uint32_t>(slot - m_instances.begin()), record.generation};
    }

    void sound_player::start(instance& record,
                             const assets::sound_node& node,
                             variation varied,
                             const std::vector<blend_link>& blends,
                             std::uint32_t group)
    {
        sound_selection& selection = record.state->selection;
        varied.gain *= selection.draw(node.gain);
        varied.pitch *= selection.draw(node.pitch);
        varied.start_offset += selection.draw(node.start_offset);
        varied.delay += node.delay;
        if (node.priority.has_value())
        {
            varied.priority = node.priority;
        }
        if (!node.concurrency.empty())
        {
            varied.concurrency = node.concurrency;
        }
        if (varied.delay > 0.0)
        {
            const double delay = varied.delay;
            varied.delay = 0.0;
            record.pending.push_back({delay, &node, std::move(varied), blends, group});
            return;
        }
        dispatch(record, node, varied, blends, group);
    }

    void sound_player::dispatch(instance& record,
                                const assets::sound_node& node,
                                const variation& varied,
                                const std::vector<blend_link>& blends,
                                std::uint32_t group)
    {
        sound_selection& selection = record.state->selection;
        switch (node.type)
        {
        case assets::sound_node_type::clip:
            start_clip(record, node, varied, blends, group);
            break;
        case assets::sound_node_type::random:
            start(record, node.children[selection.choose_random(node)], varied, blends, group);
            break;
        case assets::sound_node_type::sequence:
            if (node.mode == assets::sound_sequence_mode::step)
            {
                start(record, node.children[selection.next_in_sequence(node)], varied, blends, group);
            }
            else
            {
                const std::uint32_t chained = record.next_group++;
                start(record, node.children.front(), varied, blends, chained);
                if (node.children.size() > 1)
                {
                    record.chains.push_back({&node, 1, chained, node.gap, varied, blends, group});
                }
            }
            break;
        case assets::sound_node_type::switched:
        {
            std::string value;
            if (const auto own = record.switches.find(node.switch_name); own != record.switches.end())
            {
                value = own->second;
            }
            else if (const auto global = record.global_switches->find(node.switch_name);
                     global != record.global_switches->end())
            {
                value = global->second;
            }
            if (const std::optional<std::size_t> child = sound_selection::choose_case(node, value))
            {
                start(record, node.children[*child], varied, blends, group);
            }
            break;
        }
        case assets::sound_node_type::blend:
            for (std::size_t child = 0; child < node.children.size(); ++child)
            {
                std::vector<blend_link> under = blends;
                under.push_back({&node, child});
                start(record, node.children[child], varied, under, group);
            }
            break;
        }
    }

    void sound_player::start_clip(instance& record,
                                  const assets::sound_node& node,
                                  const variation& varied,
                                  const std::vector<blend_link>& blends,
                                  std::uint32_t group)
    {
        std::shared_ptr<core::audio_clip>& clip = record.state->clips[node.clip];
        if (clip == nullptr)
        {
            const std::string path = path_of(node.clip);
            clip = path.empty() ? nullptr : m_mixer->load_clip(core::os::utf8_path(path));
            if (clip == nullptr)
            {
                LOG_WRN("sound player: '%s' of '%s' names no clip that loads",
                        node.clip.c_str(),
                        record.state->container->key.c_str());
                return;
            }
        }
        core::audio_play_params params = record.params;
        params.clip = clip;
        params.position = m_mixer->local_position(record.world);
        params.loop = node.loop;
        params.gain = record.params.gain * varied.gain * blend_gain(record, blends);
        params.pitch = record.params.pitch * varied.pitch;
        params.start_offset = record.params.start_offset + static_cast<double>(varied.start_offset);
        if (varied.priority.has_value())
        {
            params.priority = *varied.priority;
        }
        if (!varied.concurrency.empty())
        {
            params.concurrency = m_mixer->find_concurrency(varied.concurrency);
        }
        const core::audio_voice_id voice = m_mixer->play(params);
        if (!voice.valid())
        {
            return;
        }
        if (record.paused)
        {
            m_mixer->set_paused(voice, true);
        }
        record.voices.push_back({voice, varied.gain, blends, group, params.gain});
    }

    float sound_player::blend_gain(const instance& record, const std::vector<blend_link>& blends)
    {
        float gain = 1.0f;
        for (const blend_link& link : blends)
        {
            const auto value = record.parameters.find(link.node->parameter);
            gain *= assets::sound_blend_gain(link.node->children[link.child],
                                             value != record.parameters.end() ? value->second : 0.0f);
        }
        return gain;
    }

    bool sound_player::group_alive(const instance& record, std::uint32_t group)
    {
        return std::any_of(record.voices.begin(),
                           record.voices.end(),
                           [group](const instance::voice_entry& entry) { return entry.group == group; }) ||
               std::any_of(record.pending.begin(),
                           record.pending.end(),
                           [group](const instance::pending_entry& entry) { return entry.group == group; }) ||
               std::any_of(record.chains.begin(),
                           record.chains.end(),
                           [group](const instance::chain_entry& entry) { return entry.group == group; });
    }

    sound_player::instance* sound_player::resolve(sound_instance_id id)
    {
        return const_cast<instance*>(std::as_const(*this).resolve(id));
    }

    const sound_player::instance* sound_player::resolve(sound_instance_id id) const
    {
        if (!id.valid() || id.index >= m_instances.size())
        {
            return nullptr;
        }
        const instance& record = *m_instances[id.index];
        return record.active && record.generation == id.generation ? &record : nullptr;
    }

    void sound_player::stop(sound_instance_id id)
    {
        instance* record = resolve(id);
        if (record == nullptr)
        {
            return;
        }
        for (const instance::voice_entry& entry : record->voices)
        {
            m_mixer->stop(entry.voice);
        }
        record->voices.clear();
        record->pending.clear();
        record->chains.clear();
        record->active = false;
        if (++record->generation == 0)
        {
            record->generation = 1;
        }
    }

    void sound_player::stop_all()
    {
        for (std::size_t index = 0; index < m_instances.size(); ++index)
        {
            stop({static_cast<std::uint32_t>(index), m_instances[index]->generation});
        }
    }

    bool sound_player::is_playing(sound_instance_id id) const
    {
        const instance* record = resolve(id);
        if (record == nullptr)
        {
            return false;
        }
        return !record->pending.empty() || !record->chains.empty() ||
               std::any_of(record->voices.begin(),
                           record->voices.end(),
                           [this](const instance::voice_entry& entry) { return m_mixer->is_playing(entry.voice); });
    }

    void sound_player::set_parameter(sound_instance_id id, const std::string& name, float value)
    {
        if (instance* record = resolve(id))
        {
            record->parameters[name] = value;
        }
    }

    float sound_player::parameter(sound_instance_id id, const std::string& name) const
    {
        const instance* record = resolve(id);
        if (record == nullptr)
        {
            return 0.0f;
        }
        const auto found = record->parameters.find(name);
        return found != record->parameters.end() ? found->second : 0.0f;
    }

    void sound_player::set_switch(sound_instance_id id, const std::string& name, const std::string& value)
    {
        if (instance* record = resolve(id))
        {
            record->switches[name] = value;
        }
    }

    void sound_player::set_global_switch(const std::string& name, const std::string& value)
    {
        m_global_switches[name] = value;
    }

    std::string sound_player::global_switch(const std::string& name) const
    {
        const auto found = m_global_switches.find(name);
        return found != m_global_switches.end() ? found->second : std::string{};
    }

    void sound_player::set_position(sound_instance_id id, const core::math::dvec3& position)
    {
        if (instance* record = resolve(id))
        {
            record->world = position;
            record->posted_origin = m_mixer->origin();
            const core::math::vec3 local = m_mixer->local_position(position);
            for (const instance::voice_entry& entry : record->voices)
            {
                m_mixer->set_position(entry.voice, local);
            }
        }
    }

    void
    sound_player::set_motion(sound_instance_id id, const core::math::vec3& velocity, const core::math::vec3& direction)
    {
        if (instance* record = resolve(id))
        {
            record->params.velocity = velocity;
            record->params.direction = direction;
            for (const instance::voice_entry& entry : record->voices)
            {
                m_mixer->set_motion(entry.voice, velocity, direction);
            }
        }
    }

    void sound_player::set_shape(sound_instance_id id, const core::audio_spatial_shape& shape)
    {
        if (instance* record = resolve(id))
        {
            record->params.shape = shape;
            for (const instance::voice_entry& entry : record->voices)
            {
                m_mixer->set_shape(entry.voice, shape);
            }
        }
    }

    float sound_player::doppler_rate(sound_instance_id id) const
    {
        if (const instance* record = resolve(id))
        {
            for (const instance::voice_entry& entry : record->voices)
            {
                if (m_mixer->is_playing(entry.voice))
                {
                    return m_mixer->doppler_rate(entry.voice);
                }
            }
        }
        return 1.0f;
    }

    void sound_player::set_gain(sound_instance_id id, float gain)
    {
        if (instance* record = resolve(id))
        {
            record->params.gain = gain;
        }
    }

    void sound_player::set_paused(sound_instance_id id, bool paused)
    {
        if (instance* record = resolve(id))
        {
            record->paused = paused;
            for (const instance::voice_entry& entry : record->voices)
            {
                m_mixer->set_paused(entry.voice, paused);
            }
        }
    }

    std::vector<core::audio_voice_id> sound_player::voices(sound_instance_id id) const
    {
        std::vector<core::audio_voice_id> playing;
        if (const instance* record = resolve(id))
        {
            for (const instance::voice_entry& entry : record->voices)
            {
                if (m_mixer->is_playing(entry.voice))
                {
                    playing.push_back(entry.voice);
                }
            }
        }
        return playing;
    }

    std::size_t sound_player::instance_count() const noexcept
    {
        return static_cast<std::size_t>(std::count_if(m_instances.begin(),
                                                      m_instances.end(),
                                                      [](const std::unique_ptr<instance>& record)
                                                      { return record->active; }));
    }

    void sound_player::set_seed(std::uint64_t seed) noexcept
    {
        m_seed = seed;
        m_states.clear();
    }

    void sound_player::update(double delta_seconds)
    {
        const double real = m_mixer->suspended() ? 0.0 : std::max(delta_seconds, 0.0);
        const double scaled = real * static_cast<double>(m_mixer->time_scale());
        for (std::size_t index = 0; index < m_instances.size(); ++index)
        {
            instance& record = *m_instances[index];
            if (!record.active)
            {
                continue;
            }
            // An unscaled instance's delays and gaps run on real time, as its voices play.
            const double elapsed = record.params.unscaled ? real : scaled;
            std::erase_if(record.voices,
                          [this](const instance::voice_entry& entry) { return !m_mixer->is_playing(entry.voice); });

            if (!record.paused)
            {
                // The delays that ran out start their nodes; what they start
                // waits its own turn, so the list is taken first.
                std::vector<instance::pending_entry> due;
                for (auto entry = record.pending.begin(); entry != record.pending.end();)
                {
                    entry->delay -= elapsed;
                    if (entry->delay <= 0.0)
                    {
                        due.push_back(std::move(*entry));
                        entry = record.pending.erase(entry);
                    }
                    else
                    {
                        ++entry;
                    }
                }
                for (const instance::pending_entry& entry : due)
                {
                    dispatch(record, *entry.node, entry.varied, entry.blends, entry.group);
                }

                // A chain's next child starts the gap after the one before ends.
                for (std::size_t chain = 0; chain < record.chains.size();)
                {
                    instance::chain_entry& entry = record.chains[chain];
                    if (group_alive(record, entry.waiting))
                    {
                        ++chain;
                        continue;
                    }
                    entry.gap_left -= elapsed;
                    if (entry.gap_left > 0.0)
                    {
                        ++chain;
                        continue;
                    }
                    const assets::sound_node& node = *entry.node;
                    const std::size_t next = entry.next;
                    const std::uint32_t chained = record.next_group++;
                    entry.waiting = chained;
                    entry.next = next + 1;
                    entry.gap_left = node.gap;
                    const variation varied = entry.varied;
                    const std::vector<blend_link> blends = entry.blends;
                    const bool last = entry.next >= node.children.size();
                    if (last)
                    {
                        record.chains.erase(record.chains.begin() + static_cast<std::ptrdiff_t>(chain));
                    }
                    else
                    {
                        ++chain;
                    }
                    start(record, node.children[next], varied, blends, chained);
                }
            }

            // A spatial instance's voices follow the mixer's origin.
            if (record.params.spatial && record.posted_origin != m_mixer->origin())
            {
                record.posted_origin = m_mixer->origin();
                const core::math::vec3 local = m_mixer->local_position(record.world);
                for (const instance::voice_entry& entry : record.voices)
                {
                    m_mixer->set_position(entry.voice, local);
                }
            }

            // Each voice's gain, with its blends at their parameters now.
            for (instance::voice_entry& entry : record.voices)
            {
                const float gain = record.params.gain * entry.gain * blend_gain(record, entry.blends);
                if (gain != entry.posted_gain)
                {
                    m_mixer->set_gain(entry.voice, gain);
                    entry.posted_gain = gain;
                }
            }

            if (record.voices.empty() && record.pending.empty() && record.chains.empty())
            {
                record.active = false;
                if (++record.generation == 0)
                {
                    record.generation = 1;
                }
            }
        }
    }
} // namespace runtime
