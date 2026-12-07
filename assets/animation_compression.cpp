// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/animation_compression.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>
#include <utility>

#include <core/math/mat4.hpp>
#include <core/math/trs.hpp>
#include <core/math/vec4.hpp>

namespace assets
{
    namespace
    {
        namespace math = core::math;

        // The largest quantised value: a component's extent in 65535ths.
        constexpr float quantum = 65535.0f;

        // How many times a cubic-spline segment is split in halves, at most,
        // to sample it into linear keys: up to 64 keys a segment.
        constexpr int max_splits = 6;

        // How many times the fitting tolerances are halved before every key is kept.
        constexpr int max_halvings = 16;

        // The share of the bound a channel's quantisation may use at first,
        // and how many rounds narrow it (by four each), the last to none.
        constexpr float quantization_share = 0.25f;
        constexpr int quantization_rounds = 3;

        // The fitting tolerance the search starts from, as a multiple of a
        // joint's part of the bound: loose, since the errors of a
        // hierarchy's joints seldom add up, and halved until the measured
        // error is within the bound.
        constexpr float loosest_fitting = 8.0f;

        float distance_between(const math::vec3& a, const math::vec3& b)
        {
            return math::length(a - b);
        }

        // The angle between two rotations, either hemisphere: from the
        // length of their difference (2 sin(angle / 4)), which a float
        // resolves for the small angles fitting compares, where the cosine
        // of half the angle rounds to 1.
        float distance_between(const math::quat& a, const math::quat& b)
        {
            const math::quat difference = math::dot(a, b) < 0.0f ? a + b : a - b;
            const float half_chord = 0.5f * std::sqrt(math::dot(difference, difference));
            return 4.0f * std::asin(std::min(half_chord, 1.0f));
        }

        // Every node with its parent ahead of it: the roots' subtrees, then
        // whatever a malformed hierarchy leaves out.
        std::vector<std::size_t> evaluation_order(const gltf_document& document)
        {
            const std::size_t count = document.nodes.size();
            std::vector<std::size_t> order;
            order.reserve(count);
            std::vector<bool> placed(count, false);
            std::vector<std::size_t> stack;
            for (std::size_t root = 0; root < count; ++root)
            {
                const std::size_t parent = document.nodes[root].parent;
                if (placed[root] || (parent != gltf_npos && parent < count))
                {
                    continue;
                }
                stack.push_back(root);
                while (!stack.empty())
                {
                    const std::size_t node = stack.back();
                    stack.pop_back();
                    if (placed[node])
                    {
                        continue;
                    }
                    placed[node] = true;
                    order.push_back(node);
                    const std::vector<std::size_t>& children = document.nodes[node].children;
                    for (auto it = children.rbegin(); it != children.rend(); ++it)
                    {
                        if (*it < count && !placed[*it])
                        {
                            stack.push_back(*it);
                        }
                    }
                }
            }
            for (std::size_t node = 0; node < count; ++node)
            {
                if (!placed[node])
                {
                    order.push_back(node);
                }
            }
            return order;
        }

        bool animates_pose(const gltf_node_track& track)
        {
            return !track.translation.empty() || !track.rotation.empty() || !track.scale.empty();
        }

        // The nodes an animation moves: those its tracks pose, and every node under them.
        void mark_reached(const gltf_document& document,
                          const std::vector<std::size_t>& order,
                          const gltf_animation& animation,
                          std::vector<bool>& reached)
        {
            for (const gltf_node_track& track : animation.tracks)
            {
                if (track.node < reached.size() && animates_pose(track))
                {
                    reached[track.node] = true;
                }
            }
            for (const std::size_t node : order)
            {
                const std::size_t parent = document.nodes[node].parent;
                if (parent != gltf_npos && parent < reached.size() && reached[parent])
                {
                    reached[node] = true;
                }
            }
        }

        // Every node's local pose under @p animation at @p time.
        void sample_pose(const gltf_document& document,
                         const gltf_animation& animation,
                         float time,
                         std::vector<math::trs>& local)
        {
            local.resize(document.nodes.size());
            for (std::size_t node = 0; node < document.nodes.size(); ++node)
            {
                const gltf_node& source = document.nodes[node];
                local[node] = math::trs{source.translation, source.rotation, source.scale};
            }
            for (const gltf_node_track& track : animation.tracks)
            {
                if (track.node >= local.size())
                {
                    continue;
                }
                if (!track.translation.empty())
                {
                    local[track.node].translation = track.translation.sample(time);
                }
                if (!track.rotation.empty())
                {
                    local[track.node].rotation = track.rotation.sample(time);
                }
                if (!track.scale.empty())
                {
                    local[track.node].scale = track.scale.sample(time);
                }
            }
        }

        void model_matrices(const gltf_document& document,
                            const std::vector<std::size_t>& order,
                            const std::vector<math::trs>& local,
                            std::vector<math::mat4>& model)
        {
            model.assign(document.nodes.size(), math::mat4{1.0f});
            for (const std::size_t node : order)
            {
                const std::size_t parent = document.nodes[node].parent;
                const math::mat4 own = math::to_mat4(local[node]);
                model[node] = parent != gltf_npos && parent < model.size() ? model[parent] * own : own;
            }
        }

        // Every key time of the animation's pose channels, and halfway between each two.
        std::vector<float> sample_times(const gltf_animation& animation)
        {
            std::vector<float> keys;
            const auto add = [&keys](const auto& curve)
            {
                for (const auto& key : curve.keys)
                {
                    keys.push_back(key.time);
                }
            };
            for (const gltf_node_track& track : animation.tracks)
            {
                add(track.translation);
                add(track.rotation);
                add(track.scale);
            }
            std::sort(keys.begin(), keys.end());
            keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
            std::vector<float> times;
            times.reserve(keys.size() * 2);
            for (std::size_t i = 0; i < keys.size(); ++i)
            {
                if (i > 0)
                {
                    times.push_back(0.5f * (keys[i - 1] + keys[i]));
                }
                times.push_back(keys[i]);
            }
            return times;
        }

        // How far the line from @p a to @p b strays from @p source between
        // them, judged at its quarters.
        template<typename T>
        float stray(const math::curve<T>& source, const math::keyframe<T>& a, const math::keyframe<T>& b)
        {
            float worst = 0.0f;
            for (const float u : {0.25f, 0.5f, 0.75f})
            {
                const T on_curve = source.sample(a.time + (b.time - a.time) * u);
                worst = std::max(worst, distance_between(on_curve, math::interpolate(a.value, b.value, u)));
            }
            return worst;
        }

        // Appends the keys after @p a up to and including @p b that sample
        // @p source between them within @p tolerance, splitting the span in
        // halves at most @p splits more times.
        template<typename T>
        void sample_span(const math::curve<T>& source,
                         const math::keyframe<T>& a,
                         const math::keyframe<T>& b,
                         float tolerance,
                         int splits,
                         std::vector<math::keyframe<T>>& out)
        {
            if (splits > 0 && stray(source, a, b) > tolerance)
            {
                const float middle = 0.5f * (a.time + b.time);
                const math::keyframe<T> half{.time = middle, .value = source.sample(middle)};
                sample_span(source, a, half, tolerance, splits - 1, out);
                sample_span(source, half, b, tolerance, splits - 1, out);
                return;
            }
            out.push_back(b);
        }

        // @p source as linear (or step) keys with no tangents or easing: a
        // cubic spline, or a linear curve with eased segments, sampled into
        // linear keys that follow it within @p tolerance.
        template<typename T>
        math::curve<T> linearized(const math::curve<T>& source, float tolerance)
        {
            math::curve<T> out;
            out.mode =
                source.mode == math::interpolation::step ? math::interpolation::step : math::interpolation::linear;
            const bool eased =
                std::any_of(source.keys.begin(),
                            source.keys.end(),
                            [](const math::keyframe<T>& key) { return key.ease != math::easing::linear; });
            if (source.mode == math::interpolation::cubic_spline ||
                (source.mode == math::interpolation::linear && eased))
            {
                if (source.keys.empty())
                {
                    return out;
                }
                const float first = source.keys.front().time;
                out.keys.push_back(math::keyframe<T>{.time = first, .value = source.sample(first)});
                for (std::size_t k = 1; k < source.keys.size(); ++k)
                {
                    const float time = source.keys[k].time;
                    const math::keyframe<T> start = out.keys.back();
                    sample_span(source,
                                start,
                                math::keyframe<T>{.time = time, .value = source.sample(time)},
                                tolerance,
                                max_splits,
                                out.keys);
                }
                return out;
            }
            out.keys.reserve(source.keys.size());
            for (const math::keyframe<T>& key : source.keys)
            {
                out.keys.push_back(math::keyframe<T>{.time = key.time, .value = key.value});
            }
            return out;
        }

        // The fewest of @p source's keys that reproduce it within
        // @p tolerance: Ramer-Douglas-Peucker for a linear curve, repeats
        // dropped for a step curve. The first and last keys stay.
        template<typename T>
        math::curve<T> fit(const math::curve<T>& source, float tolerance)
        {
            math::curve<T> line = linearized(source, tolerance);
            const std::size_t count = line.keys.size();
            if (count <= 2)
            {
                return line;
            }
            std::vector<bool> keep(count, false);
            keep.front() = true;
            keep.back() = true;
            if (line.mode == math::interpolation::step)
            {
                std::size_t last = 0;
                for (std::size_t k = 1; k + 1 < count; ++k)
                {
                    if (distance_between(line.keys[k].value, line.keys[last].value) > tolerance)
                    {
                        keep[k] = true;
                        last = k;
                    }
                }
            }
            else
            {
                std::vector<std::pair<std::size_t, std::size_t>> spans{{0, count - 1}};
                while (!spans.empty())
                {
                    const auto [first, last] = spans.back();
                    spans.pop_back();
                    const math::keyframe<T>& a = line.keys[first];
                    const math::keyframe<T>& b = line.keys[last];
                    const float span = b.time - a.time;
                    float worst = -1.0f;
                    std::size_t worst_key = first;
                    for (std::size_t k = first + 1; k < last; ++k)
                    {
                        const float u = span > 0.0f ? (line.keys[k].time - a.time) / span : 0.0f;
                        const float off = distance_between(line.keys[k].value, math::interpolate(a.value, b.value, u));
                        if (off > worst)
                        {
                            worst = off;
                            worst_key = k;
                        }
                    }
                    if (worst > tolerance)
                    {
                        keep[worst_key] = true;
                        spans.emplace_back(first, worst_key);
                        spans.emplace_back(worst_key, last);
                    }
                }
            }
            math::curve<T> out;
            out.mode = line.mode;
            for (std::size_t k = 0; k < count; ++k)
            {
                if (keep[k])
                {
                    out.keys.push_back(line.keys[k]);
                }
            }
            return out;
        }

        // The components of a channel value, and the value of components.
        std::array<float, 4> components_of(const math::vec3& v)
        {
            return {v.x, v.y, v.z, 0.0f};
        }

        std::array<float, 4> components_of(const math::quat& q)
        {
            return {q.w, q.x, q.y, q.z};
        }

        // @p curve quantised (or kept exact, when its widest component's
        // step would err by more than @p allowed); @p reach scales a
        // component's error into the distance it moves a shell point.
        template<typename T>
        quantized_channel quantize(math::curve<T> curve, float reach, float allowed)
        {
            constexpr std::size_t components = std::is_same_v<T, math::quat> ? 4 : 3;
            quantized_channel channel;
            if (curve.keys.empty())
            {
                return channel;
            }
            if constexpr (std::is_same_v<T, math::quat>)
            {
                // One hemisphere, so each component's range stays narrow.
                for (std::size_t k = 1; k < curve.keys.size(); ++k)
                {
                    if (math::dot(curve.keys[k - 1].value, curve.keys[k].value) < 0.0f)
                    {
                        curve.keys[k].value = -curve.keys[k].value;
                    }
                }
            }
            channel.mode = curve.mode;
            channel.components = static_cast<uint8_t>(components);
            std::array<float, 4> low{};
            std::array<float, 4> high{};
            low.fill(std::numeric_limits<float>::max());
            high.fill(std::numeric_limits<float>::lowest());
            for (const math::keyframe<T>& key : curve.keys)
            {
                channel.times.push_back(key.time);
                const std::array<float, 4> value = components_of(key.value);
                for (std::size_t c = 0; c < components; ++c)
                {
                    low[c] = std::min(low[c], value[c]);
                    high[c] = std::max(high[c], value[c]);
                }
            }
            float widest = 0.0f;
            for (std::size_t c = 0; c < components; ++c)
            {
                channel.minimum[c] = low[c];
                channel.extent[c] = high[c] - low[c];
                widest = std::max(widest, channel.extent[c]);
            }
            // Half a step per component, every component at once; a rotation
            // turns by twice the length its components move.
            const float step_error = widest / (2.0f * quantum) * std::sqrt(static_cast<float>(components)) *
                                     (components == 4 ? 2.0f : 1.0f) * reach;
            channel.quantized = step_error <= allowed;
            for (const math::keyframe<T>& key : curve.keys)
            {
                const std::array<float, 4> value = components_of(key.value);
                for (std::size_t c = 0; c < components; ++c)
                {
                    if (!channel.quantized)
                    {
                        channel.exact.push_back(value[c]);
                        continue;
                    }
                    const float fraction =
                        channel.extent[c] > 0.0f ? (value[c] - channel.minimum[c]) / channel.extent[c] : 0.0f;
                    channel.values.push_back(
                        static_cast<uint16_t>(std::lround(std::clamp(fraction, 0.0f, 1.0f) * quantum)));
                }
            }
            return channel;
        }

        // Component @p c of key @p k of @p channel.
        float component(const quantized_channel& channel, std::size_t k, std::size_t c)
        {
            const std::size_t at = k * channel.components + c;
            if (!channel.quantized)
            {
                return at < channel.exact.size() ? channel.exact[at] : 0.0f;
            }
            const float fraction = at < channel.values.size() ? static_cast<float>(channel.values[at]) / quantum : 0.0f;
            return channel.minimum[c] + channel.extent[c] * fraction;
        }

        // The bytes a channel takes in a cooked model as a curve (its mode
        // and count, then each key's time, value, tangents and easing) and
        // compressed (its mode, components, quantised flag and count, then
        // its times and values, with each component's range when quantised).
        template<typename T>
        std::size_t curve_bytes(const math::curve<T>& curve)
        {
            return 5 + curve.keys.size() * (sizeof(float) + 3 * sizeof(T) + 1);
        }

        std::size_t channel_bytes(const quantized_channel& channel)
        {
            const std::size_t values = channel.times.size() * channel.components;
            const std::size_t stored = channel.quantized
                                           ? 2 * channel.components * sizeof(float) + values * sizeof(uint16_t)
                                           : values * sizeof(float);
            return 7 + channel.times.size() * sizeof(float) + stored;
        }

        std::size_t key_count(const gltf_node_track& track)
        {
            return track.translation.keys.size() + track.rotation.keys.size() + track.scale.keys.size();
        }
    } // namespace

    math::curve<math::vec3> decode_vec3(const quantized_channel& channel)
    {
        math::curve<math::vec3> curve;
        curve.mode = channel.mode;
        if (channel.components != 3)
        {
            return curve;
        }
        curve.keys.reserve(channel.times.size());
        for (std::size_t k = 0; k < channel.times.size(); ++k)
        {
            curve.keys.push_back(math::keyframe<math::vec3>{
                .time = channel.times[k],
                .value = math::vec3{component(channel, k, 0), component(channel, k, 1), component(channel, k, 2)}});
        }
        return curve;
    }

    math::curve<math::quat> decode_quat(const quantized_channel& channel)
    {
        math::curve<math::quat> curve;
        curve.mode = channel.mode;
        if (channel.components != 4)
        {
            return curve;
        }
        curve.keys.reserve(channel.times.size());
        for (std::size_t k = 0; k < channel.times.size(); ++k)
        {
            const math::quat raw{
                component(channel, k, 0), component(channel, k, 1), component(channel, k, 2), component(channel, k, 3)};
            curve.keys.push_back(math::keyframe<math::quat>{
                .time = channel.times[k], .value = math::dot(raw, raw) > 0.0f ? math::normalize(raw) : math::quat{}});
        }
        return curve;
    }

    gltf_animation decompress_animation(const compressed_animation& compressed,
                                        std::string name,
                                        std::vector<gltf_animation_event> events)
    {
        gltf_animation animation;
        animation.name = std::move(name);
        animation.events = std::move(events);
        animation.tracks.reserve(compressed.tracks.size());
        for (const compressed_track& source : compressed.tracks)
        {
            gltf_node_track track;
            track.node = source.node;
            track.translation = decode_vec3(source.translation);
            track.rotation = decode_quat(source.rotation);
            track.scale = decode_vec3(source.scale);
            track.weights = source.weights;
            animation.tracks.push_back(std::move(track));
        }
        return animation;
    }

    float animation_error(const gltf_document& document,
                          const gltf_animation& a,
                          const gltf_animation& b,
                          float shell_distance)
    {
        const std::vector<std::size_t> order = evaluation_order(document);
        std::vector<bool> reached(document.nodes.size(), false);
        mark_reached(document, order, a, reached);
        mark_reached(document, order, b, reached);

        const std::array<math::vec4, 4> shell = {math::vec4{0.0f, 0.0f, 0.0f, 1.0f},
                                                 math::vec4{shell_distance, 0.0f, 0.0f, 1.0f},
                                                 math::vec4{0.0f, shell_distance, 0.0f, 1.0f},
                                                 math::vec4{0.0f, 0.0f, shell_distance, 1.0f}};
        std::vector<math::trs> local_a;
        std::vector<math::trs> local_b;
        std::vector<math::mat4> model_a;
        std::vector<math::mat4> model_b;
        float worst = 0.0f;
        for (const float time : sample_times(a))
        {
            sample_pose(document, a, time, local_a);
            sample_pose(document, b, time, local_b);
            model_matrices(document, order, local_a, model_a);
            model_matrices(document, order, local_b, model_b);
            for (std::size_t node = 0; node < reached.size(); ++node)
            {
                if (!reached[node])
                {
                    continue;
                }
                for (const math::vec4& point : shell)
                {
                    const math::vec4 pa = model_a[node] * point;
                    const math::vec4 pb = model_b[node] * point;
                    worst = std::max(worst, math::length(math::vec3{pa.x - pb.x, pa.y - pb.y, pa.z - pb.z}));
                }
            }
        }
        return worst;
    }

    std::optional<compressed_animation> compress_animation(const gltf_document& document,
                                                           const gltf_animation& animation,
                                                           const animation_compression_settings& settings)
    {
        if (!settings.enabled || !(settings.max_error > 0.0f) || !(settings.shell_distance >= 0.0f))
        {
            return std::nullopt;
        }
        const std::size_t count = document.nodes.size();
        const std::vector<std::size_t> order = evaluation_order(document);
        std::vector<bool> reached(count, false);
        mark_reached(document, order, animation, reached);

        // How many moving joints deep the hierarchy goes, each sharing the
        // bound, and how far each joint reaches to the shell points of the
        // joints under it in the rest pose.
        std::vector<std::size_t> depth(count, 0);
        std::size_t deepest = 1;
        for (const std::size_t node : order)
        {
            if (!reached[node])
            {
                continue;
            }
            const std::size_t parent = document.nodes[node].parent;
            depth[node] = (parent != gltf_npos && parent < count ? depth[parent] : 0) + 1;
            deepest = std::max(deepest, depth[node]);
        }
        std::vector<math::trs> rest;
        std::vector<math::mat4> rest_model;
        sample_pose(document, gltf_animation{}, 0.0f, rest);
        model_matrices(document, order, rest, rest_model);
        const auto position = [&rest_model](std::size_t node)
        { return math::vec3{rest_model[node].m[12], rest_model[node].m[13], rest_model[node].m[14]}; };
        std::vector<float> reach(count, settings.shell_distance);
        for (auto it = order.rbegin(); it != order.rend(); ++it)
        {
            const std::size_t parent = document.nodes[*it].parent;
            if (!reached[*it] || parent == gltf_npos || parent >= count || !reached[parent])
            {
                continue;
            }
            reach[parent] = std::max(reach[parent], reach[*it] + math::distance(position(parent), position(*it)));
        }

        const float budget = settings.max_error / static_cast<float>(deepest);
        compressed_animation best;
        for (const gltf_node_track& track : animation.tracks)
        {
            best.source_keys += key_count(track);
            best.source_bytes +=
                curve_bytes(track.translation) + curve_bytes(track.rotation) + curve_bytes(track.scale);
        }
        // The loosest fit that holds the bound with the channels quantised
        // as widely as their allowance lets; should none, the allowance
        // narrows, the last round keeping every value as a float.
        for (int narrowing = 0; narrowing < quantization_rounds; ++narrowing)
        {
            const float allowance = narrowing + 1 == quantization_rounds
                                        ? 0.0f
                                        : std::ldexp(quantization_share * settings.max_error, -2 * narrowing);
            for (int halving = 0; halving <= max_halvings + 1; ++halving)
            {
                // The last pass keeps every key that differs at all.
                const float scale = halving > max_halvings ? 0.0f : std::ldexp(loosest_fitting, -halving);
                compressed_animation candidate;
                candidate.source_keys = best.source_keys;
                candidate.source_bytes = best.source_bytes;
                for (const gltf_node_track& track : animation.tracks)
                {
                    const float joint_reach = track.node < count ? std::max(reach[track.node], settings.shell_distance)
                                                                 : settings.shell_distance;
                    const float rotation_reach = std::max(joint_reach, 1e-6f);
                    compressed_track out;
                    out.node = track.node;
                    out.translation = quantize(fit(track.translation, budget * scale), 1.0f, allowance);
                    out.rotation =
                        quantize(fit(track.rotation, budget * scale / rotation_reach), joint_reach, allowance);
                    out.scale = quantize(fit(track.scale, budget * scale / rotation_reach), joint_reach, allowance);
                    out.weights = track.weights;
                    candidate.kept_keys +=
                        out.translation.times.size() + out.rotation.times.size() + out.scale.times.size();
                    candidate.kept_bytes +=
                        channel_bytes(out.translation) + channel_bytes(out.rotation) + channel_bytes(out.scale);
                    candidate.tracks.push_back(std::move(out));
                }
                const gltf_animation decoded = decompress_animation(candidate, animation.name, {});
                candidate.error = animation_error(document, animation, decoded, settings.shell_distance);
                if (candidate.error <= settings.max_error)
                {
                    // Kept as curves when that takes no more room.
                    if (candidate.kept_bytes >= candidate.source_bytes)
                    {
                        return std::nullopt;
                    }
                    return candidate;
                }
            }
        }
        return std::nullopt;
    }
} // namespace assets
