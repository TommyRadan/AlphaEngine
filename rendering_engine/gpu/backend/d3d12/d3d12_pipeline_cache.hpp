// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_pipeline_cache.hpp
 * @brief @c d3d12_pipeline_cache: compiled pipeline states kept on disk
 *        from one launch to the next, through an @c ID3D12PipelineLibrary.
 *
 * Internal to the backend. The library is read from
 * @c d3d12_pipelines.bin in @ref shader_cache_directory, so the
 * @c ALPHAENGINE_SHADER_CACHE switch covers it as it covers the compiled
 * shaders, and written back at shutdown when it gained a state. A state is
 * named by a digest of its description and of everything the description
 * points at (the shaders' DXIL, the input layout, the serialised root
 * signature), so a changed shader or state never loads a stale one. The
 * names the library holds are kept beside it (@c d3d12_pipelines.idx),
 * so a state it does not hold is compiled without asking it first. A
 * driver or adapter that does not take the library's data, or a device
 * without pipeline libraries (some WARP versions), leaves the cache off;
 * every state then compiles as it would without one.
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#include <rendering_engine/gpu/backend/d3d12/d3d12_common.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    class d3d12_pipeline_cache
    {
    public:
        /**
         * @brief Opens the cache over @p directory's library file; an empty
         *        directory leaves it off. Where the directory has none, the
         *        copy shared under the adapter's @p identity is fetched
         *        first (gpu/pipeline_cache_sharing.hpp), and @ref destroy
         *        shares what it writes back.
         */
        void create(ID3D12Device* device, const std::filesystem::path& directory, const std::string& identity);

        /** @brief Writes the library back when it gained a state, and closes it. */
        void destroy();

        /**
         * @brief The state @p desc describes, loaded from the cache or
         *        compiled and added to it; @p root_digest names the
         *        serialised root signature the description points at.
         */
        com_ptr<ID3D12PipelineState> graphics(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64_t root_digest);

        /**
         * @brief @ref graphics for a mesh pipeline's state: @p desc's
         *        pixel stage and fixed-function state (its vertex input,
         *        vertex, geometry and tessellation stages unused) behind
         *        @p amplification, empty for none, and @p mesh_stage, created from
         *        a pipeline state stream (@c ID3D12Device2).
         */
        com_ptr<ID3D12PipelineState> mesh(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc,
                                          const D3D12_SHADER_BYTECODE& amplification,
                                          const D3D12_SHADER_BYTECODE& mesh_stage,
                                          uint64_t root_digest);

        /** @brief @ref graphics for a compute state. */
        com_ptr<ID3D12PipelineState> compute(const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc, uint64_t root_digest);

        /** @brief States the cache served from disk and states it compiled, since @ref create. */
        uint64_t hits() const noexcept
        {
            return m_hits;
        }

        uint64_t misses() const noexcept
        {
            return m_misses;
        }

    private:
        ID3D12Device* m_device{nullptr};
        com_ptr<ID3D12PipelineLibrary> m_library;
        // The library reads its states from this memory for as long as it
        // lives.
        std::vector<char> m_data;
        std::filesystem::path m_file;
        std::filesystem::path m_index_file;
        // The keys the library and its index are shared under.
        std::string m_shared_library_key;
        std::string m_shared_index_key;
        std::unordered_set<std::wstring> m_names;
        std::mutex m_mutex;
        bool m_dirty{false};
        uint64_t m_hits{0};
        uint64_t m_misses{0};
    };
} // namespace rendering_engine::gpu::backend::d3d12
