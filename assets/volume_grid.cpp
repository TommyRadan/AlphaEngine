// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/volume_grid.hpp>

#include <cmath>
#include <cstring>
#include <limits>

// PNanoVDB's C path, the one its HLSL path is the twin of: 32-bit addresses
// as the shaders use, and every read checked against the buffer's size, so a
// malformed grid reads zeros rather than past its buffer.
#define PNANOVDB_C
#define PNANOVDB_ADDRESS_32
#define PNANOVDB_BUF_BOUNDS_CHECK
#include <PNanoVDB.h>

namespace assets
{
    namespace
    {
        constexpr std::uint64_t k_magic_numb = 0x304244566f6e614eULL; // "NanoVDB0"
        constexpr std::uint64_t k_magic_grid = 0x314244566f6e614eULL; // "NanoVDB1"
        constexpr std::uint64_t k_magic_file = 0x324244566f6e614eULL; // "NanoVDB2"
        constexpr std::uint32_t k_major_version = 32;
        constexpr std::size_t k_header_bytes = 16;
        constexpr std::size_t k_meta_bytes = 176;

        /** @brief The major version of a packed NanoVDB version: major << 21 | minor << 10 | patch. */
        constexpr std::uint32_t major_of(std::uint32_t version) noexcept
        {
            return version >> 21u;
        }

        template<typename T>
        T read_at(std::span<const std::byte> bytes, std::size_t offset) noexcept
        {
            T value{};
            std::memcpy(&value, bytes.data() + offset, sizeof(T));
            return value;
        }

        pnanovdb_buf_t buffer_of(const volume_grid& grid) noexcept
        {
            // PNanoVDB takes a mutable pointer but only reads through it.
            return pnanovdb_make_buf(const_cast<std::uint32_t*>(grid.words.data()), grid.words.size());
        }

        pnanovdb_grid_handle_t grid_handle() noexcept
        {
            pnanovdb_grid_handle_t grid{};
            grid.address = pnanovdb_address_null();
            return grid;
        }

        /** @brief Checks a grid's own header against what the file's metadata says of it. */
        bool check_grid(const volume_grid& grid, std::uint64_t meta_size, std::string& reason)
        {
            const pnanovdb_buf_t buf = buffer_of(grid);
            const pnanovdb_grid_handle_t handle = grid_handle();
            const std::uint64_t magic = pnanovdb_grid_get_magic(buf, handle);
            if (magic != k_magic_numb && magic != k_magic_grid)
            {
                reason = "its buffer does not start with a grid";
                return false;
            }
            if (major_of(pnanovdb_grid_get_version(buf, handle)) != k_major_version)
            {
                reason = "its buffer is of another NanoVDB version";
                return false;
            }
            if (pnanovdb_grid_get_grid_type(buf, handle) != PNANOVDB_GRID_TYPE_FLOAT)
            {
                reason = "its buffer is not a grid of floats";
                return false;
            }
            if (pnanovdb_grid_get_grid_size(buf, handle) != meta_size)
            {
                reason = "its buffer's size is not the one the file gives it";
                return false;
            }
            return true;
        }

        const char* grid_type_name(std::uint32_t type) noexcept
        {
            switch (type)
            {
            case PNANOVDB_GRID_TYPE_DOUBLE:
                return "double";
            case PNANOVDB_GRID_TYPE_HALF:
                return "half";
            case PNANOVDB_GRID_TYPE_FP4:
                return "fp4";
            case PNANOVDB_GRID_TYPE_FP8:
                return "fp8";
            case PNANOVDB_GRID_TYPE_FP16:
                return "fp16";
            case PNANOVDB_GRID_TYPE_FPN:
                return "fpn";
            case PNANOVDB_GRID_TYPE_VEC3F:
                return "vec3f";
            default:
                return "other";
            }
        }
    } // namespace

    const volume_grid* volume_asset::find(std::string_view name) const noexcept
    {
        for (const volume_grid& grid : grids)
        {
            if (grid.name == name)
            {
                return &grid;
            }
        }
        return nullptr;
    }

    std::optional<volume_asset>
    read_volume(std::span<const std::byte> bytes, std::string_view label, std::string& error)
    {
        const std::string name_of_file{label};
        const auto fail = [&](const std::string& reason) -> std::optional<volume_asset>
        {
            error = name_of_file + ": " + reason;
            return std::nullopt;
        };

        volume_asset asset;
        std::size_t at = 0;
        while (at < bytes.size())
        {
            if (bytes.size() - at < k_header_bytes)
            {
                return fail("the file ends inside a segment's header");
            }
            const auto magic = read_at<std::uint64_t>(bytes, at);
            const auto version = read_at<std::uint32_t>(bytes, at + 8);
            const auto grid_count = read_at<std::uint16_t>(bytes, at + 12);
            const auto codec = read_at<std::uint16_t>(bytes, at + 14);
            if (magic == k_magic_grid)
            {
                return fail("it is a raw grid buffer, not a NanoVDB file; write it with NanoVDB's file writer");
            }
            if (magic != k_magic_numb && magic != k_magic_file)
            {
                return fail("it is not a NanoVDB file");
            }
            if (major_of(version) != k_major_version)
            {
                return fail("it is of NanoVDB version " + std::to_string(major_of(version)) + ", not " +
                            std::to_string(k_major_version));
            }
            if (codec != 0)
            {
                return fail("its grids are compressed; write it uncompressed (nanovdb_convert without -z or -b)");
            }
            if (grid_count == 0)
            {
                return fail("a segment holds no grid");
            }
            at += k_header_bytes;

            struct pending
            {
                std::string name;
                std::uint64_t grid_size;
                std::uint64_t file_size;
                std::uint64_t voxels;
                std::array<double, 6> world;
                std::array<std::int32_t, 6> index;
                std::array<double, 3> voxel_size;
            };
            std::vector<pending> metas;
            for (std::uint16_t g = 0; g < grid_count; ++g)
            {
                if (bytes.size() - at < k_meta_bytes)
                {
                    return fail("the file ends inside a grid's metadata");
                }
                pending meta{};
                meta.grid_size = read_at<std::uint64_t>(bytes, at);
                meta.file_size = read_at<std::uint64_t>(bytes, at + 8);
                meta.voxels = read_at<std::uint64_t>(bytes, at + 24);
                const auto grid_type = read_at<std::uint32_t>(bytes, at + 32);
                for (std::size_t i = 0; i < 6; ++i)
                {
                    meta.world[i] = read_at<double>(bytes, at + 40 + i * 8);
                    meta.index[i] = read_at<std::int32_t>(bytes, at + 88 + i * 4);
                }
                for (std::size_t i = 0; i < 3; ++i)
                {
                    meta.voxel_size[i] = read_at<double>(bytes, at + 112 + i * 8);
                }
                const auto name_size = read_at<std::uint32_t>(bytes, at + 136);
                const auto grid_codec = read_at<std::uint16_t>(bytes, at + 168);
                at += k_meta_bytes;
                if (bytes.size() - at < name_size)
                {
                    return fail("the file ends inside a grid's name");
                }
                // The name is stored with its terminating zero.
                const auto* chars = reinterpret_cast<const char*>(bytes.data() + at);
                meta.name.assign(chars, ::strnlen(chars, name_size));
                at += name_size;
                if (grid_type != PNANOVDB_GRID_TYPE_FLOAT)
                {
                    return fail("its grid '" + meta.name + "' holds " + grid_type_name(grid_type) +
                                " values; only grids of 32-bit floats are read");
                }
                if (grid_codec != 0 || meta.file_size != meta.grid_size)
                {
                    return fail("its grid '" + meta.name + "' is compressed");
                }
                if (meta.grid_size == 0 || meta.grid_size % 4 != 0 ||
                    meta.grid_size > std::numeric_limits<std::uint32_t>::max())
                {
                    return fail("its grid '" + meta.name + "' has a buffer of " + std::to_string(meta.grid_size) +
                                " bytes; a grid's buffer is a whole number of words under 4 GiB");
                }
                metas.push_back(std::move(meta));
            }

            for (pending& meta : metas)
            {
                if (bytes.size() - at < meta.file_size)
                {
                    return fail("the file ends inside the grid '" + meta.name + "'");
                }
                volume_grid grid;
                grid.name = std::move(meta.name);
                grid.words.resize(static_cast<std::size_t>(meta.grid_size / 4));
                std::memcpy(grid.words.data(), bytes.data() + at, static_cast<std::size_t>(meta.grid_size));
                at += static_cast<std::size_t>(meta.file_size);
                std::string reason;
                if (!check_grid(grid, meta.grid_size, reason))
                {
                    return fail("its grid '" + grid.name + "' is not readable: " + reason);
                }
                for (std::size_t i = 0; i < 3; ++i)
                {
                    grid.index_min[i] = meta.index[i];
                    grid.index_max[i] = meta.index[3 + i];
                }
                const auto narrow = [](double a, double b, double c)
                { return core::math::vec3{static_cast<float>(a), static_cast<float>(b), static_cast<float>(c)}; };
                grid.world_min = narrow(meta.world[0], meta.world[1], meta.world[2]);
                grid.world_max = narrow(meta.world[3], meta.world[4], meta.world[5]);
                grid.voxel_size = narrow(meta.voxel_size[0], meta.voxel_size[1], meta.voxel_size[2]);
                grid.active_voxels = meta.voxels;
                asset.grids.push_back(std::move(grid));
            }
        }
        if (asset.grids.empty())
        {
            return fail("it holds no grid");
        }
        return asset;
    }

    float volume_value(const volume_grid& grid, const std::array<std::int32_t, 3>& ijk) noexcept
    {
        if (grid.words.empty())
        {
            return 0.0f;
        }
        const pnanovdb_buf_t buf = buffer_of(grid);
        const pnanovdb_tree_handle_t tree = pnanovdb_grid_get_tree(buf, grid_handle());
        const pnanovdb_root_handle_t root = pnanovdb_tree_get_root(buf, tree);
        pnanovdb_coord_t coord{ijk[0], ijk[1], ijk[2]};
        const pnanovdb_address_t address = pnanovdb_root_get_value_address(PNANOVDB_GRID_TYPE_FLOAT, buf, root, &coord);
        return pnanovdb_read_float(buf, address);
    }

    float sample_volume_index(const volume_grid& grid, const core::math::vec3& index) noexcept
    {
        if (grid.words.empty())
        {
            return 0.0f;
        }
        const pnanovdb_buf_t buf = buffer_of(grid);
        const pnanovdb_tree_handle_t tree = pnanovdb_grid_get_tree(buf, grid_handle());
        pnanovdb_readaccessor_t accessor{};
        pnanovdb_readaccessor_init(&accessor, pnanovdb_tree_get_root(buf, tree));

        const float fx = std::floor(index.x);
        const float fy = std::floor(index.y);
        const float fz = std::floor(index.z);
        const float tx = index.x - fx;
        const float ty = index.y - fy;
        const float tz = index.z - fz;
        const auto base_x = static_cast<std::int32_t>(fx);
        const auto base_y = static_cast<std::int32_t>(fy);
        const auto base_z = static_cast<std::int32_t>(fz);
        std::array<float, 8> corner{};
        for (std::int32_t c = 0; c < 8; ++c)
        {
            pnanovdb_coord_t coord{base_x + (c & 1), base_y + ((c >> 1) & 1), base_z + ((c >> 2) & 1)};
            const pnanovdb_address_t address =
                pnanovdb_readaccessor_get_value_address(PNANOVDB_GRID_TYPE_FLOAT, buf, &accessor, &coord);
            corner[static_cast<std::size_t>(c)] = pnanovdb_read_float(buf, address);
        }
        const float x00 = corner[0] + (corner[1] - corner[0]) * tx;
        const float x10 = corner[2] + (corner[3] - corner[2]) * tx;
        const float x01 = corner[4] + (corner[5] - corner[4]) * tx;
        const float x11 = corner[6] + (corner[7] - corner[6]) * tx;
        const float y0 = x00 + (x10 - x00) * ty;
        const float y1 = x01 + (x11 - x01) * ty;
        return y0 + (y1 - y0) * tz;
    }

    core::math::vec3 volume_world_to_index(const volume_grid& grid, const core::math::vec3& world) noexcept
    {
        if (grid.words.empty())
        {
            return world;
        }
        const pnanovdb_buf_t buf = buffer_of(grid);
        pnanovdb_vec3_t point{world.x, world.y, world.z};
        const pnanovdb_vec3_t index = pnanovdb_grid_world_to_indexf(buf, grid_handle(), &point);
        return core::math::vec3{index.x, index.y, index.z};
    }

    float sample_volume_world(const volume_grid& grid, const core::math::vec3& world) noexcept
    {
        return sample_volume_index(grid, volume_world_to_index(grid, world));
    }
} // namespace assets
