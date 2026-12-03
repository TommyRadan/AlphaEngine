// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file memory_tracking.hpp
 * @brief Per-subsystem CPU memory counters: tagged allocations, a tracking
 *        allocator for standard containers, and tracked blocks for memory
 *        a subsystem holds in a buffer of its own.
 *
 * Each @ref core::memory::tag has a counter of live bytes, live
 * allocations and the peak of its live bytes, updated with relaxed atomics,
 * so any thread records into it and the editor reads a consistent enough
 * picture without a lock. Nothing replaces the global allocator: a
 * subsystem reports what it holds, through a hook its library offers (Jolt's
 * allocation functions, Lua's allocator), through @ref tracking_allocator,
 * or by keeping a @ref tracked_block beside a buffer it owns.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string_view>
#include <utility>

#include <core/export.hpp>

namespace core::memory
{
    /** @brief The subsystem an allocation is charged to. */
    enum class tag : std::uint8_t
    {
        audio,
        physics,
        scripting,
        io,
        other,
        count
    };

    /** @brief The number of tags, @ref tag::count. */
    inline constexpr std::size_t tag_count = static_cast<std::size_t>(tag::count);

    /** @brief The name the editor and the logs show for @p t. */
    ALPHA_API std::string_view tag_name(tag t) noexcept;

    /** @brief One tag's counters, as @ref stats reads them. */
    struct tag_stats
    {
        /** @brief Bytes live now. */
        std::int64_t bytes{0};
        /** @brief Allocations live now. */
        std::int64_t allocations{0};
        /** @brief The most bytes that were live at once since start-up (or @ref reset_peaks). */
        std::int64_t peak_bytes{0};
    };

    /** @brief Charges @p bytes in one allocation to @p t. Thread-safe. */
    ALPHA_API void record_allocation(tag t, std::size_t bytes) noexcept;

    /** @brief Returns @p bytes in one allocation charged to @p t. Thread-safe. */
    ALPHA_API void record_free(tag t, std::size_t bytes) noexcept;

    /**
     * @brief Moves a live allocation charged to @p t from @p old_bytes to
     *        @p new_bytes, as a reallocation in place does. Thread-safe.
     */
    ALPHA_API void record_resize(tag t, std::size_t old_bytes, std::size_t new_bytes) noexcept;

    /** @brief The counters of @p t. */
    ALPHA_API tag_stats stats(tag t) noexcept;

    /** @brief Every tag's counters, indexed by tag. */
    ALPHA_API std::array<tag_stats, tag_count> all_stats() noexcept;

    /** @brief Sets every tag's peak to its live bytes. */
    ALPHA_API void reset_peaks() noexcept;

    /**
     * @brief A standard allocator that charges what it allocates to @p Tag.
     *
     * Stateless, so every instance compares equal and a container that uses
     * it is as cheap to move and swap as one on @c std::allocator.
     */
    template<typename T, tag Tag>
    struct tracking_allocator
    {
        using value_type = T;

        template<typename U>
        struct rebind
        {
            using other = tracking_allocator<U, Tag>;
        };

        tracking_allocator() noexcept = default;

        template<typename U>
        tracking_allocator(const tracking_allocator<U, Tag>& /*other*/) noexcept
        {
        }

        T* allocate(std::size_t n)
        {
            T* result = static_cast<T*>(::operator new(n * sizeof(T), std::align_val_t{alignof(T)}));
            record_allocation(Tag, n * sizeof(T));
            return result;
        }

        void deallocate(T* p, std::size_t n) noexcept
        {
            record_free(Tag, n * sizeof(T));
            ::operator delete(p, std::align_val_t{alignof(T)});
        }

        template<typename U>
        bool operator==(const tracking_allocator<U, Tag>& /*other*/) const noexcept
        {
            return true;
        }

        template<typename U>
        bool operator!=(const tracking_allocator<U, Tag>& /*other*/) const noexcept
        {
            return false;
        }
    };

    /**
     * @brief Charges a fixed number of bytes to a tag for as long as it lives.
     *
     * Kept beside a buffer that a subsystem fills through an interface that
     * takes a plain container (a decoded clip's samples, say), so the buffer
     * is counted without changing its type. Move-only: a moved-from block
     * charges nothing.
     */
    class tracked_block
    {
    public:
        tracked_block() noexcept = default;

        tracked_block(tag t, std::size_t bytes) noexcept : m_tag{t}, m_bytes{bytes}
        {
            if (m_bytes > 0)
            {
                record_allocation(m_tag, m_bytes);
            }
        }

        tracked_block(const tracked_block&) = delete;
        tracked_block& operator=(const tracked_block&) = delete;

        tracked_block(tracked_block&& other) noexcept
            : m_tag{other.m_tag}, m_bytes{std::exchange(other.m_bytes, std::size_t{0})}
        {
        }

        tracked_block& operator=(tracked_block&& other) noexcept
        {
            if (this != &other)
            {
                release();
                m_tag = other.m_tag;
                m_bytes = std::exchange(other.m_bytes, std::size_t{0});
            }
            return *this;
        }

        ~tracked_block()
        {
            release();
        }

        /** @brief The bytes charged. */
        std::size_t bytes() const noexcept
        {
            return m_bytes;
        }

        /** @brief Returns the bytes to the tag; the block then charges nothing. */
        void release() noexcept
        {
            if (m_bytes > 0)
            {
                record_free(m_tag, m_bytes);
                m_bytes = 0;
            }
        }

    private:
        tag m_tag{tag::other};
        std::size_t m_bytes{0};
    };
} // namespace core::memory
