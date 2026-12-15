// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/hair/hair_simulation.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace rendering_engine
{
    namespace math = core::math;

    namespace
    {
        // @p point moved out of @p capsule to its surface when inside it.
        math::vec3 push_out(const math::vec3& point, const hair_capsule& capsule)
        {
            const math::vec3 axis = capsule.b - capsule.a;
            const float length_squared = math::dot(axis, axis);
            float t = 0.0f;
            if (length_squared > 0.0f)
            {
                t = std::clamp(math::dot(point - capsule.a, axis) / length_squared, 0.0f, 1.0f);
            }
            const math::vec3 nearest = capsule.a + axis * t;
            const math::vec3 away = point - nearest;
            const float distance = math::length(away);
            if (distance >= capsule.radius || capsule.radius <= 0.0f)
            {
                return point;
            }
            if (distance <= 1e-7f)
            {
                return nearest + math::vec3{0.0f, 0.0f, capsule.radius};
            }
            return nearest + away * (capsule.radius / distance);
        }

        float rest_length(std::span<const math::vec3> points, std::size_t k)
        {
            return math::distance(points[k], points[k - 1]);
        }
    } // namespace

    math::vec3 hair_frame_point(const math::mat4& frame, const math::vec3& point) noexcept
    {
        const math::vec4 placed = frame * math::vec4{point.x, point.y, point.z, 1.0f};
        return {placed.x, placed.y, placed.z};
    }

    void reset_hair(const assets::strand_set& guides, std::span<const math::mat4> frames, hair_guide_state& state)
    {
        state.positions.resize(guides.points.size());
        for (std::size_t g = 0; g < guides.count(); ++g)
        {
            const math::mat4 frame = g < frames.size() ? frames[g] : math::mat4{};
            for (uint32_t p = guides.offsets[g]; p < guides.offsets[g + 1]; ++p)
            {
                state.positions[p] = hair_frame_point(frame, guides.points[p]);
            }
        }
        state.previous = state.positions;
        state.frames.assign(frames.begin(), frames.end());
        state.frames.resize(guides.count());
    }

    void step_hair(const assets::strand_set& guides,
                   std::span<const math::mat4> frames,
                   const hair_simulation_settings& settings,
                   hair_guide_state& state)
    {
        if (state.positions.size() != guides.points.size() || state.previous.size() != guides.points.size())
        {
            reset_hair(guides, frames, state);
        }
        const float dt = settings.time_step;
        const math::vec3 acceleration = (settings.gravity + settings.wind) * (dt * dt);
        const float keep = 1.0f - std::clamp(settings.damping, 0.0f, 1.0f);
        const uint32_t capsules = std::min<uint32_t>(settings.capsule_count, max_hair_capsules);
        for (std::size_t g = 0; g < guides.count(); ++g)
        {
            const math::mat4 frame = g < frames.size() ? frames[g] : math::mat4{};
            const std::span<const math::vec3> rest = guides.strand(g);
            const uint32_t first = guides.offsets[g];
            const std::size_t count = rest.size();

            const math::vec3 root = hair_frame_point(frame, rest[0]);
            state.previous[first] = root;
            state.positions[first] = root;
            for (std::size_t k = 1; k < count; ++k)
            {
                const float t = static_cast<float>(k) / static_cast<float>(count - 1);
                math::vec3& position = state.positions[first + k];
                math::vec3& previous = state.previous[first + k];

                const math::vec3 moved = position + (position - previous) * keep + acceleration;
                previous = position;
                const float stiffness =
                    settings.root_stiffness + (settings.tip_stiffness - settings.root_stiffness) * t;
                const math::vec3 shaped =
                    math::lerp(moved, hair_frame_point(frame, rest[k]), std::clamp(stiffness, 0.0f, 1.0f));
                const math::vec3 leader = state.positions[first + k - 1];
                const math::vec3 along = shaped - leader;
                const float length = math::length(along);
                const float wanted = rest_length(rest, k);
                math::vec3 next =
                    length > 1e-9f ? leader + along * (wanted / length)
                                   : leader + (hair_frame_point(frame, rest[k]) - hair_frame_point(frame, rest[k - 1]));
                // Pushed out last, so no point ends inside a capsule; the
                // segment to it may then be a little longer than at rest.
                for (uint32_t c = 0; c < capsules; ++c)
                {
                    next = push_out(next, settings.capsules[c]);
                }
                position = next;
            }
        }
        state.frames.assign(frames.begin(), frames.end());
        state.frames.resize(guides.count());
    }

    math::vec3 hair_strand_at(std::span<const math::vec3> points, float t) noexcept
    {
        if (points.empty())
        {
            return {0.0f, 0.0f, 0.0f};
        }
        const float at = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(points.size() - 1);
        const std::size_t below = std::min(static_cast<std::size_t>(at), points.size() - 1);
        const std::size_t above = std::min(below + 1, points.size() - 1);
        return math::lerp(points[below], points[above], at - static_cast<float>(below));
    }

    math::mat4 blend_hair_frames(const assets::strand_guide_weights& weights,
                                 std::span<const math::mat4> frames) noexcept
    {
        math::mat4 blended{0.0f};
        for (std::size_t slot = 0; slot < 3; ++slot)
        {
            const uint32_t guide = weights.guides[slot];
            const math::mat4 frame = guide < frames.size() ? frames[guide] : math::mat4{};
            for (std::size_t i = 0; i < 16; ++i)
            {
                blended.m[i] += frame.m[i] * weights.weights[slot];
            }
        }
        return blended;
    }

    void carry_hair_guides(const assets::strand_set& guides,
                           std::span<const math::mat4> frames,
                           const hair_guide_state& state,
                           std::span<math::vec3> out)
    {
        const bool stepped = state.positions.size() == guides.points.size() && state.frames.size() == guides.count();
        for (std::size_t g = 0; g < guides.count() && g < frames.size(); ++g)
        {
            const math::mat4 carry = stepped ? frames[g] * math::inverse(state.frames[g]) : frames[g];
            for (std::size_t p = guides.offsets[g]; p < guides.offsets[g + 1] && p < out.size(); ++p)
            {
                out[p] = hair_frame_point(carry, stepped ? state.positions[p] : guides.points[p]);
            }
        }
    }

    void interpolate_hair(const assets::strand_asset& asset,
                          std::span<const math::mat4> frames,
                          const hair_guide_state& state,
                          std::span<math::vec3> out)
    {
        const assets::strand_set& render = asset.render;
        const assets::strand_set& guides = asset.guides;
        const bool stepped = state.positions.size() == guides.points.size() && state.frames.size() == guides.count();
        // Each guide's last step brought back into its frame at that step, so
        // its move from rest rides with the frame it has now.
        std::vector<math::mat4> step_inverse;
        if (stepped)
        {
            step_inverse.reserve(state.frames.size());
            for (const math::mat4& frame : state.frames)
            {
                step_inverse.push_back(math::inverse(frame));
            }
        }
        for (std::size_t s = 0; s < render.count() && s < asset.interpolation.size(); ++s)
        {
            const assets::strand_guide_weights& weights = asset.interpolation[s];
            const math::mat4 frame = blend_hair_frames(weights, frames);
            const std::span<const math::vec3> rest = render.strand(s);
            for (std::size_t k = 0; k < rest.size(); ++k)
            {
                const float t = rest.size() > 1 ? static_cast<float>(k) / static_cast<float>(rest.size() - 1) : 0.0f;
                math::vec3 local = rest[k];
                for (std::size_t slot = 0; slot < 3 && stepped; ++slot)
                {
                    const uint32_t guide = weights.guides[slot];
                    if (guide >= guides.count() || weights.weights[slot] == 0.0f)
                    {
                        continue;
                    }
                    const std::span<const math::vec3> moved =
                        std::span<const math::vec3>(state.positions)
                            .subspan(guides.offsets[guide], guides.offsets[guide + 1] - guides.offsets[guide]);
                    const math::vec3 now = hair_frame_point(step_inverse[guide], hair_strand_at(moved, t));
                    local = local + (now - hair_strand_at(guides.strand(guide), t)) * weights.weights[slot];
                }
                const std::size_t index = render.offsets[s] + k;
                if (index < out.size())
                {
                    out[index] = hair_frame_point(frame, local);
                }
            }
        }
    }

    packed_hair pack_hair(const assets::strand_asset& asset)
    {
        packed_hair packed;
        const assets::strand_set& guides = asset.guides;
        packed.guide_rest.reserve(guides.points.size());
        packed.guide_offsets.assign(guides.offsets.begin(), guides.offsets.end());
        if (packed.guide_offsets.empty())
        {
            packed.guide_offsets.push_back(0);
        }
        for (std::size_t g = 0; g < guides.count(); ++g)
        {
            const std::span<const math::vec3> rest = guides.strand(g);
            for (std::size_t k = 0; k < rest.size(); ++k)
            {
                const float length = k == 0 ? 0.0f : rest_length(rest, k);
                packed.guide_rest.push_back({rest[k].x, rest[k].y, rest[k].z, length});
            }
        }
        const assets::strand_set& render = asset.render;
        packed.render_rest.reserve(render.points.size());
        packed.render_point_strands.reserve(render.points.size());
        for (std::size_t s = 0; s < render.count(); ++s)
        {
            const std::span<const math::vec3> rest = render.strand(s);
            for (std::size_t k = 0; k < rest.size(); ++k)
            {
                const float t = rest.size() > 1 ? static_cast<float>(k) / static_cast<float>(rest.size() - 1) : 0.0f;
                packed.render_rest.push_back({rest[k].x, rest[k].y, rest[k].z, t});
                packed.render_point_strands.push_back(static_cast<uint32_t>(s));
            }
            std::array<uint32_t, 8> weights{};
            if (s < asset.interpolation.size())
            {
                const assets::strand_guide_weights& source = asset.interpolation[s];
                for (std::size_t slot = 0; slot < 3; ++slot)
                {
                    weights[slot] = source.guides[slot];
                    weights[4 + slot] = std::bit_cast<uint32_t>(source.weights[slot]);
                }
            }
            packed.render_weights.push_back(weights);
        }
        return packed;
    }

    gpu_hair_params pack_hair_params(const hair_simulation_settings& settings,
                                     const assets::strand_asset& asset) noexcept
    {
        gpu_hair_params params{};
        const math::vec3 acceleration = settings.gravity + settings.wind;
        params.acceleration = {acceleration.x, acceleration.y, acceleration.z, settings.time_step};
        const uint32_t capsules = std::min<uint32_t>(settings.capsule_count, max_hair_capsules);
        params.motion = {std::clamp(settings.damping, 0.0f, 1.0f),
                         std::clamp(settings.root_stiffness, 0.0f, 1.0f),
                         std::clamp(settings.tip_stiffness, 0.0f, 1.0f),
                         static_cast<float>(capsules)};
        params.counts = {static_cast<uint32_t>(asset.guides.count()),
                         static_cast<uint32_t>(asset.render.count()),
                         static_cast<uint32_t>(asset.render.points.size()),
                         0};
        for (uint32_t c = 0; c < capsules; ++c)
        {
            const hair_capsule& capsule = settings.capsules[c];
            params.capsules[c * 2] = {capsule.a.x, capsule.a.y, capsule.a.z, capsule.radius};
            params.capsules[c * 2 + 1] = {capsule.b.x, capsule.b.y, capsule.b.z, 0.0f};
        }
        return params;
    }
} // namespace rendering_engine
