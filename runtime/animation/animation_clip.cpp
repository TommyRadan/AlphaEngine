// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/animation/animation_clip.hpp>

#include <algorithm>
#include <utility>

namespace runtime::animation
{
    animation_clip::animation_clip(std::string name, std::vector<joint_track> tracks)
        : m_name{std::move(name)}, m_tracks{std::move(tracks)}
    {
        for (const joint_track& track : m_tracks)
        {
            m_duration =
                std::max({m_duration, track.translation.end_time(), track.rotation.end_time(), track.scale.end_time()});
            for (const core::math::curve<float>& weights : track.weights)
            {
                m_duration = std::max(m_duration, weights.end_time());
            }
        }
    }

    const std::string& animation_clip::name() const noexcept
    {
        return m_name;
    }

    const std::vector<joint_track>& animation_clip::tracks() const noexcept
    {
        return m_tracks;
    }

    float animation_clip::duration() const noexcept
    {
        return m_duration;
    }

    bool animation_clip::animates(std::size_t joint) const noexcept
    {
        return std::any_of(m_tracks.begin(),
                           m_tracks.end(),
                           [joint](const joint_track& track) {
                               return track.joint == joint &&
                                      (!track.translation.empty() || !track.rotation.empty() || !track.scale.empty());
                           });
    }

    bool animation_clip::animates_weights(std::size_t joint) const noexcept
    {
        return std::any_of(m_tracks.begin(),
                           m_tracks.end(),
                           [joint](const joint_track& track)
                           { return track.joint == joint && !track.weights.empty(); });
    }

    bool animation_clip::sample_weights(float time, std::size_t joint, std::span<float> weights) const
    {
        bool animated = false;
        for (const joint_track& track : m_tracks)
        {
            if (track.joint != joint || track.weights.empty())
            {
                continue;
            }
            animated = true;
            const std::size_t count = std::min(track.weights.size(), weights.size());
            for (std::size_t t = 0; t < count; ++t)
            {
                if (!track.weights[t].empty())
                {
                    weights[t] = track.weights[t].sample(time);
                }
            }
        }
        return animated;
    }

    void animation_clip::sample(float time, std::span<core::math::trs> pose) const
    {
        for (const joint_track& track : m_tracks)
        {
            if (track.joint >= pose.size())
            {
                continue;
            }
            core::math::trs& local = pose[track.joint];
            if (!track.translation.empty())
            {
                local.translation = track.translation.sample(time);
            }
            if (!track.rotation.empty())
            {
                local.rotation = track.rotation.sample(time);
            }
            if (!track.scale.empty())
            {
                local.scale = track.scale.sample(time);
            }
        }
    }

    void blend_clip_weights(std::span<const weighted_clip_sample> layers,
                            std::size_t joint,
                            std::span<const float> rest,
                            std::size_t count,
                            std::vector<float>& out)
    {
        // Below this total the layers' weights carry no usable share.
        constexpr float weight_epsilon = 1e-6f;

        out.assign(count, 0.0f);
        std::copy_n(rest.begin(), std::min(count, rest.size()), out.begin());
        if (layers.empty())
        {
            return;
        }
        float total = 0.0f;
        for (const weighted_clip_sample& layer : layers)
        {
            total += layer.weight;
        }
        if (layers.size() == 1 || total <= weight_epsilon)
        {
            if (layers.back().clip != nullptr)
            {
                layers.back().clip->sample_weights(layers.back().time, joint, out);
            }
            return;
        }
        const std::vector<float> start = out;
        std::vector<float> sampled;
        std::fill(out.begin(), out.end(), 0.0f);
        for (const weighted_clip_sample& layer : layers)
        {
            const float share = layer.weight / total;
            if (share <= 0.0f)
            {
                continue;
            }
            sampled = start;
            if (layer.clip != nullptr)
            {
                layer.clip->sample_weights(layer.time, joint, sampled);
            }
            for (std::size_t t = 0; t < count; ++t)
            {
                out[t] += sampled[t] * share;
            }
        }
    }
} // namespace runtime::animation
