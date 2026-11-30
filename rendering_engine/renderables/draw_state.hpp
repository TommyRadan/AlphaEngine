// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>

namespace rendering_engine
{
    /**
     * @brief What a pass must bind before its next draw: a new pipeline,
     *        a new per-material group, or neither.
     */
    struct draw_state_change
    {
        bool pipeline{false};
        bool material{false};
    };

    /**
     * @brief The pipeline and material instance a pass walking a draw list
     *        has bound, which says what each next draw rebinds.
     *
     * A pass walks its list in order and binds only what changes from one
     * draw to the next: the pipeline when its id differs from the bound
     * one, and the per-material group when the material instance differs
     * or the pipeline was just rebound (binding a pipeline invalidates the
     * material binding even for the same instance). Only adjacent draws
     * that share state share binds; the walk never reorders, so a list in
     * paint order draws in paint order. The material is compared by
     * address and never dereferenced. A pipeline id of 0 is the invalid
     * handle, which no draw binds, so the first draw always binds both.
     */
    struct draw_state_tracker
    {
        /**
         * @brief Moves the bound state to (@p pipeline_id, @p material) and
         *        returns what had to be rebound to get there.
         */
        draw_state_change advance(uint64_t pipeline_id, const void* material) noexcept
        {
            draw_state_change change{};
            if (pipeline_id != m_pipeline_id)
            {
                change.pipeline = true;
                m_pipeline_id = pipeline_id;
                m_material = nullptr;
            }
            if (material != m_material || change.pipeline)
            {
                change.material = true;
                m_material = material;
            }
            return change;
        }

    private:
        uint64_t m_pipeline_id{0};
        const void* m_material{nullptr};
    };
} // namespace rendering_engine
