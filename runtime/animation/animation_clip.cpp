// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/animation/animation_clip.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace runtime::animation
{
    animation_clip::animation_clip(std::string name, std::vector<joint_track> tracks, std::vector<clip_event> events)
        : m_name{std::move(name)}, m_tracks{std::move(tracks)}, m_events{std::move(events)}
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
        for (clip_event& event : m_events)
        {
            event.time = std::clamp(event.time, 0.0f, m_duration);
        }
        std::stable_sort(
            m_events.begin(), m_events.end(), [](const clip_event& a, const clip_event& b) { return a.time < b.time; });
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

    const std::vector<clip_event>& animation_clip::events() const noexcept
    {
        return m_events;
    }

    void animation_clip::collect_events(double from, double to, bool loop, std::vector<const clip_event*>& out) const
    {
        const double length = m_duration;
        if (m_events.empty() || length <= 0.0 || from == to)
        {
            return;
        }
        const bool forwards = to > from;
        if (!loop)
        {
            // Played once: the playhead stays on the clip, and reaching an
            // end crosses the events that stand on it.
            const double low = std::clamp(std::min(from, to), 0.0, length);
            const double high = std::clamp(std::max(from, to), 0.0, length);
            const auto crossed = [&](double t)
            { return forwards ? (t >= low && (t < high || high >= length)) : (t <= high && (t > low || low <= 0.0)); };
            if (forwards)
            {
                for (const clip_event& event : m_events)
                {
                    if (crossed(event.time))
                    {
                        out.push_back(&event);
                    }
                }
            }
            else
            {
                for (auto it = m_events.rbegin(); it != m_events.rend(); ++it)
                {
                    if (crossed(it->time))
                    {
                        out.push_back(&*it);
                    }
                }
            }
            return;
        }

        // A loop: an event at t stands at t + k * length for every whole k
        // (one at the duration is the next pass's event at 0). The passes
        // the span touches are walked in the direction of play, each one's
        // events in the order the playhead meets them.
        const auto local = [length](const clip_event& event)
        { return event.time >= length ? 0.0 : static_cast<double>(event.time); };
        const auto first_pass = static_cast<int64_t>(std::floor(std::min(from, to) / length));
        auto last_pass = static_cast<int64_t>(std::floor(std::max(from, to) / length));
        int64_t lowest = first_pass;
        if (last_pass - lowest + 1 > max_event_passes)
        {
            if (forwards)
            {
                lowest = last_pass - max_event_passes + 1;
            }
            else
            {
                last_pass = lowest + max_event_passes - 1;
            }
        }
        const auto fires = [&](double at) { return forwards ? (at >= from && at < to) : (at > to && at <= from); };
        const auto visit_pass = [&](int64_t pass)
        {
            const double base = static_cast<double>(pass) * length;
            if (forwards)
            {
                // The event the duration folds onto 0 leads its pass.
                for (const clip_event& event : m_events)
                {
                    if (event.time >= length && fires(base))
                    {
                        out.push_back(&event);
                    }
                }
                for (const clip_event& event : m_events)
                {
                    if (event.time < length && fires(base + local(event)))
                    {
                        out.push_back(&event);
                    }
                }
                return;
            }
            for (auto it = m_events.rbegin(); it != m_events.rend(); ++it)
            {
                if (it->time < length && fires(base + local(*it)))
                {
                    out.push_back(&*it);
                }
            }
            for (auto it = m_events.rbegin(); it != m_events.rend(); ++it)
            {
                if (it->time >= length && fires(base))
                {
                    out.push_back(&*it);
                }
            }
        };
        if (forwards)
        {
            for (int64_t pass = lowest; pass <= last_pass; ++pass)
            {
                visit_pass(pass);
            }
        }
        else
        {
            for (int64_t pass = last_pass; pass >= lowest; --pass)
            {
                visit_pass(pass);
            }
        }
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
