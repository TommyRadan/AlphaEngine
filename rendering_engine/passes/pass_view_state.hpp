// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file pass_view_state.hpp
 * @brief What a pass keeps for one view, and the store a view holds it in.
 *
 * Device-free so it is unit-testable. The renderer renders a list of views
 * per frame through one pass list, so a pass that keeps anything from one
 * frame to the next, or anything sized to the image it works on (a history,
 * a target at the view's size, a bind group over a view's texture, a
 * uniform buffer it rewrites), keeps it per view: in a type derived from
 * @ref pass_view_state, which the view's @ref pass_view_states builds the
 * first time the pass asks for it and destroys with the view, or when the
 * pass leaves the list.
 */

#pragma once

#include <cstddef>
#include <memory>
#include <type_traits>
#include <typeindex>
#include <typeinfo>
#include <utility>
#include <vector>

#include <core/export.hpp>

namespace rendering_engine
{
    /**
     * @brief The base of what a pass keeps for one view.
     *
     * Its destructor releases whatever the derived type holds, GPU
     * resources included (through the device the derived type keeps), so a
     * view's history never outlives the view.
     */
    struct ALPHA_API pass_view_state
    {
        pass_view_state() = default;
        virtual ~pass_view_state() = default;

        pass_view_state(const pass_view_state&) = delete;
        pass_view_state& operator=(const pass_view_state&) = delete;
    };

    /**
     * @brief The per-pass states of one view, keyed by the pass that owns
     *        each and the state's type.
     *
     * A pass reaches its own through @c frame_context::view_state; a type
     * deriving from another pass's (the temporal upscaler's base and its
     * implementation) keeps one state of each type. A handful of entries
     * per view, so the lookup walks them. Main thread only.
     */
    class ALPHA_API pass_view_states
    {
    public:
        pass_view_states() = default;
        ~pass_view_states();

        pass_view_states(const pass_view_states&) = delete;
        pass_view_states& operator=(const pass_view_states&) = delete;

        /**
         * @brief The @p T @p owner keeps here, constructed from @p args the
         *        first time it is asked for.
         */
        template<typename T, typename... Args>
        T& get(const void* owner, Args&&... args)
        {
            static_assert(std::is_base_of_v<pass_view_state, T>, "a pass's view state derives from pass_view_state");
            if (pass_view_state* existing = find_entry(owner, typeid(T)); existing != nullptr)
            {
                return static_cast<T&>(*existing);
            }
            auto created = std::make_unique<T>(std::forward<Args>(args)...);
            T& result = *created;
            m_entries.push_back({owner, std::type_index{typeid(T)}, std::move(created)});
            return result;
        }

        /** @brief The @p T @p owner keeps here, or null when it has none. */
        template<typename T>
        T* find(const void* owner) const
        {
            static_assert(std::is_base_of_v<pass_view_state, T>, "a pass's view state derives from pass_view_state");
            return static_cast<T*>(find_entry(owner, typeid(T)));
        }

        /** @brief Destroys every state @p owner keeps here; the pass is leaving the list. */
        void drop(const void* owner);

        /** @brief Destroys every state, in the reverse of the order they were made in. */
        void clear();

        /** @brief Number of states held. */
        std::size_t size() const noexcept
        {
            return m_entries.size();
        }

    private:
        struct entry
        {
            const void* owner{nullptr};
            std::type_index type;
            std::unique_ptr<pass_view_state> state;
        };

        pass_view_state* find_entry(const void* owner, const std::type_info& type) const;

        std::vector<entry> m_entries;
    };
} // namespace rendering_engine
