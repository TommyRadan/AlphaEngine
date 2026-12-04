// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/decals/decal_selection.hpp>

#include <algorithm>
#include <cmath>

#include <core/math/constants.hpp>

namespace rendering_engine
{
    namespace
    {
        // The distance from the eye to a decal's centre, the box's centre
        // in the world.
        float distance_to(const decal_proxy& proxy, const core::math::vec3& eye) noexcept
        {
            const float* box = proxy.box.data();
            const core::math::vec3 centre{box[12], box[13], box[14]};
            return core::math::distance(centre, eye);
        }
    } // namespace

    float decal_distance_fade(float distance, float start, float end) noexcept
    {
        if (!(end > 0.0f))
        {
            return 1.0f;
        }
        if (!(start < end))
        {
            return distance < end ? 1.0f : 0.0f;
        }
        return 1.0f - std::clamp((distance - start) / (end - start), 0.0f, 1.0f);
    }

    decal_angle_cosines make_decal_angle_cosines(float start_degrees, float end_degrees) noexcept
    {
        const float to_radians = core::math::pi / 180.0f;
        decal_angle_cosines cosines{};
        cosines.start = std::cos(std::clamp(start_degrees, 0.0f, 180.0f) * to_radians);
        cosines.end = std::cos(std::clamp(end_degrees, 0.0f, 180.0f) * to_radians);
        return cosines;
    }

    float decal_angle_fade(float facing, const decal_angle_cosines& cosines) noexcept
    {
        const float range = cosines.start - cosines.end;
        if (range > 1e-5f)
        {
            return std::clamp((facing - cosines.end) / range, 0.0f, 1.0f);
        }
        return facing >= cosines.end ? 1.0f : 0.0f;
    }

    void select_view_decals(std::span<const frame_decal> decals,
                            const core::math::frustum* frustum,
                            const core::math::vec3& eye,
                            uint32_t budget,
                            view_decals& out)
    {
        out.decals.clear();
        out.culled = 0;
        out.dropped = 0;

        struct candidate
        {
            selected_decal selected;
            float distance{0.0f};
        };
        std::vector<candidate> candidates;
        candidates.reserve(decals.size());
        for (const frame_decal& decal : decals)
        {
            const decal_proxy& proxy = *decal.proxy;
            if (frustum != nullptr && !frustum->intersects(decal_world_bounds(proxy)))
            {
                ++out.culled;
                continue;
            }
            const float distance = distance_to(proxy, eye);
            const float fade =
                decal_distance_fade(distance, proxy.settings.fade_distance_start, proxy.settings.fade_distance_end);
            if (!(fade > 0.0f))
            {
                ++out.culled;
                continue;
            }
            candidates.push_back({{&decal, fade}, distance});
        }

        if (candidates.size() > budget)
        {
            // The nearest stay, ties to the earlier decal, so the choice does
            // not flicker between frames.
            std::sort(candidates.begin(),
                      candidates.end(),
                      [](const candidate& a, const candidate& b)
                      {
                          if (a.distance != b.distance)
                          {
                              return a.distance < b.distance;
                          }
                          return a.selected.decal->order < b.selected.decal->order;
                      });
            out.dropped = static_cast<uint32_t>(candidates.size()) - budget;
            candidates.resize(budget);
        }

        out.decals.reserve(candidates.size());
        for (const candidate& kept : candidates)
        {
            out.decals.push_back(kept.selected);
        }
        std::sort(out.decals.begin(),
                  out.decals.end(),
                  [](const selected_decal& a, const selected_decal& b)
                  {
                      const int32_t a_order = a.decal->proxy->settings.sort_order;
                      const int32_t b_order = b.decal->proxy->settings.sort_order;
                      if (a_order != b_order)
                      {
                          return a_order < b_order;
                      }
                      return a.decal->order < b.decal->order;
                  });
    }
} // namespace rendering_engine
