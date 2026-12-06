// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file sampler_cache.hpp
 * @brief Sampler keys and the deduplicating sampler cache every backend
 *        builds its sampler objects through.
 *
 * A sampler is a small immutable state object, and a device caps how many
 * may exist at once (Vulkan's @c maxSamplerAllocationCount is 4000 on some
 * drivers; a D3D12 sampler heap holds 2048). The engine names far fewer
 * distinct sampler states than it creates textures and standalone
 * samplers, so a backend never creates a native sampler per request: it
 * normalizes the request (@ref normalize_sampler), looks it up in a
 * @ref sampler_cache, and creates the native object only on a miss. Every
 * texture created with the same sampling state and every
 * @c device::create_sampler call with an equal descriptor share one
 * native sampler.
 *
 * Cached samplers live until the cache is cleared at device shutdown, so
 * the native object a handle or a texture names never has to outlive a
 * submission through deferred destruction; the number of distinct states
 * bounds the cache.
 *
 * The key logic runs without a device and is unit-tested.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>

#include <rendering_engine/gpu/texture.hpp>

namespace rendering_engine::gpu
{
    /**
     * @brief The canonical form of @p descriptor as a device builds it.
     *
     * Two descriptors that produce the same native sampler normalize to
     * equal values, so they share one cache entry:
     *   - the anisotropy is clamped as @ref effective_anisotropy does
     *     (1 when the device does not grant the feature);
     *   - a sampler without a mip filter reads level 0 only, so its LOD
     *     range collapses to [0, 0] (the bias stays: it still decides
     *     between the minification and magnification filters);
     *   - the comparison function is dropped when comparison is off;
     *   - the border colour is dropped unless an axis clamps to the
     *     border.
     *
     * @param descriptor        The requested sampler state.
     * @param anisotropy_granted Whether the device enabled anisotropic filtering.
     * @param device_max_anisotropy The device's largest supported anisotropy.
     */
    sampler_descriptor
    normalize_sampler(const sampler_descriptor& descriptor, bool anisotropy_granted, float device_max_anisotropy);

    /**
     * @brief The sampler a texture created from @p descriptor is sampled
     *        through when its binding names no standalone sampler.
     *
     * It carries the descriptor's filters and address modes, the mip
     * filter of @ref effective_mipmap_filter for a texture with
     * @p mip_levels levels, and, for an @c anisotropic texture (a surface
     * texture), @p texture_anisotropy (the level
     * @c device::set_texture_anisotropy set) and @p texture_lod_bias (the
     * bias @c device::set_texture_lod_bias set). The result still goes
     * through @ref normalize_sampler.
     */
    sampler_descriptor texture_sampler_descriptor(const texture_descriptor& descriptor,
                                                  uint32_t mip_levels,
                                                  float texture_anisotropy,
                                                  float texture_lod_bias);

    /// @brief A hash of every field of @p descriptor, equal for equal descriptors.
    size_t hash_sampler(const sampler_descriptor& descriptor);

    /// @brief @ref hash_sampler as a function object, for unordered containers.
    struct sampler_descriptor_hash
    {
        size_t operator()(const sampler_descriptor& descriptor) const
        {
            return hash_sampler(descriptor);
        }
    };

    /**
     * @brief A deduplicating store of native samplers keyed by their
     *        normalized descriptor.
     *
     * The backend stores its native handle as a @c uint64_t (a
     * @c VkSampler is a 64-bit handle on every platform the engine
     * targets). @ref acquire calls the backend's create function only for
     * a descriptor it has not seen; @ref clear hands every native handle
     * to the backend's destroy function. Not thread-safe: the device
     * creates samplers on the thread that owns it.
     */
    class sampler_cache
    {
    public:
        /**
         * @brief The native sampler for @p normalized, created by
         *        @p create on the first request.
         *
         * @param normalized A descriptor already passed through @ref normalize_sampler.
         * @param create     Called as @c create(normalized) on a miss; returns
         *                   the native handle, or 0 on failure, which is not cached.
         * @return The native handle, or 0 when creation failed.
         */
        template<typename Create>
        uint64_t acquire(const sampler_descriptor& normalized, Create&& create)
        {
            ++m_requests;
            if (const auto found = m_samplers.find(normalized); found != m_samplers.end())
            {
                return found->second;
            }
            const uint64_t native = std::forward<Create>(create)(normalized);
            if (native != 0)
            {
                m_samplers.emplace(normalized, native);
            }
            return native;
        }

        /// @brief Hands every cached native handle to @p destroy and empties the cache.
        template<typename Destroy>
        void clear(Destroy&& destroy)
        {
            for (const auto& [descriptor, native] : m_samplers)
            {
                destroy(native);
            }
            m_samplers.clear();
        }

        /// @brief The number of distinct native samplers the cache holds.
        size_t size() const
        {
            return m_samplers.size();
        }

        /// @brief The number of @ref acquire calls, hits and misses alike.
        uint64_t requests() const
        {
            return m_requests;
        }

    private:
        std::unordered_map<sampler_descriptor, uint64_t, sampler_descriptor_hash> m_samplers;
        uint64_t m_requests{0};
    };
} // namespace rendering_engine::gpu
