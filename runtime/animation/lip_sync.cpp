// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/animation/lip_sync.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>

#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

namespace runtime::animation
{
    void lip_sync::play(std::shared_ptr<const assets::viseme_track> track)
    {
        m_owner = nullptr;
        m_samples = {};
        m_track = std::move(track);
        m_time = 0.0f;
        m_external_time = false;
    }

    void lip_sync::play_estimated(std::shared_ptr<const void> owner,
                                  std::span<const float> samples,
                                  std::uint32_t channels,
                                  std::uint32_t sample_rate)
    {
        m_track = nullptr;
        m_owner = owner != nullptr && !samples.empty() && sample_rate > 0 ? std::move(owner) : nullptr;
        m_samples = m_owner != nullptr ? samples : std::span<const float>{};
        m_channels = channels;
        m_sample_rate = sample_rate;
        m_time = 0.0f;
        m_external_time = false;
    }

    void lip_sync::stop()
    {
        m_track = nullptr;
        m_owner = nullptr;
        m_samples = {};
        m_external_time = false;
    }

    void lip_sync::set_time(float seconds) noexcept
    {
        if (std::isfinite(seconds))
        {
            m_time = std::max(seconds, 0.0f);
            m_external_time = true;
        }
    }

    bool lip_sync::active() const noexcept
    {
        return playing() || std::any_of(m_weights.begin(), m_weights.end(), [](float w) { return w > 0.0f; }) ||
               std::any_of(m_previous.begin(), m_previous.end(), [](float w) { return w > 0.0f; });
    }

    void lip_sync::advance(float seconds)
    {
        const float step = std::isfinite(seconds) ? std::max(seconds, 0.0f) : 0.0f;
        if (playing() && !m_external_time)
        {
            m_time += step;
        }
        assets::viseme_weights target{};
        if (m_track != nullptr)
        {
            const assets::viseme v = assets::viseme_at(*m_track, m_time + k_lead);
            if (v != assets::viseme::sil)
            {
                target[static_cast<std::size_t>(v)] = 1.0f;
            }
        }
        else if (m_owner != nullptr)
        {
            target = assets::estimate_visemes(m_samples, m_channels, m_sample_rate, m_time);
        }
        m_previous = m_weights;
        const float rise = 1.0f - std::exp(-step / k_rise);
        const float fall = 1.0f - std::exp(-step / k_fall);
        for (std::size_t v = 0; v < m_weights.size(); ++v)
        {
            const float ease = target[v] > m_weights[v] ? rise : fall;
            m_weights[v] += (target[v] - m_weights[v]) * ease;
            // A weight that has all but faded out rests at 0.
            if (target[v] == 0.0f && m_weights[v] < 1e-3f)
            {
                m_weights[v] = 0.0f;
            }
        }
    }

    void lip_sync::pose(const assets::face_asset* face, float alpha, face_shape_weights& shapes) const
    {
        const float t = std::clamp(alpha, 0.0f, 1.0f);
        for (std::size_t v = 1; v < m_weights.size(); ++v)
        {
            const float weight = m_previous[v] + (m_weights[v] - m_previous[v]) * t;
            if (weight <= 0.0f)
            {
                continue;
            }
            const auto value = static_cast<assets::viseme>(v);
            const assets::face_pose& pose =
                face != nullptr ? face->viseme_pose(value) : assets::default_viseme_pose(value);
            for (const auto& [shape, amount] : pose)
            {
                shapes[static_cast<std::size_t>(shape)] += weight * amount;
            }
        }
    }

    std::shared_ptr<const assets::viseme_track> load_viseme_track(const std::string& path, std::string* error)
    {
        std::string text;
        std::string reason;
        if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &reason))
        {
            if (error != nullptr)
            {
                *error = "cannot read '" + path + "': " + reason;
            }
            return nullptr;
        }
        std::optional<assets::viseme_track> track = assets::parse_viseme_track(text, path, reason);
        if (!track.has_value())
        {
            if (error != nullptr)
            {
                *error = reason;
            }
            return nullptr;
        }
        return std::make_shared<const assets::viseme_track>(std::move(*track));
    }

} // namespace runtime::animation
