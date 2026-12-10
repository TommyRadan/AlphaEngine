// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "animation"

#include <runtime/animation/graph_instance.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>

#include <alpha/config.hpp>
#include <core/log.hpp>
#include <runtime/animation/ik.hpp>

#if ALPHA_WITH_PHYSICS
#include <runtime/physics/ragdoll.hpp>
#endif

namespace runtime::animation
{
    namespace
    {
        namespace math = core::math;

        // States active on one layer at once. A burst of interruptions beyond
        // this drops the faintest outgoing state rather than growing without bound.
        constexpr std::size_t max_active_states = 8;

        // Below this total the blend weights carry no usable direction.
        constexpr float weight_epsilon = 1e-6f;

        // How close a parameter must be to a condition's value to equal it.
        constexpr float equals_tolerance = 1e-5f;

        float fraction(float value)
        {
            return value - std::floor(value);
        }

        // The part of @p q that turns about @p axis (a unit vector): the
        // projection of its vector part onto the axis, so that
        // q == twist * (inverse(twist) * q) with the twist about the axis
        // in the frame q rotates into.
        // Whether frames @p a and @p b of @p table pose the character alike: their joint features, as the
        // search measures them, nearly the same.
        bool same_pose(const assets::motion_database& table, std::size_t a, std::size_t b)
        {
            if (a == assets::motion_database::npos || b == assets::motion_database::npos)
            {
                return false;
            }
            constexpr float alike = 1e-3f;
            const std::size_t dimensions = table.dimensions;
            float distance = 0.0f;
            std::size_t offset = 0;
            for (const assets::motion_feature& feature : table.features)
            {
                const std::size_t count = assets::motion_feature_dimensions(feature.kind);
                if (feature.kind == assets::motion_feature_kind::joint_position ||
                    feature.kind == assets::motion_feature_kind::joint_velocity)
                {
                    for (std::size_t d = offset; d < offset + count; ++d)
                    {
                        const float difference = table.values[a * dimensions + d] - table.values[b * dimensions + d];
                        distance += difference * difference;
                    }
                }
                offset += count;
            }
            return distance <= alike;
        }

        math::quat twist_about(const math::quat& q, const math::vec3& axis)
        {
            const float along = q.x * axis.x + q.y * axis.y + q.z * axis.z;
            const math::quat twist{q.w, axis.x * along, axis.y * along, axis.z * along};
            const float length_squared = math::dot(twist, twist);
            if (length_squared <= weight_epsilon)
            {
                return math::quat{};
            }
            return math::normalize(twist);
        }
    } // namespace

    graph_instance::graph_instance(std::shared_ptr<const animation_graph> graph,
                                   std::shared_ptr<const skeleton> skeleton,
                                   std::span<const std::shared_ptr<const animation_clip>> clips)
        : m_graph{std::move(graph)}, m_skeleton{std::move(skeleton)}, m_clips{clips.begin(), clips.end()}
    {
        if (!m_graph)
        {
            return;
        }
        std::string reason;
        if (!m_graph->validate(&reason))
        {
            LOG_ERR("animation graph: %s; nothing of it plays", reason.c_str());
            m_graph.reset();
            return;
        }

        m_motion_clips.assign(m_graph->motions.size(), nullptr);
        m_matchers.resize(m_graph->motions.size());
        for (std::size_t m = 0; m < m_graph->motions.size(); ++m)
        {
            const graph_motion& motion = m_graph->motions[m];
            if (motion.kind == motion_kind::motion_matching)
            {
                m_matching_motions.push_back(m);
            }
            if (motion.kind != motion_kind::clip)
            {
                continue;
            }
            for (const auto& clip : m_clips)
            {
                if (clip && clip->name() == motion.clip)
                {
                    m_motion_clips[m] = clip.get();
                    break;
                }
            }
            if (m_motion_clips[m] == nullptr)
            {
                LOG_WRN("animation graph: no clip is named '%s'; it plays the bind pose", motion.clip.c_str());
            }
        }

        m_parameters.reserve(m_graph->parameters.size());
        for (const graph_parameter& parameter : m_graph->parameters)
        {
            m_parameters.push_back(parameter.default_value);
        }

        const std::size_t joint_count = m_skeleton ? m_skeleton->joint_count() : 0;
        if (m_graph->root_motion.enabled())
        {
            m_root_joint = m_skeleton ? m_skeleton->find_joint(m_graph->root_motion.joint) : no_joint;
            if (m_root_joint == no_joint)
            {
                LOG_WRN("animation graph: its root motion joint '%s' is not in the skeleton; it takes no root motion",
                        m_graph->root_motion.joint.c_str());
            }
        }
        const auto joint_named = [this](const std::string& name, const char* what)
        {
            const std::size_t joint = m_skeleton ? m_skeleton->find_joint(name) : no_joint;
            if (joint == no_joint)
            {
                LOG_WRN("animation graph: its %s joint '%s' is not in the skeleton", what, name.c_str());
            }
            return joint;
        };
        m_ik.resize(m_graph->ik.size());
        for (std::size_t i = 0; i < m_ik.size(); ++i)
        {
            const ik_setting& setting = m_graph->ik[i];
            m_ik[i].joint = joint_named(setting.joint, "IK");
            if (setting.kind == ik_kind::fabrik)
            {
                m_ik[i].root = joint_named(setting.root, "IK chain root");
            }
        }
        if (!m_graph->foot_placement.pelvis.empty())
        {
            m_pelvis = joint_named(m_graph->foot_placement.pelvis, "pelvis");
        }
        resolve_full_body(joint_named);

        const warping_settings& warping = m_graph->warping;
        if (warping.enabled() && m_skeleton)
        {
            m_warping = true;
            m_warp.pelvis = joint_named(warping.pelvis, "warping pelvis");
            for (const std::string& foot : warping.feet)
            {
                m_warp.feet.push_back(joint_named(foot, "warping foot"));
            }
            for (const std::string& joint : warping.spine)
            {
                m_warp.spine.push_back(joint_named(joint, "warping spine"));
            }
            m_warp.up = math::normalize(warping.up);
            m_warp.forward = math::normalize(warping.forward - m_warp.up * math::dot(warping.forward, m_warp.up));
            m_warp.max_drop = warping.max_drop;
            if (warping.speed_parameter != no_graph_index && m_root_joint == no_joint)
            {
                LOG_WRN("animation graph: its stride warping measures the animated speed from root motion, which it "
                        "has none of; its strides keep their length");
            }
        }

        // The distance curves of the clips distance matching states play.
        m_distance_curves.resize(m_graph->motions.size());
        for (const graph_layer& layer : m_graph->layers)
        {
            for (const graph_state& state : layer.states)
            {
                if (state.distance_parameter == no_graph_index)
                {
                    continue;
                }
                const animation_clip* clip = m_motion_clips[state.motion];
                if (m_root_joint == no_joint)
                {
                    LOG_WRN("animation graph: state '%s' matches distance, which it measures by root motion, which the "
                            "graph has none of; time plays it",
                            state.name.c_str());
                    continue;
                }
                if (clip != nullptr && m_distance_curves[state.motion].times.empty())
                {
                    m_distance_curves[state.motion] =
                        build_distance_curve(*clip, m_root_joint, m_graph->root_motion.up);
                }
            }
        }

        m_layers.resize(m_graph->layers.size());
        for (std::size_t l = 0; l < m_layers.size(); ++l)
        {
            const graph_layer& source = m_graph->layers[l];
            layer_state& layer = m_layers[l];
            layer.weight = std::clamp(source.weight, 0.0f, 1.0f);
            layer.active.push_back(active_state{source.entry_state});

            if (source.mask.empty())
            {
                continue;
            }
            // Each joint takes the entry naming it, else the nearest
            // ancestor's entry that reaches its children, else nothing.
            std::vector<std::size_t> entry_of(joint_count, no_graph_index);
            for (std::size_t e = 0; e < source.mask.size(); ++e)
            {
                const std::size_t joint = m_skeleton ? m_skeleton->find_joint(source.mask[e].joint) : no_joint;
                if (joint == no_joint)
                {
                    LOG_WRN("animation graph: layer '%s' masks the joint '%s', which the skeleton does not have",
                            source.name.c_str(),
                            source.mask[e].joint.c_str());
                    continue;
                }
                entry_of[joint] = e;
            }
            const std::vector<skeleton_joint>& joints = m_skeleton->joints();
            layer.mask.assign(joint_count, 0.0f);
            for (std::size_t j = 0; j < joint_count; ++j)
            {
                if (entry_of[j] != no_graph_index)
                {
                    layer.mask[j] = source.mask[entry_of[j]].weight;
                    continue;
                }
                // Bounded by the joint count: the skeleton breaks any cycle.
                std::size_t ancestor = joints[j].parent;
                for (std::size_t depth = 0; ancestor != no_joint && depth < joint_count; ++depth)
                {
                    const std::size_t e = entry_of[ancestor];
                    if (e != no_graph_index)
                    {
                        layer.mask[j] = source.mask[e].include_children ? source.mask[e].weight : 0.0f;
                        break;
                    }
                    ancestor = joints[ancestor].parent;
                }
            }
        }
    }

    bool graph_instance::is_valid() const noexcept
    {
        return m_graph != nullptr;
    }

    const std::shared_ptr<const animation_graph>& graph_instance::graph() const noexcept
    {
        return m_graph;
    }

    std::size_t graph_instance::find_parameter(std::string_view name) const noexcept
    {
        return m_graph ? m_graph->find_parameter(name) : no_graph_index;
    }

    bool graph_instance::set_parameter(std::size_t parameter, float value) noexcept
    {
        if (parameter >= m_parameters.size())
        {
            return false;
        }
        switch (m_graph->parameters[parameter].type)
        {
        case parameter_type::float_value:
            m_parameters[parameter] = value;
            break;
        case parameter_type::int_value:
            m_parameters[parameter] = std::round(value);
            break;
        case parameter_type::bool_value:
        case parameter_type::trigger:
            m_parameters[parameter] = value != 0.0f ? 1.0f : 0.0f;
            break;
        }
        return true;
    }

    float graph_instance::parameter(std::size_t parameter) const noexcept
    {
        return parameter < m_parameters.size() ? m_parameters[parameter] : 0.0f;
    }

    bool graph_instance::set_float(std::string_view name, float value) noexcept
    {
        return set_parameter(find_parameter(name), value);
    }

    bool graph_instance::set_int(std::string_view name, int value) noexcept
    {
        return set_parameter(find_parameter(name), static_cast<float>(value));
    }

    bool graph_instance::set_bool(std::string_view name, bool value) noexcept
    {
        return set_parameter(find_parameter(name), value ? 1.0f : 0.0f);
    }

    bool graph_instance::set_trigger(std::string_view name) noexcept
    {
        return set_parameter(find_parameter(name), 1.0f);
    }

    bool graph_instance::reset_trigger(std::string_view name) noexcept
    {
        return set_parameter(find_parameter(name), 0.0f);
    }

    float graph_instance::parameter(std::string_view name) const noexcept
    {
        return parameter(find_parameter(name));
    }

    std::size_t graph_instance::layer_count() const noexcept
    {
        return m_layers.size();
    }

    bool graph_instance::set_layer_weight(std::size_t layer, float weight) noexcept
    {
        if (layer >= m_layers.size())
        {
            return false;
        }
        m_layers[layer].weight = std::clamp(weight, 0.0f, 1.0f);
        return true;
    }

    bool graph_instance::set_state(std::size_t layer, std::size_t state, float fade_seconds, transition_blend blend)
    {
        if (layer >= m_layers.size() || state >= m_graph->layers[layer].states.size())
        {
            return false;
        }
        begin(layer, state, fade_seconds, no_graph_index, blend);
        return true;
    }

    void graph_instance::inertialize(float duration) noexcept
    {
        ++m_inertia.generation;
        m_inertia.duration = duration > 0.0f ? duration : 0.0f;
    }

    bool graph_instance::is_inertializing() const noexcept
    {
        return m_pose_inertia.active();
    }

    std::span<const std::size_t> graph_instance::motion_matching_motions() const noexcept
    {
        return m_matching_motions;
    }

    bool graph_instance::set_motion_database(std::size_t motion,
                                             std::shared_ptr<const assets::motion_database> database)
    {
        if (!m_graph || motion >= m_graph->motions.size() ||
            m_graph->motions[motion].kind != motion_kind::motion_matching)
        {
            return false;
        }
        const graph_motion& source = m_graph->motions[motion];
        matcher_state& matcher = m_matchers[motion];
        matcher = matcher_state{};
        matcher.database = std::move(database);
        if (matcher.database == nullptr)
        {
            return true;
        }
        const assets::motion_database& table = *matcher.database;
        bool mirrored = false;
        matcher.clips.assign(table.clips.size(), nullptr);
        for (std::size_t c = 0; c < table.clips.size(); ++c)
        {
            mirrored = mirrored || table.clips[c].mirrored;
            for (const auto& clip : m_clips)
            {
                if (clip && clip->name() == table.clips[c].animation)
                {
                    matcher.clips[c] = clip.get();
                    break;
                }
            }
            if (matcher.clips[c] == nullptr && !table.clips[c].mirrored)
            {
                LOG_WRN("animation graph: motion database '%s' plays the animation '%s', which no clip is; it "
                        "plays the bind pose",
                        source.database.c_str(),
                        table.clips[c].animation.c_str());
            }
        }
        const auto tags_of = [&table, &source](const std::vector<std::string>& names)
        {
            std::uint32_t mask = 0;
            for (const std::string& name : names)
            {
                const std::uint32_t bit = table.tag_mask(name);
                if (bit == 0)
                {
                    LOG_WRN(
                        "animation graph: motion database '%s' has no tag '%s'", source.database.c_str(), name.c_str());
                }
                mask |= bit;
            }
            return mask;
        };
        matcher.required_tags = tags_of(source.required_tags);
        matcher.excluded_tags = tags_of(source.excluded_tags);
        if (mirrored && m_skeleton && !m_mirror.is_valid())
        {
            m_mirror = pose_mirror(*m_skeleton, math::cross(table.up, table.forward));
        }
        return true;
    }

    const assets::motion_database* graph_instance::motion_database(std::size_t motion) const noexcept
    {
        return motion < m_matchers.size() ? m_matchers[motion].database.get() : nullptr;
    }

    void graph_instance::set_motion_trajectory(std::span<const motion_trajectory_point> points)
    {
        m_trajectory.assign(points.begin(), points.end());
    }

    std::span<const motion_trajectory_point> graph_instance::motion_trajectory() const noexcept
    {
        return m_trajectory;
    }

    motion_matching_status graph_instance::motion_matching(std::size_t motion) const noexcept
    {
        motion_matching_status status;
        if (motion >= m_matchers.size())
        {
            return status;
        }
        const matcher_state& matcher = m_matchers[motion];
        status.clip = matcher.clip;
        status.time = matcher.time;
        status.cost = matcher.cost;
        status.searches = matcher.searches;
        status.jumps = matcher.jumps;
        if (matcher.database != nullptr && matcher.clip < matcher.database->clips.size())
        {
            status.frame = assets::motion_database_frame(*matcher.database, matcher.clip, matcher.time);
            status.mirrored = matcher.database->clips[matcher.clip].mirrored;
        }
        return status;
    }

    void graph_instance::advance_matcher(std::size_t motion, float dt)
    {
        matcher_state& matcher = m_matchers[motion];
        if (matcher.stepped == m_advances)
        {
            return;
        }
        matcher.stepped = m_advances;
        matcher.segment_count = 0;
        const assets::motion_database* table = matcher.database.get();
        if (table == nullptr || table->frame_count() == 0)
        {
            return;
        }
        if (matcher.clip >= table->clips.size())
        {
            search_matcher(motion, true);
            return;
        }

        // Play on through the clip: round a loop, or to the end of one that does not.
        const assets::motion_database_clip& range = table->clips[matcher.clip];
        bool forced = false;
        const float to = matcher.time + dt;
        if (to <= range.end)
        {
            matcher.segments[matcher.segment_count++] = matcher_segment{matcher.clip, matcher.time, to};
            matcher.time = to;
        }
        else if (range.loop && range.end > range.start)
        {
            matcher.segments[matcher.segment_count++] = matcher_segment{matcher.clip, matcher.time, range.end};
            const float within = range.start + std::fmod(to - range.end, range.end - range.start);
            matcher.segments[matcher.segment_count++] = matcher_segment{matcher.clip, range.start, within};
            matcher.time = within;
        }
        else
        {
            matcher.segments[matcher.segment_count++] = matcher_segment{matcher.clip, matcher.time, range.end};
            matcher.time = range.end;
            forced = true;
        }
        // Past the last frame of a clip that does not loop nothing carries on: search at once.
        if (!range.loop && range.frame_count > 0)
        {
            const float last = table->frame_times[range.first_frame + range.frame_count - 1];
            forced = forced || matcher.time > last + 0.5f / table->sample_rate;
        }
        matcher.since_search += dt;
        if (forced || matcher.since_search >= m_graph->motions[motion].search_interval)
        {
            search_matcher(motion, forced);
        }
    }

    void graph_instance::search_matcher(std::size_t motion, bool forced)
    {
        matcher_state& matcher = m_matchers[motion];
        const assets::motion_database& table = *matcher.database;
        const graph_motion& source = m_graph->motions[motion];
        matcher.since_search = 0.0f;

        // The query: the frame playing (the first, before any), with the
        // trajectory asked for in place of its own.
        const std::size_t current = matcher.clip < table.clips.size()
                                        ? assets::motion_database_frame(table, matcher.clip, matcher.time)
                                        : assets::motion_database::npos;
        assets::motion_frame_features(table, current != assets::motion_database::npos ? current : 0, m_raw_query);
        if (!m_trajectory.empty())
        {
            std::size_t offset = 0;
            for (const assets::motion_feature& feature : table.features)
            {
                if (feature.kind == assets::motion_feature_kind::trajectory_position)
                {
                    const math::vec2 at = sample_trajectory(m_trajectory, feature.time).position;
                    m_raw_query[offset] = at.x;
                    m_raw_query[offset + 1] = at.y;
                }
                else if (feature.kind == assets::motion_feature_kind::trajectory_facing)
                {
                    const math::vec2 facing = sample_trajectory(m_trajectory, feature.time).facing;
                    m_raw_query[offset] = facing.x;
                    m_raw_query[offset + 1] = facing.y;
                }
                offset += assets::motion_feature_dimensions(feature.kind);
            }
        }
        assets::normalize_motion_query(table, m_raw_query, m_query);

        assets::motion_search search;
        search.query = m_query;
        search.continuing = forced ? assets::motion_database::npos : current;
        search.switch_cost = source.switch_cost;
        search.required_tags = matcher.required_tags;
        search.excluded_tags = matcher.excluded_tags;
        const assets::motion_match match = assets::search_motion_database(table, search);
        ++matcher.searches;
        if (match.frame == assets::motion_database::npos)
        {
            return;
        }
        matcher.cost = match.cost;
        const std::size_t clip = table.frame_clips[match.frame];
        // A frame next to the one playing carries it on: no jump.
        const bool beside = !forced && current != assets::motion_database::npos && clip == matcher.clip &&
                            (match.frame + 1 >= current && match.frame <= current + 1);
        if (beside)
        {
            return;
        }
        const bool first = matcher.clip >= table.clips.size();
        // Where the playhead stood within its frame it stands within the new one, so the pose and its
        // velocity carry on in step and the inertialization starts from no difference where the frames match.
        float within = 0.0f;
        if (!first && current != assets::motion_database::npos)
        {
            const float half = 0.5f / table.sample_rate;
            within = std::clamp(matcher.time - table.frame_times[current], -half, half);
        }
        matcher.clip = clip;
        matcher.time = std::clamp(table.frame_times[match.frame] + within,
                                  table.clips[clip].start,
                                  std::max(table.clips[clip].start, table.clips[clip].end));
        if (!first)
        {
            ++matcher.jumps;
            // A frame that poses the character as the one playing does (the same step of a loop, say) takes
            // its place at once: there is no difference to blend, and an inertialization would only carry
            // the velocities of the moments either side of the jump into the pose.
            if (source.blend_time > 0.0f && !same_pose(table, current, match.frame))
            {
                inertialize(source.blend_time);
            }
        }
    }

    graph_instance::root_delta graph_instance::matcher_root_delta(std::size_t motion) const
    {
        const matcher_state& matcher = m_matchers[motion];
        root_delta total;
        for (std::size_t i = 0; i < matcher.segment_count; ++i)
        {
            const matcher_segment& segment = matcher.segments[i];
            const animation_clip* clip = segment.clip < matcher.clips.size() ? matcher.clips[segment.clip] : nullptr;
            if (clip == nullptr)
            {
                continue;
            }
            const bool mirrored = matcher.database->clips[segment.clip].mirrored && m_mirror.is_valid();
            const root_delta step = segment_delta(*clip, segment.from, segment.to, mirrored);
            total = root_delta{total.translation + total.rotation * step.translation,
                               math::normalize(total.rotation * step.rotation)};
        }
        return total;
    }

    graph_layer_status graph_instance::status(std::size_t layer) const noexcept
    {
        graph_layer_status out;
        if (layer >= m_layers.size() || m_layers[layer].active.empty())
        {
            return out;
        }
        const layer_state& state = m_layers[layer];
        const active_state& current = state.active.back();
        out.state = current.state;
        out.normalized_time = current.time;
        out.weight = state.weight;
        out.transition = state.transition;
        if (state.active.size() > 1)
        {
            out.previous_state = state.source;
            out.transition_progress = current.weight;
        }
        return out;
    }

    std::string_view graph_instance::state_name(std::size_t layer) const noexcept
    {
        const graph_layer_status current = status(layer);
        if (current.state == no_graph_index)
        {
            return {};
        }
        return m_graph->layers[layer].states[current.state].name;
    }

    float graph_instance::motion_length(std::size_t motion) const
    {
        const graph_motion& m = m_graph->motions[motion];
        if (m.kind == motion_kind::motion_matching)
        {
            // Its normalised time counts seconds.
            return 1.0f;
        }
        if (m.kind == motion_kind::clip)
        {
            const animation_clip* clip = m_motion_clips[motion];
            const float speed = std::abs(m.speed);
            if (clip == nullptr || speed <= weight_epsilon)
            {
                return 0.0f;
            }
            return clip->duration() / speed;
        }
        std::vector<float> weights;
        motion_weights(motion, weights);
        float length = 0.0f;
        for (std::size_t c = 0; c < m.children.size(); ++c)
        {
            if (weights[c] > 0.0f)
            {
                length += weights[c] * motion_length(m.children[c].motion);
            }
        }
        return length;
    }

    bool graph_instance::motion_loops(std::size_t motion) const
    {
        const graph_motion& m = m_graph->motions[motion];
        if (m.kind == motion_kind::motion_matching)
        {
            return true;
        }
        if (m.kind == motion_kind::clip)
        {
            return m.loop;
        }
        return std::all_of(m.children.begin(),
                           m.children.end(),
                           [this](const blend_child& child) { return motion_loops(child.motion); });
    }

    void graph_instance::motion_weights(std::size_t motion, std::vector<float>& out) const
    {
        const graph_motion& m = m_graph->motions[motion];
        const std::size_t count = m.children.size();
        out.assign(count, 0.0f);
        if (count == 0)
        {
            return;
        }
        if (count == 1)
        {
            out[0] = 1.0f;
            return;
        }

        if (m.kind == motion_kind::blend_1d)
        {
            // The children on either side of the value; beyond the ends, the end.
            const float value = parameter(m.parameter_x);
            std::size_t below = no_graph_index;
            std::size_t above = no_graph_index;
            for (std::size_t c = 0; c < count; ++c)
            {
                const float position = m.children[c].position.x;
                if (position <= value && (below == no_graph_index || position > m.children[below].position.x))
                {
                    below = c;
                }
                if (position >= value && (above == no_graph_index || position < m.children[above].position.x))
                {
                    above = c;
                }
            }
            if (below == no_graph_index || above == no_graph_index || below == above)
            {
                out[below != no_graph_index ? below : above] = 1.0f;
                return;
            }
            const float low = m.children[below].position.x;
            const float high = m.children[above].position.x;
            const float t = high > low ? (value - low) / (high - low) : 0.0f;
            out[below] = 1.0f - t;
            out[above] = t;
            return;
        }

        // Gradient-band interpolation: each child's weight is how far the
        // point stands on its side of the band towards every other child.
        const math::vec2 point{parameter(m.parameter_x), parameter(m.parameter_y)};
        float total = 0.0f;
        for (std::size_t i = 0; i < count; ++i)
        {
            const math::vec2 from = m.children[i].position;
            float weight = 1.0f;
            for (std::size_t j = 0; j < count && weight > 0.0f; ++j)
            {
                if (j == i)
                {
                    continue;
                }
                const math::vec2 edge = m.children[j].position - from;
                const float length_squared = math::dot(edge, edge);
                if (length_squared <= weight_epsilon)
                {
                    continue;
                }
                const float along = math::dot(point - from, edge) / length_squared;
                weight = std::min(weight, std::clamp(1.0f - along, 0.0f, 1.0f));
            }
            out[i] = weight;
            total += weight;
        }
        if (total > weight_epsilon)
        {
            for (float& weight : out)
            {
                weight /= total;
            }
            return;
        }
        // Children at one place give no band: take the nearest.
        std::size_t nearest = 0;
        for (std::size_t c = 1; c < count; ++c)
        {
            if (math::distance(point, m.children[c].position) < math::distance(point, m.children[nearest].position))
            {
                nearest = c;
            }
        }
        out[nearest] = 1.0f;
    }

    void graph_instance::collect(std::size_t motion,
                                 float normalized_time,
                                 float weight,
                                 std::vector<clip_sample>& out) const
    {
        if (weight <= 0.0f)
        {
            return;
        }
        const graph_motion& m = m_graph->motions[motion];
        if (m.kind == motion_kind::motion_matching)
        {
            const matcher_state& matcher = m_matchers[motion];
            if (matcher.database == nullptr || matcher.clip >= matcher.clips.size())
            {
                out.push_back(clip_sample{nullptr, 0.0f, weight});
                return;
            }
            out.push_back(clip_sample{matcher.clips[matcher.clip],
                                      matcher.time,
                                      weight,
                                      matcher.database->clips[matcher.clip].mirrored && m_mirror.is_valid()});
            return;
        }
        if (m.kind == motion_kind::clip)
        {
            const animation_clip* clip = m_motion_clips[motion];
            const float duration = clip != nullptr ? clip->duration() : 0.0f;
            float phase = m.loop ? fraction(normalized_time) : std::clamp(normalized_time, 0.0f, 1.0f);
            if (m.speed < 0.0f)
            {
                phase = 1.0f - phase;
            }
            out.push_back(clip_sample{clip, phase * duration, weight});
            return;
        }
        std::vector<float> weights;
        motion_weights(motion, weights);
        for (std::size_t c = 0; c < m.children.size(); ++c)
        {
            collect(m.children[c].motion, normalized_time, weight * weights[c], out);
        }
    }

    void graph_instance::collect_layer(std::size_t layer, std::vector<clip_sample>& out) const
    {
        out.clear();
        const layer_state& state = m_layers[layer];
        if (state.active.empty())
        {
            return;
        }
        float total = 0.0f;
        for (const active_state& active : state.active)
        {
            total += active.weight;
        }
        const std::vector<graph_state>& states = m_graph->layers[layer].states;
        if (total <= weight_epsilon)
        {
            const active_state& current = state.active.back();
            collect(states[current.state].motion, current.time, 1.0f, out);
            return;
        }
        for (const active_state& active : state.active)
        {
            collect(states[active.state].motion, active.time, active.weight / total, out);
        }
    }

    std::optional<float> graph_instance::distance_matched_time(const graph_state& state) const
    {
        if (state.distance_parameter == no_graph_index || state.motion >= m_distance_curves.size())
        {
            return std::nullopt;
        }
        const distance_curve& curve = m_distance_curves[state.motion];
        const animation_clip* clip = m_motion_clips[state.motion];
        if (curve.times.empty() || clip == nullptr || clip->duration() <= weight_epsilon)
        {
            return std::nullopt;
        }
        const float total = curve.total();
        const float value = parameter(state.distance_parameter);
        const float travelled = state.distance == distance_mode::stop ? total - value : value;
        return curve.time_at(std::clamp(travelled, 0.0f, total)) / clip->duration();
    }

    const distance_curve* graph_instance::distance_curve_of(std::size_t motion) const noexcept
    {
        return motion < m_distance_curves.size() && !m_distance_curves[motion].times.empty()
                   ? &m_distance_curves[motion]
                   : nullptr;
    }

    float graph_instance::state_speed(const graph_state& state) const
    {
        const float scale = state.speed_parameter != no_graph_index ? parameter(state.speed_parameter) : 1.0f;
        return state.speed * scale;
    }

    bool graph_instance::conditions_hold(const graph_transition& transition) const
    {
        if (transition.conditions.empty() && !transition.has_exit_time)
        {
            return false;
        }
        for (const transition_condition& condition : transition.conditions)
        {
            const float value = parameter(condition.parameter);
            bool holds = false;
            switch (condition.test)
            {
            case condition_test::greater:
                holds = value > condition.value;
                break;
            case condition_test::less:
                holds = value < condition.value;
                break;
            case condition_test::equals:
                holds = std::abs(value - condition.value) <= equals_tolerance;
                break;
            case condition_test::not_equals:
                holds = std::abs(value - condition.value) > equals_tolerance;
                break;
            case condition_test::is_true:
                holds = value != 0.0f;
                break;
            case condition_test::is_false:
                holds = value == 0.0f;
                break;
            }
            if (!holds)
            {
                return false;
            }
        }
        return true;
    }

    const graph_instance::active_state* graph_instance::active_of(const layer_state& layer, std::size_t state) const
    {
        // The newest entry of the state: an older one is fading out.
        for (auto it = layer.active.rbegin(); it != layer.active.rend(); ++it)
        {
            if (it->state == state)
            {
                return &*it;
            }
        }
        return nullptr;
    }

    bool graph_instance::try_transitions(std::size_t layer, std::size_t from_state, bool any_state)
    {
        const graph_layer& source = m_graph->layers[layer];
        layer_state& state = m_layers[layer];
        const std::size_t current = state.active.back().state;
        const bool transitioning = state.transition != no_graph_index;

        for (std::size_t t = 0; t < source.transitions.size(); ++t)
        {
            const graph_transition& transition = source.transitions[t];
            if (any_state ? transition.from != no_graph_index : transition.from != from_state)
            {
                continue;
            }
            // Never into the state already entered, from anywhere but itself
            // outside a transition (a state may restart itself).
            if (transition.to == current && (any_state || transitioning))
            {
                continue;
            }
            const active_state* from = active_of(state, any_state ? current : from_state);
            if (from == nullptr || !conditions_hold(transition))
            {
                continue;
            }
            if (transition.has_exit_time)
            {
                const bool loops = motion_loops(source.states[from->state].motion);
                bool reached = false;
                if (loops && transition.exit_time < 1.0f)
                {
                    // At that point of every loop.
                    reached = std::floor(from->previous_time - transition.exit_time) <
                              std::floor(from->time - transition.exit_time);
                }
                else
                {
                    reached = from->time >= transition.exit_time;
                }
                if (!reached)
                {
                    continue;
                }
            }
            for (const transition_condition& condition : transition.conditions)
            {
                if (m_graph->parameters[condition.parameter].type == parameter_type::trigger)
                {
                    m_parameters[condition.parameter] = 0.0f;
                }
            }
            m_taken.push_back(graph_transition_event{layer, any_state ? current : from_state, transition.to, t});
            begin(layer, transition.to, transition.duration, t, transition.blend);
            return true;
        }
        return false;
    }

    void graph_instance::begin(
        std::size_t layer, std::size_t state, float fade_seconds, std::size_t transition, transition_blend blend)
    {
        layer_state& target = m_layers[layer];
        active_state fresh{state};
        if (blend == transition_blend::inertialize && fade_seconds > 0.0f)
        {
            inertialize(fade_seconds);
        }
        if (!(fade_seconds > 0.0f) || target.active.empty() || blend == transition_blend::inertialize)
        {
            target.active.clear();
            target.active.push_back(fresh);
            target.transition = no_graph_index;
            target.source = no_graph_index;
            return;
        }
        const float rate = 1.0f / fade_seconds;
        target.source = target.active.back().state;
        for (active_state& active : target.active)
        {
            active.target_weight = 0.0f;
            active.fade_rate = rate;
        }
        fresh.weight = 0.0f;
        fresh.target_weight = 1.0f;
        fresh.fade_rate = rate;
        target.active.push_back(fresh);
        target.transition = transition;

        while (target.active.size() > max_active_states)
        {
            const auto faintest =
                std::min_element(target.active.begin(),
                                 target.active.end() - 1,
                                 [](const active_state& a, const active_state& b) { return a.weight < b.weight; });
            target.active.erase(faintest);
        }
    }

    void graph_instance::advance(float delta_seconds)
    {
        if (!m_graph)
        {
            return;
        }
        m_taken.clear();
        m_fired.clear();
        const float dt = std::max(delta_seconds, 0.0f);
        m_clock += dt;
        ++m_advances;
        for (std::size_t i = 0; i < m_ik.size(); ++i)
        {
            ik_state& ik = m_ik[i];
            const float blend_time = m_graph->ik[i].blend_time;
            if (blend_time > 0.0f && ik.weight != ik.target_weight)
            {
                const float step = dt / blend_time;
                ik.weight = ik.weight < ik.target_weight ? std::min(ik.weight + step, ik.target_weight)
                                                         : std::max(ik.weight - step, ik.target_weight);
            }
        }
        for (std::size_t l = 0; l < m_layers.size(); ++l)
        {
            const graph_layer& source = m_graph->layers[l];
            layer_state& layer = m_layers[l];

            for (active_state& active : layer.active)
            {
                active.previous_time = active.time;
                const graph_state& state = source.states[active.state];
                if (m_graph->motions[state.motion].kind == motion_kind::motion_matching)
                {
                    advance_matcher(state.motion, dt * std::max(state_speed(state), 0.0f));
                }
                const float length = motion_length(state.motion);
                if (const std::optional<float> matched = distance_matched_time(state); matched.has_value())
                {
                    // The distance sets the playhead, which never goes back.
                    // Entering, it starts there: the root moves on from it.
                    // A stop also plays on by time, so it ends however the
                    // character moves, and lands on its mark when its own
                    // root motion moves the character.
                    if (active.time <= 0.0f)
                    {
                        active.previous_time = *matched;
                        active.time = *matched;
                    }
                    else if (state.distance == distance_mode::stop && length > weight_epsilon)
                    {
                        active.time += dt * std::max(state_speed(state), 0.0f) / length;
                    }
                    active.time = std::max(active.time, *matched);
                }
                else if (length > weight_epsilon)
                {
                    active.time += dt * state_speed(state) / length;
                    // A state played backwards counts down, never below its start.
                    active.time = std::max(active.time, 0.0f);
                }
                if (active.weight != active.target_weight)
                {
                    const float step = active.fade_rate * dt;
                    active.weight = active.weight < active.target_weight
                                        ? std::min(active.weight + step, active.target_weight)
                                        : std::max(active.weight - step, active.target_weight);
                }
            }

            // States faded all the way out are done (the newest stays).
            layer.active.erase(std::remove_if(layer.active.begin(),
                                              layer.active.end() - 1,
                                              [](const active_state& a)
                                              { return a.weight <= 0.0f && a.target_weight <= 0.0f; }),
                               layer.active.end() - 1);
            if (layer.active.size() == 1 && layer.active.back().weight >= layer.active.back().target_weight)
            {
                layer.transition = no_graph_index;
                layer.source = no_graph_index;
            }
        }

        // Measured over the step the states just played, before a
        // transition replaces any of them.
        measure_root_motion();
        if (m_warping)
        {
            warp_root_motion(dt);
        }
        collect_events();

        for (std::size_t l = 0; l < m_layers.size(); ++l)
        {
            const graph_layer& source = m_graph->layers[l];
            layer_state& layer = m_layers[l];
            const std::size_t current = layer.active.back().state;
            if (layer.transition == no_graph_index)
            {
                if (!try_transitions(l, current, false))
                {
                    try_transitions(l, current, true);
                }
                continue;
            }

            const std::size_t from = layer.source;
            bool taken = false;
            switch (source.transitions[layer.transition].interruption)
            {
            case interruption_source::none:
                continue;
            case interruption_source::source:
                taken = try_transitions(l, from, false);
                break;
            case interruption_source::destination:
                taken = try_transitions(l, current, false);
                break;
            case interruption_source::source_then_destination:
                taken = try_transitions(l, from, false) || try_transitions(l, current, false);
                break;
            case interruption_source::destination_then_source:
                taken = try_transitions(l, current, false) || try_transitions(l, from, false);
                break;
            }
            if (!taken)
            {
                try_transitions(l, current, true);
            }
        }
    }

    std::span<const graph_transition_event> graph_instance::transitions_taken() const noexcept
    {
        return m_taken;
    }

    std::span<const fired_clip_event> graph_instance::events() const noexcept
    {
        return m_fired;
    }

    void graph_instance::motion_events(std::size_t motion, float from, float to, float weight, std::size_t layer)
    {
        const graph_motion& m = m_graph->motions[motion];
        if (m.kind == motion_kind::motion_matching)
        {
            const matcher_state& matcher = m_matchers[motion];
            for (std::size_t i = 0; i < matcher.segment_count; ++i)
            {
                const matcher_segment& segment = matcher.segments[i];
                const animation_clip* clip =
                    segment.clip < matcher.clips.size() ? matcher.clips[segment.clip] : nullptr;
                if (clip == nullptr || clip->events().empty())
                {
                    continue;
                }
                m_crossed.clear();
                clip->collect_events(segment.from, segment.to, false, m_crossed);
                for (const clip_event* event : m_crossed)
                {
                    m_fired.push_back(fired_clip_event{event, clip, weight, layer});
                }
            }
            return;
        }
        if (m.kind != motion_kind::clip)
        {
            // One playhead for every child: the leading child's events stand
            // for the blend's.
            std::vector<float> weights;
            motion_weights(motion, weights);
            const auto leader = std::max_element(weights.begin(), weights.end());
            if (leader != weights.end() && *leader > 0.0f)
            {
                motion_events(
                    m.children[static_cast<std::size_t>(leader - weights.begin())].motion, from, to, weight, layer);
            }
            return;
        }
        const animation_clip* clip = m_motion_clips[motion];
        if (clip == nullptr || clip->events().empty())
        {
            return;
        }
        // The clip times the normalised phases stand at, unwrapped on a loop
        // and counting down on a clip the motion plays backwards.
        const double duration = clip->duration();
        const auto clip_time = [&m, duration](double phase)
        { return (m.speed < 0.0f ? 1.0 - phase : phase) * duration; };
        double start = from;
        double end = to;
        if (!m.loop)
        {
            start = std::clamp(start, 0.0, 1.0);
            end = std::clamp(end, 0.0, 1.0);
        }
        m_crossed.clear();
        clip->collect_events(clip_time(start), clip_time(end), m.loop, m_crossed);
        for (const clip_event* event : m_crossed)
        {
            m_fired.push_back(fired_clip_event{event, clip, weight, layer});
        }
    }

    void graph_instance::collect_events()
    {
        for (std::size_t l = 0; l < m_layers.size(); ++l)
        {
            const layer_state& layer = m_layers[l];
            if (layer.weight <= 0.0f || layer.active.empty())
            {
                continue;
            }
            float total = 0.0f;
            for (const active_state& active : layer.active)
            {
                total += active.weight;
            }
            const std::vector<graph_state>& states = m_graph->layers[l].states;
            for (const active_state& active : layer.active)
            {
                const float share =
                    total > weight_epsilon ? active.weight / total : (&active == &layer.active.back() ? 1.0f : 0.0f);
                if (share <= 0.0f)
                {
                    continue;
                }
                motion_events(states[active.state].motion, active.previous_time, active.time, share * layer.weight, l);
            }
        }
    }

    std::size_t graph_instance::ik_count() const noexcept
    {
        return m_ik.size();
    }

    std::size_t graph_instance::find_ik(std::string_view name) const noexcept
    {
        return m_graph ? m_graph->find_ik(name) : no_graph_index;
    }

    std::size_t graph_instance::ik_joint(std::size_t ik) const noexcept
    {
        return ik < m_ik.size() ? m_ik[ik].joint : no_joint;
    }

    bool graph_instance::set_ik_target(std::size_t ik, const math::vec3& target, float weight) noexcept
    {
        if (ik >= m_ik.size())
        {
            return false;
        }
        ik_state& state = m_ik[ik];
        const float wanted = std::clamp(weight, 0.0f, 1.0f);
        state.target_weight = wanted;
        if (m_graph->ik[ik].blend_time > 0.0f)
        {
            // Easing out keeps the target it eases out from.
            if (wanted > 0.0f || state.weight <= 0.0f)
            {
                state.target = target;
            }
            return true;
        }
        state.target = target;
        state.weight = wanted;
        return true;
    }

    bool graph_instance::set_ik_rotation(std::size_t ik, const math::quat* rotation) noexcept
    {
        if (ik >= m_ik.size())
        {
            return false;
        }
        m_ik[ik].has_rotation = rotation != nullptr;
        if (rotation != nullptr)
        {
            m_ik[ik].rotation = math::normalize(*rotation);
        }
        return true;
    }

    void
    graph_instance::resolve_full_body(const std::function<std::size_t(const std::string&, const char*)>& joint_named)
    {
        const bool any = std::any_of(m_graph->ik.begin(),
                                     m_graph->ik.end(),
                                     [](const ik_setting& setting) { return setting.kind == ik_kind::full_body; });
        if (!any || !m_skeleton)
        {
            return;
        }
        const full_body_ik_settings& source = m_graph->full_body;
        const std::size_t count = m_skeleton->joint_count();
        const std::string& root = source.root.empty() ? m_graph->foot_placement.pelvis : source.root;
        m_full_body.root = root.empty() ? no_joint : joint_named(root, "full-body root");
        m_full_body.iterations = source.iterations;
        m_full_body.stiffness.assign(count, 0.0f);
        for (const joint_stiffness& stiffness : source.stiffness)
        {
            const std::size_t joint = joint_named(stiffness.joint, "full-body stiffness");
            if (joint < count)
            {
                m_full_body.stiffness[joint] = stiffness.value;
            }
        }
        for (const ik_setting& setting : m_graph->ik)
        {
            m_full_body_feet = m_full_body_feet || (setting.kind == ik_kind::full_body && setting.ground.enabled);
        }
        if (source.ragdoll.empty())
        {
            return;
        }
#if ALPHA_WITH_PHYSICS
        const std::shared_ptr<const physics::ragdoll_asset> ragdoll = physics::load_ragdoll(source.ragdoll);
        if (ragdoll)
        {
            m_full_body.limits = joint_limits_from_ragdoll(*m_skeleton, ragdoll->settings);
        }
        else
        {
            LOG_WRN("animation graph: its full-body ragdoll '%s' cannot be read; its joints turn freely",
                    source.ragdoll.c_str());
        }
#else
        LOG_WRN("animation graph: its full-body ragdoll '%s' needs the engine's physics; its joints turn freely",
                source.ragdoll.c_str());
#endif
    }

    float graph_instance::ik_weight(std::size_t ik) const noexcept
    {
        return ik < m_ik.size() ? m_ik[ik].weight : 0.0f;
    }

    bool graph_instance::set_ik_normal(std::size_t ik, const math::vec3* normal) noexcept
    {
        if (ik >= m_ik.size())
        {
            return false;
        }
        m_ik[ik].has_normal = false;
        if (normal != nullptr && math::length(*normal) > weight_epsilon)
        {
            m_ik[ik].has_normal = true;
            m_ik[ik].normal = math::normalize(*normal);
        }
        return true;
    }

    const math::trs* graph_instance::ik_source(std::size_t ik) const noexcept
    {
        return ik < m_ik.size() && m_has_ik_sources ? &m_ik[ik].source : nullptr;
    }

    void graph_instance::set_pelvis_offset(const math::vec3& offset) noexcept
    {
        m_pelvis_offset = offset;
    }

    const math::vec3& graph_instance::pelvis_offset() const noexcept
    {
        return m_pelvis_offset;
    }

    const math::trs& graph_instance::root_motion() const noexcept
    {
        return m_root_motion;
    }

    float graph_instance::stride_scale() const noexcept
    {
        return m_stride_scale;
    }

    float graph_instance::orientation_angle() const noexcept
    {
        return m_warp_angle;
    }

    void graph_instance::warp_root_motion(float dt)
    {
        const warping_settings& warping = m_graph->warping;
        m_warp_angle = 0.0f;
        if (warping.direction_parameter != no_graph_index)
        {
            const float angle = parameter(warping.direction_parameter) * 0.017453292f;
            m_warp_angle = std::clamp(angle, -warping.max_angle, warping.max_angle);
        }
        m_stride_scale = 1.0f;
        if (warping.speed_parameter != no_graph_index && m_root_joint != no_joint && dt > 0.0f)
        {
            math::vec3 moved = m_root_motion.translation;
            moved -= m_warp.up * math::dot(moved, m_warp.up);
            m_stride_scale = stride_scale_for(parameter(warping.speed_parameter), math::length(moved) / dt);
        }
        // Root motion moves the character as the warped pose walks: as far
        // as the stride's scale takes it, towards the direction of motion.
        const float half = m_warp_angle * 0.5f;
        const float s = std::sin(half);
        const math::quat turn{std::cos(half), m_warp.up.x * s, m_warp.up.y * s, m_warp.up.z * s};
        m_root_motion.translation = turn * (m_root_motion.translation * m_stride_scale);
    }

    float graph_instance::stride_scale_for(float speed, float animated_speed) const noexcept
    {
        return animation::stride_scale(speed, animated_speed, m_graph->warping.min_scale, m_graph->warping.max_scale);
    }

    std::size_t graph_instance::root_motion_joint() const noexcept
    {
        return m_root_joint;
    }

    math::trs graph_instance::root_local(const animation_clip& clip, float time, bool mirrored) const
    {
        if (mirrored)
        {
            // The whole pose mirrored: the root's mirror depends on its counterpart and its parents.
            std::vector<math::trs> pose = m_skeleton->bind_pose();
            clip.sample(time, pose);
            m_mirror.apply(pose);
            return pose[m_root_joint];
        }
        math::trs local = m_skeleton->joints()[m_root_joint].bind_pose;
        for (const joint_track& track : clip.tracks())
        {
            if (track.joint != m_root_joint)
            {
                continue;
            }
            if (!track.translation.empty())
            {
                local.translation = track.translation.sample(time);
            }
            if (!track.rotation.empty())
            {
                local.rotation = track.rotation.sample(time);
            }
        }
        return local;
    }

    graph_instance::root_delta
    graph_instance::segment_delta(const animation_clip& clip, float from_time, float to_time, bool mirrored) const
    {
        const root_motion_settings& settings = m_graph->root_motion;
        const math::trs from = root_local(clip, from_time, mirrored);
        const math::trs to = root_local(clip, to_time, mirrored);
        root_delta delta;
        math::vec3 moved = to.translation - from.translation;
        if (settings.rotation == root_rotation::yaw)
        {
            const math::quat from_yaw = twist_about(from.rotation, settings.up);
            const math::quat to_yaw = twist_about(to.rotation, settings.up);
            delta.rotation = math::normalize(math::inverse(from_yaw) * to_yaw);
            moved = math::inverse(from_yaw) * moved;
        }
        switch (settings.translation)
        {
        case root_translation::none:
            moved = math::vec3{0.0f, 0.0f, 0.0f};
            break;
        case root_translation::horizontal:
            moved -= settings.up * math::dot(moved, settings.up);
            break;
        case root_translation::all:
            break;
        }
        delta.translation = moved;
        return delta;
    }

    graph_instance::root_delta graph_instance::clip_root_delta(std::size_t motion, float from, float to) const
    {
        const graph_motion& m = m_graph->motions[motion];
        const animation_clip* clip = m_motion_clips[motion];
        const float duration = clip != nullptr ? clip->duration() : 0.0f;
        if (duration <= 0.0f)
        {
            return {};
        }
        // The clip time a normalised phase (0..1 through one pass) samples.
        const auto time_at = [&m, duration](float phase) { return (m.speed < 0.0f ? 1.0f - phase : phase) * duration; };
        if (!m.loop)
        {
            return segment_delta(*clip, time_at(std::clamp(from, 0.0f, 1.0f)), time_at(std::clamp(to, 0.0f, 1.0f)));
        }

        // A loop: each pass that ends inside the step adds its movement to
        // the loop's end, and the next carries on from the loop's start in
        // the frame the previous one ended in.
        constexpr int max_passes = 4;
        const auto compose = [](const root_delta& first, const root_delta& second)
        {
            return root_delta{first.translation + first.rotation * second.translation,
                              math::normalize(first.rotation * second.rotation)};
        };
        root_delta total;
        float at = from;
        for (int pass = 0; pass < max_passes && std::floor(at) < std::floor(to); ++pass)
        {
            total = compose(total, segment_delta(*clip, time_at(fraction(at)), time_at(1.0f)));
            at = std::floor(at) + 1.0f;
        }
        return compose(total, segment_delta(*clip, time_at(fraction(at)), time_at(fraction(to))));
    }

    graph_instance::root_delta graph_instance::motion_root_delta(std::size_t motion, float from, float to) const
    {
        if (to < from)
        {
            // Played backwards: the movement forwards, undone.
            const root_delta forward = motion_root_delta(motion, to, from);
            const math::quat back = math::inverse(forward.rotation);
            return root_delta{-(back * forward.translation), back};
        }
        const graph_motion& m = m_graph->motions[motion];
        if (m.kind == motion_kind::motion_matching)
        {
            return matcher_root_delta(motion);
        }
        if (m.kind == motion_kind::clip)
        {
            return clip_root_delta(motion, from, to);
        }
        std::vector<float> weights;
        motion_weights(motion, weights);
        math::vec3 translation{0.0f, 0.0f, 0.0f};
        math::quat rotation{0.0f, 0.0f, 0.0f, 0.0f};
        for (std::size_t c = 0; c < m.children.size(); ++c)
        {
            if (weights[c] <= 0.0f)
            {
                continue;
            }
            const root_delta child = motion_root_delta(m.children[c].motion, from, to);
            translation += child.translation * weights[c];
            const math::quat turn = math::dot(rotation, child.rotation) < 0.0f ? -child.rotation : child.rotation;
            rotation = rotation + turn * weights[c];
        }
        root_delta blended;
        blended.translation = translation;
        if (math::dot(rotation, rotation) > weight_epsilon)
        {
            blended.rotation = math::normalize(rotation);
        }
        return blended;
    }

    void graph_instance::measure_root_motion()
    {
        m_root_motion = math::trs{};
        if (m_root_joint == no_joint)
        {
            return;
        }
        math::vec3 total_translation{0.0f, 0.0f, 0.0f};
        math::quat total_rotation{};
        for (std::size_t l = 0; l < m_layers.size(); ++l)
        {
            const layer_state& layer = m_layers[l];
            const float factor =
                layer.weight *
                (layer.mask.empty() || m_root_joint >= layer.mask.size() ? 1.0f : layer.mask[m_root_joint]);
            if (factor <= 0.0f || layer.active.empty())
            {
                continue;
            }
            // The layer's movement: its active states', by their share.
            float total = 0.0f;
            for (const active_state& active : layer.active)
            {
                total += active.weight;
            }
            const std::vector<graph_state>& states = m_graph->layers[l].states;
            math::vec3 translation{0.0f, 0.0f, 0.0f};
            math::quat rotation{0.0f, 0.0f, 0.0f, 0.0f};
            for (const active_state& active : layer.active)
            {
                const float share =
                    total > weight_epsilon ? active.weight / total : (&active == &layer.active.back() ? 1.0f : 0.0f);
                if (share <= 0.0f)
                {
                    continue;
                }
                const root_delta delta =
                    motion_root_delta(states[active.state].motion, active.previous_time, active.time);
                translation += delta.translation * share;
                const math::quat turn = math::dot(rotation, delta.rotation) < 0.0f ? -delta.rotation : delta.rotation;
                rotation = rotation + turn * share;
            }
            const math::quat layer_rotation =
                math::dot(rotation, rotation) > weight_epsilon ? math::normalize(rotation) : math::quat{};

            if (m_graph->layers[l].blend == layer_blend::override_pose)
            {
                total_translation = math::lerp(total_translation, translation, std::min(factor, 1.0f));
                total_rotation = math::slerp(total_rotation, layer_rotation, std::min(factor, 1.0f));
            }
            else
            {
                const math::quat scaled = math::slerp(math::quat{}, layer_rotation, factor);
                total_translation += total_rotation * (translation * factor);
                total_rotation = math::normalize(total_rotation * scaled);
            }
        }

        // From the frame of the clips' yaw into the frame the pose shows the
        // joint in: its bind pose's yaw.
        const root_motion_settings& settings = m_graph->root_motion;
        if (settings.rotation == root_rotation::yaw)
        {
            const math::quat bind_yaw = twist_about(m_skeleton->joints()[m_root_joint].bind_pose.rotation, settings.up);
            total_translation = bind_yaw * total_translation;
        }
        m_root_motion.translation = total_translation;
        m_root_motion.rotation = total_rotation;
    }

    void graph_instance::evaluate(std::vector<math::trs>& pose)
    {
        if (!m_skeleton)
        {
            pose.clear();
            return;
        }
        const std::vector<skeleton_joint>& joints = m_skeleton->joints();
        const std::size_t count = joints.size();
        pose.resize(count);
        for (std::size_t j = 0; j < count; ++j)
        {
            pose[j] = joints[j].bind_pose;
        }
        if (!m_graph)
        {
            return;
        }

        for (std::size_t l = 0; l < m_layers.size(); ++l)
        {
            const layer_state& layer = m_layers[l];
            if (layer.weight <= 0.0f)
            {
                continue;
            }
            collect_layer(l, m_samples);
            if (m_samples.empty())
            {
                continue;
            }

            // The layer's own pose: its clip samples blended over the bind pose.
            m_layer_pose.resize(count);
            for (std::size_t j = 0; j < count; ++j)
            {
                m_layer_pose[j] = joints[j].bind_pose;
            }
            if (m_samples.size() == 1)
            {
                if (m_samples.front().clip != nullptr)
                {
                    m_samples.front().clip->sample(m_samples.front().time, m_layer_pose);
                    if (m_samples.front().mirrored)
                    {
                        m_mirror.apply(m_layer_pose);
                    }
                }
            }
            else
            {
                m_sum_translation.assign(count, math::vec3{0.0f, 0.0f, 0.0f});
                m_sum_rotation.assign(count, math::quat{0.0f, 0.0f, 0.0f, 0.0f});
                m_sum_scale.assign(count, math::vec3{0.0f, 0.0f, 0.0f});
                for (const clip_sample& sample : m_samples)
                {
                    m_sample_pose = m_layer_pose;
                    if (sample.clip != nullptr)
                    {
                        sample.clip->sample(sample.time, m_sample_pose);
                        if (sample.mirrored)
                        {
                            m_mirror.apply(m_sample_pose);
                        }
                    }
                    for (std::size_t j = 0; j < count; ++j)
                    {
                        const math::trs& local = m_sample_pose[j];
                        m_sum_translation[j] += local.translation * sample.weight;
                        m_sum_scale[j] += local.scale * sample.weight;
                        // q and -q are one rotation: add each in the hemisphere
                        // of what has been summed so far, or they cancel.
                        const math::quat rotation =
                            math::dot(m_sum_rotation[j], local.rotation) < 0.0f ? -local.rotation : local.rotation;
                        m_sum_rotation[j] = m_sum_rotation[j] + rotation * sample.weight;
                    }
                }
                for (std::size_t j = 0; j < count; ++j)
                {
                    math::trs& local = m_layer_pose[j];
                    local.translation = m_sum_translation[j];
                    local.scale = m_sum_scale[j];
                    if (math::dot(m_sum_rotation[j], m_sum_rotation[j]) > weight_epsilon)
                    {
                        local.rotation = math::normalize(m_sum_rotation[j]);
                    }
                }
            }

            // Over the layers before it, by its weight and mask.
            const layer_blend blend = m_graph->layers[l].blend;
            for (std::size_t j = 0; j < count; ++j)
            {
                const float factor = layer.weight * (layer.mask.empty() ? 1.0f : layer.mask[j]);
                if (factor <= 0.0f)
                {
                    continue;
                }
                const math::trs& local = m_layer_pose[j];
                if (blend == layer_blend::override_pose)
                {
                    pose[j] = factor >= 1.0f ? local : math::lerp(pose[j], local, factor);
                    continue;
                }
                // Additive: the layer's difference from the bind pose.
                const math::trs& bind = joints[j].bind_pose;
                pose[j].translation += (local.translation - bind.translation) * factor;
                const math::quat delta = math::inverse(bind.rotation) * local.rotation;
                pose[j].rotation = math::normalize(pose[j].rotation * math::slerp(math::quat{}, delta, factor));
                const auto scaled = [factor](float current, float rest, float layered)
                {
                    const float ratio = std::abs(rest) > weight_epsilon ? layered / rest : 1.0f;
                    return current * math::lerp(1.0f, ratio, factor);
                };
                pose[j].scale = math::vec3{scaled(pose[j].scale.x, bind.scale.x, local.scale.x),
                                           scaled(pose[j].scale.y, bind.scale.y, local.scale.y),
                                           scaled(pose[j].scale.z, bind.scale.z, local.scale.z)};
            }
        }

        // Root motion moves the character instead of the joint: hold the
        // joint at its bind pose in what root motion takes.
        if (m_root_joint < count)
        {
            const root_motion_settings& settings = m_graph->root_motion;
            const math::trs& bind = joints[m_root_joint].bind_pose;
            math::trs& root = pose[m_root_joint];
            const math::vec3 moved = root.translation - bind.translation;
            switch (settings.translation)
            {
            case root_translation::none:
                break;
            case root_translation::horizontal:
                root.translation = bind.translation + settings.up * math::dot(moved, settings.up);
                break;
            case root_translation::all:
                root.translation = bind.translation;
                break;
            }
            if (settings.rotation == root_rotation::yaw)
            {
                root.rotation = math::normalize(twist_about(bind.rotation, settings.up) *
                                                math::inverse(twist_about(root.rotation, settings.up)) * root.rotation);
            }
        }

        m_pose_inertia.apply(pose, m_clock, m_inertia);
        if (m_warping)
        {
            warp_orientation(*m_skeleton, pose, m_warp, m_warp_angle);
            warp_stride(*m_skeleton, pose, m_warp, m_stride_scale, m_warp_angle);
        }
        apply_ik(pose);
    }

    void graph_instance::apply_ik(std::vector<math::trs>& pose)
    {
        const std::size_t count = pose.size();
        if (m_ik.empty() && m_pelvis >= count)
        {
            return;
        }
        // Where the IK joints stand before anything moves them: what foot
        // placement measures the ground from.
        model_pose(*m_skeleton, pose, m_model);
        for (ik_state& ik : m_ik)
        {
            ik.source = ik.joint < count ? m_model[ik.joint] : math::trs{};
        }
        m_has_ik_sources = true;

        // A full-body solve whose feet stand on the ground moves the pelvis itself.
        if (m_pelvis < count && !m_full_body_feet && math::length(m_pelvis_offset) > weight_epsilon)
        {
            const std::size_t parent = m_skeleton->joints()[m_pelvis].parent;
            const math::trs above = parent == no_joint ? math::trs{} : m_model[parent];
            const math::vec3 local = math::inverse(above.rotation) * m_pelvis_offset;
            pose[m_pelvis].translation += local / above.scale;
        }

        m_effectors.clear();
        for (std::size_t i = 0; i < m_ik.size(); ++i)
        {
            const ik_state& ik = m_ik[i];
            const ik_setting& setting = m_graph->ik[i];
            if (ik.weight <= 0.0f || ik.joint >= count)
            {
                continue;
            }
            switch (setting.kind)
            {
            case ik_kind::full_body:
            {
                full_body_effector effector{
                    .joint = ik.joint, .offset = setting.offset, .position = ik.target, .weight = ik.weight};
                if (setting.ground.align && ik.has_normal)
                {
                    // A foot laid along the ground's slope: its up turned to the normal.
                    effector.has_rotation = true;
                    effector.rotation = rotation_between(m_graph->foot_placement.up, ik.normal) * ik.source.rotation;
                }
                else if (ik.has_rotation)
                {
                    effector.has_rotation = true;
                    effector.rotation = ik.rotation;
                }
                m_effectors.push_back(effector);
                break;
            }
            case ik_kind::two_bone:
                if (solve_two_bone(*m_skeleton,
                                   pose,
                                   ik.joint,
                                   ik.target,
                                   setting.has_bend ? &setting.bend : nullptr,
                                   ik.weight) &&
                    setting.ground.align && ik.has_normal)
                {
                    // Lay the tip along the ground's slope: its up turned
                    // to the ground's normal.
                    model_pose(*m_skeleton, pose, m_model);
                    const math::quat turn = rotation_between(m_graph->foot_placement.up, ik.normal);
                    const std::size_t parent = m_skeleton->joints()[ik.joint].parent;
                    const math::quat above = parent == no_joint ? math::quat{} : m_model[parent].rotation;
                    const math::quat aligned =
                        math::normalize(math::inverse(above) * turn * m_model[ik.joint].rotation);
                    pose[ik.joint].rotation = math::slerp(pose[ik.joint].rotation, aligned, ik.weight);
                }
                break;
            case ik_kind::look_at:
                solve_look_at(*m_skeleton, pose, ik.joint, ik.target, setting.forward, setting.max_angle, ik.weight);
                break;
            case ik_kind::fabrik:
                if (ik.root < count)
                {
                    solve_fabrik(*m_skeleton,
                                 pose,
                                 ik.root,
                                 ik.joint,
                                 ik.target,
                                 setting.iterations,
                                 setting.tolerance,
                                 ik.weight);
                }
                break;
            }
        }
        // The full-body effectors, together, as the last step.
        if (!m_effectors.empty())
        {
            solve_full_body(*m_skeleton, pose, m_effectors, m_full_body);
        }
    }

    const std::vector<float>& graph_instance::morph_mask_factors(std::size_t layer, std::span<const std::string> names)
    {
        std::vector<morph_mask_cache>& caches = m_layers[layer].morph_masks;
        for (const morph_mask_cache& cache : caches)
        {
            if (std::equal(cache.names.begin(), cache.names.end(), names.begin(), names.end()))
            {
                return cache.factors;
            }
        }
        morph_mask_cache cache;
        cache.names.assign(names.begin(), names.end());
        cache.factors.assign(names.size(), 0.0f);
        const assets::face_targets shapes =
            m_skeleton ? assets::resolve_face_targets(m_skeleton->face(), names) : assets::face_targets{};
        for (const morph_mask_entry& entry : m_graph->layers[layer].morph_mask)
        {
            const auto reach = [&cache, &entry](std::size_t target)
            {
                if (target < cache.factors.size())
                {
                    cache.factors[target] = std::max(cache.factors[target], entry.weight);
                }
            };
            if (entry.face)
            {
                for (const std::size_t target : shapes.indices)
                {
                    reach(target);
                }
                continue;
            }
            const std::optional<assets::face_shape> shape = assets::find_face_shape(entry.target);
            if (shape.has_value() && shapes[*shape] != assets::face_targets::npos)
            {
                reach(shapes[*shape]);
                continue;
            }
            for (std::size_t t = 0; t < names.size(); ++t)
            {
                if (names[t] == entry.target)
                {
                    reach(t);
                }
            }
        }
        caches.push_back(std::move(cache));
        return caches.back().factors;
    }

    bool graph_instance::evaluate_weights(std::size_t joint,
                                          std::span<const float> rest,
                                          std::vector<float>& out,
                                          std::span<const std::string> names)
    {
        const std::size_t count = rest.size();
        out.assign(rest.begin(), rest.end());
        if (!m_graph)
        {
            return false;
        }
        bool driven = false;
        for (std::size_t l = 0; l < m_layers.size(); ++l)
        {
            const layer_state& layer = m_layers[l];
            const bool morph_masked = !m_graph->layers[l].morph_mask.empty();
            const float factor =
                layer.weight *
                (morph_masked || layer.mask.empty() || joint >= layer.mask.size() ? 1.0f : layer.mask[joint]);
            if (factor <= 0.0f || (morph_masked && names.size() != count))
            {
                continue;
            }
            const std::vector<float>* reach = morph_masked ? &morph_mask_factors(l, names) : nullptr;
            collect_layer(l, m_samples);
            const bool drives = std::any_of(m_samples.begin(),
                                            m_samples.end(),
                                            [joint](const clip_sample& sample)
                                            { return sample.clip != nullptr && sample.clip->animates_weights(joint); });
            if (!drives)
            {
                continue;
            }
            driven = true;
            m_weight_samples.clear();
            for (const clip_sample& sample : m_samples)
            {
                m_weight_samples.push_back(weighted_clip_sample{sample.clip, sample.time, sample.weight});
            }
            blend_clip_weights(m_weight_samples, joint, rest, count, m_layer_weights);
            const bool additive = m_graph->layers[l].blend == layer_blend::additive;
            for (std::size_t t = 0; t < count; ++t)
            {
                const float target_factor = reach != nullptr ? factor * (*reach)[t] : factor;
                out[t] = additive ? out[t] + (m_layer_weights[t] - rest[t]) * target_factor
                                  : math::lerp(out[t], m_layer_weights[t], target_factor);
            }
        }
        if (joint >= m_weight_inertia.size())
        {
            m_weight_inertia.resize(joint + 1);
        }
        weight_inertializer& inertia = m_weight_inertia[joint];
        inertia.apply(out, m_clock, m_inertia);
        return driven || inertia.active();
    }
} // namespace runtime::animation
