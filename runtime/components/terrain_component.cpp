// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/terrain_component.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <utility>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/png_encode.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/math/mat4.hpp>
#include <core/math/math.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <rendering_engine/resources/virtual_texture.hpp>
#include <rendering_engine/terrain/terrain_virtual_texture.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>

namespace
{
    namespace math = core::math;
    namespace names = rendering_engine::terrain_material_names;

    // The edits a terrain keeps for its collider; past this many the
    // collider is built again.
    constexpr std::size_t max_logged_edits = 256;

    // The next of the revisions that tell the terrains' map changes and
    // edits apart.
    uint64_t next_revision()
    {
        static std::atomic<uint64_t> last{0};
        return ++last;
    }

    // The VFS path of the file @p reference names, a GUID (looked up in
    // @p services' asset database) or a VFS path; false with @p error saying
    // why when there is none.
    bool path_of(const std::string& reference,
                 const runtime::engine_services* services,
                 std::string& path,
                 std::string& error)
    {
        path = reference;
        if (reference.empty())
        {
            error = "it was not set from a file";
            return false;
        }
        if (const std::optional<core::guid> id = core::guid::parse(reference))
        {
            const assets::asset_database* database = services != nullptr ? services->asset_database : nullptr;
            const std::optional<std::string> found = database != nullptr ? database->path_of(*id) : std::nullopt;
            if (!found.has_value())
            {
                error = database == nullptr ? "no asset database to look the GUID up in"
                                            : "the asset database has no asset of that GUID";
                return false;
            }
            path = *found;
        }
        return true;
    }

    // Reads the file @p reference names (@ref path_of) into @p bytes, with
    // the path it read in @p path; false with @p error saying why when it
    // cannot.
    bool read_reference(const std::string& reference,
                        const runtime::engine_services* services,
                        std::vector<std::byte>& bytes,
                        std::string& path,
                        std::string& error)
    {
        return path_of(reference, services, path, error) &&
               core::default_vfs().read_file(core::os::utf8_path(path), bytes, &error);
    }

    bool any_hole(const assets::image& splat)
    {
        const assets::color* pixels = splat.get_pixels();
        if (pixels == nullptr)
        {
            return false;
        }
        const std::size_t count = static_cast<std::size_t>(splat.get_width()) * splat.get_height();
        return std::any_of(
            pixels, pixels + count, [](const assets::color& texel) { return assets::is_terrain_hole(texel); });
    }

    core::math::vec3 transform_point(const core::math::mat4& m, const core::math::vec3& p)
    {
        const core::math::vec4 result = m * core::math::vec4{p.x, p.y, p.z, 1.0f};
        return core::math::vec3{result.x, result.y, result.z};
    }

    // The point the tiles are picked from: the active camera's eye, or,
    // with no camera, a point high above the terrain, which draws it
    // coarsest.
    core::math::vec3 viewer_of(const rendering_engine::render_world& world, const core::math::mat4& terrain_world)
    {
        if (const rendering_engine::camera_proxy* camera = world.camera(world.active_camera()))
        {
            const float* m = camera->world.data();
            return core::math::vec3{m[12], m[13], m[14]};
        }
        return transform_point(terrain_world, core::math::vec3{0.0f, 0.0f, 1.0e6f});
    }

    const assets::heightmap& empty_heightmap()
    {
        static const assets::heightmap empty{};
        return empty;
    }
} // namespace

runtime::terrain_component::terrain_component()
    : m_heights{std::make_shared<assets::heightmap>()}, m_maps_revision{next_revision()}
{
    m_edit_revision = m_maps_revision;
    m_edits_after = m_edit_revision;
}

runtime::terrain_component::~terrain_component() = default;

runtime::terrain_component::terrain_component(terrain_component&&) noexcept = default;

runtime::terrain_component& runtime::terrain_component::operator=(terrain_component&&) noexcept = default;

runtime::terrain_component runtime::terrain_component::clone() const
{
    terrain_component copy;
    copy.size = size;
    copy.height_scale = height_scale;
    copy.lod_distance = lod_distance;
    copy.casts_shadow = casts_shadow;
    copy.joined_edges = joined_edges;
    copy.source_size = source_size;
    copy.source_offset = source_offset;
    copy.m_apron = m_apron;
    copy.set_heightmap(heightmap(), m_heightmap_reference);
    copy.set_splat_map(m_splat, m_splat_reference);
    copy.m_layers = m_layers;
    copy.m_layer_textures = m_layer_textures;
    copy.m_layer_paths = m_layer_paths;
    copy.m_virtual_albedo = m_virtual_albedo;
    copy.m_virtual_albedo_path = m_virtual_albedo_path;
    return copy;
}

const assets::heightmap& runtime::terrain_component::heightmap() const noexcept
{
    return m_heights != nullptr ? *m_heights : empty_heightmap();
}

void runtime::terrain_component::on_attach(node& owner)
{
    runtime::scene* scene = owner.scene();
    m_world = scene != nullptr ? scene->world() : nullptr;
    if (m_world == nullptr)
    {
        LOG_WRN("runtime::terrain_component::on_attach: node has no scene render_world; the terrain is not drawn");
    }
    m_active = owner.is_effective_active();
}

void runtime::terrain_component::on_destroy()
{
    if (m_world != nullptr)
    {
        m_renderer.release(*m_world);
    }
    m_world = nullptr;
}

void runtime::terrain_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    m_active = active;
    if (m_world != nullptr)
    {
        m_renderer.set_visible(*m_world, active);
    }
}

bool runtime::terrain_component::set_heightmap(const std::string& reference, const engine_services* services)
{
    if (reference.empty())
    {
        set_heightmap(assets::heightmap{});
        return true;
    }
    std::vector<std::byte> bytes;
    std::string path;
    std::string error;
    if (!read_reference(reference, services, bytes, path, error))
    {
        LOG_WRN(
            "runtime::terrain_component: the heightmap '%s' could not be read (%s)", reference.c_str(), error.c_str());
        return false;
    }
    std::optional<assets::heightmap> heights = assets::decode_heightmap(bytes, path, error);
    if (!heights.has_value())
    {
        LOG_WRN("runtime::terrain_component: the heightmap '%s' is not one (%s)", reference.c_str(), error.c_str());
        return false;
    }
    set_heightmap(std::move(*heights), reference);
    return true;
}

void runtime::terrain_component::set_heightmap(assets::heightmap heights, std::string reference)
{
    if (m_apron && heights.valid() && !heights.has_apron())
    {
        if (std::optional<assets::heightmap> inner = assets::unpad_heightmap(heights))
        {
            heights = std::move(*inner);
        }
    }
    m_heights = std::make_shared<assets::heightmap>(std::move(heights));
    m_heightmap_reference = m_heights->valid() ? std::move(reference) : std::string{};
    m_heights_dirty = true;
    m_heights_modified = false;
    reset_edits();
}

bool runtime::terrain_component::set_splat_map(const std::string& reference, const engine_services* services)
{
    if (reference.empty())
    {
        set_splat_map(assets::image{});
        return true;
    }
    std::vector<std::byte> bytes;
    std::string path;
    std::string error;
    if (!read_reference(reference, services, bytes, path, error))
    {
        LOG_WRN(
            "runtime::terrain_component: the splat map '%s' could not be read (%s)", reference.c_str(), error.c_str());
        return false;
    }
    try
    {
        set_splat_map(assets::image{reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()}, reference);
        return true;
    }
    catch (const std::exception& decode_error)
    {
        LOG_WRN("runtime::terrain_component: the splat map '%s' is not an image (%s)",
                reference.c_str(),
                decode_error.what());
        return false;
    }
}

void runtime::terrain_component::set_splat_map(assets::image splat, std::string reference)
{
    m_splat = std::move(splat);
    m_splat_reference = m_splat.get_pixels() != nullptr ? std::move(reference) : std::string{};
    m_has_holes = any_hole(m_splat);
    m_splat_dirty = true;
    m_splat_modified = false;
    reset_edits();
}

void runtime::terrain_component::reset_edits()
{
    m_maps_revision = next_revision();
    m_edits.clear();
    m_edits_after = m_edit_revision;
}

assets::terrain_edit runtime::terrain_component::apply_brush(const node& owner,
                                                             const core::math::vec3& centre,
                                                             const assets::terrain_brush& brush)
{
    if (m_heights == nullptr)
    {
        return {};
    }
    const core::math::vec3 local = transform_point(core::math::inverse(owner.world_matrix()), centre);
    const bool paints =
        brush.mode == assets::terrain_brush_mode::paint || brush.mode == assets::terrain_brush_mode::hole;
    if (paints && m_splat.get_pixels() == nullptr && m_heights->valid())
    {
        const uint32_t cells = m_heights->resolution - 1u;
        m_splat = assets::image{cells, cells, assets::terrain_even_weights};
        m_splat_dirty = true;
        m_splat_modified = true;
    }
    const assets::terrain_edit edit = assets::apply_terrain_brush(
        *m_heights, m_splat, size, height_scale, core::math::vec2{local.x, local.y}, local.z, brush);
    if (!edit.texels.empty())
    {
        // A brush that cuts makes a hole; one that paints may fill the last.
        m_has_holes = brush.mode == assets::terrain_brush_mode::hole || (m_has_holes && any_hole(m_splat));
    }
    note_edit(edit);
    return edit;
}

bool runtime::terrain_component::write_maps(const assets::terrain_rect& samples,
                                            std::span<const uint16_t> heights,
                                            const assets::terrain_rect& texels,
                                            std::span<const assets::color> splat)
{
    const auto area = [](const assets::terrain_rect& rect)
    {
        return rect.empty() ? std::size_t{0}
                            : static_cast<std::size_t>(rect.max_x - rect.min_x) * (rect.max_y - rect.min_y);
    };
    const uint32_t resolution = m_heights != nullptr ? m_heights->resolution : 0u;
    if (!samples.empty() &&
        (samples.max_x > resolution || samples.max_y > resolution || heights.size() < area(samples)))
    {
        return false;
    }
    if (!texels.empty() &&
        (texels.max_x > m_splat.get_width() || texels.max_y > m_splat.get_height() || splat.size() < area(texels)))
    {
        return false;
    }
    assets::terrain_edit edit{};
    if (!samples.empty())
    {
        const uint32_t width = samples.max_x - samples.min_x;
        for (uint32_t row = samples.min_y; row < samples.max_y; ++row)
        {
            const std::span<const uint16_t> source =
                heights.subspan(static_cast<std::size_t>(row - samples.min_y) * width, width);
            std::copy(source.begin(),
                      source.end(),
                      m_heights->samples.begin() + static_cast<std::ptrdiff_t>(row) * resolution + samples.min_x);
        }
        edit.samples = samples;
    }
    if (!texels.empty())
    {
        const uint32_t width = texels.max_x - texels.min_x;
        for (uint32_t y = texels.min_y; y < texels.max_y; ++y)
        {
            for (uint32_t x = texels.min_x; x < texels.max_x; ++x)
            {
                m_splat.set_pixel(x, y, splat[static_cast<std::size_t>(y - texels.min_y) * width + (x - texels.min_x)]);
            }
        }
        m_has_holes = any_hole(m_splat);
        edit.texels = texels;
    }
    note_edit(edit);
    return true;
}

void runtime::terrain_component::note_edit(const assets::terrain_edit& edit)
{
    if (!edit.changed())
    {
        return;
    }
    assets::terrain_rect samples = edit.samples;
    if (!edit.samples.empty())
    {
        m_heights_modified = true;
        m_pending_samples.merge(edit.samples);
    }
    if (!edit.texels.empty())
    {
        m_splat_modified = true;
        m_pending_texels.merge(edit.texels);
        if (m_heights->valid())
        {
            samples.merge(assets::terrain_samples_of_texels(
                edit.texels, m_heights->resolution, m_splat.get_width(), m_splat.get_height()));
        }
    }
    m_edit_revision = next_revision();
    m_edits.push_back(logged_edit{m_edit_revision, samples});
    if (m_edits.size() > max_logged_edits)
    {
        m_edits_after = m_edits.front().revision;
        m_edits.erase(m_edits.begin());
    }
}

std::optional<assets::terrain_rect> runtime::terrain_component::edited_since(uint64_t revision) const
{
    if (revision < m_edits_after)
    {
        return std::nullopt;
    }
    assets::terrain_rect samples{};
    for (const logged_edit& edit : m_edits)
    {
        if (edit.revision > revision)
        {
            samples.merge(edit.samples);
        }
    }
    return samples;
}

bool runtime::terrain_component::save(const engine_services* services, std::string* error)
{
    const auto fail = [error](const std::string& reason)
    {
        LOG_WRN("runtime::terrain_component::save: %s", reason.c_str());
        if (error != nullptr)
        {
            *error = reason;
        }
        return false;
    };
    std::string path;
    std::string reason;
    if (m_heights_modified)
    {
        if (!path_of(m_heightmap_reference, services, path, reason))
        {
            return fail("the heightmap has no file to be written to: " + reason);
        }
        // A tile's heightmap is written in the form it was read in, its apron a ring around it.
        const std::vector<std::byte> bytes =
            assets::encode_heightmap(m_heights->has_apron() ? assets::pad_heightmap(*m_heights) : *m_heights, path);
        if (bytes.empty() ||
            !core::default_vfs().write_file(core::os::utf8_path(path), bytes.data(), bytes.size(), &reason))
        {
            return fail("the heightmap could not be written to '" + path + "': " + reason);
        }
        m_heights_modified = false;
    }
    if (m_splat_modified)
    {
        if (!path_of(m_splat_reference, services, path, reason))
        {
            return fail("the splat map has no file to be written to: " + reason);
        }
        const std::vector<std::uint8_t> bytes = assets::encode_png_rgba8(
            reinterpret_cast<const std::uint8_t*>(m_splat.get_pixels()), m_splat.get_width(), m_splat.get_height());
        if (bytes.empty() ||
            !core::default_vfs().write_file(core::os::utf8_path(path), bytes.data(), bytes.size(), &reason))
        {
            return fail("the splat map could not be written to '" + path + "': " + reason);
        }
        m_splat_modified = false;
    }
    return true;
}

bool runtime::terrain_component::set_layer_albedo(uint32_t layer,
                                                  const std::string& path,
                                                  rendering_engine::asset_cache* cache)
{
    if (layer >= rendering_engine::terrain_layer_count)
    {
        LOG_WRN("runtime::terrain_component: a terrain has %u layers, so it has no layer %u",
                rendering_engine::terrain_layer_count,
                layer);
        return false;
    }
    if (path.empty())
    {
        m_layer_textures[layer] = nullptr;
        m_layer_paths[layer].clear();
        m_layer_textures_dirty = true;
        return true;
    }
    if (cache == nullptr)
    {
        LOG_WRN(
            "runtime::terrain_component: no asset cache to load the albedo '%s' of layer %u with", path.c_str(), layer);
        return false;
    }
    try
    {
        m_layer_textures[layer] = cache->load_texture(core::os::utf8_path(path), assets::color_space::srgb);
        m_layer_paths[layer] = path;
        m_layer_textures_dirty = true;
        return true;
    }
    catch (const std::exception& error)
    {
        LOG_WRN("runtime::terrain_component: the albedo '%s' of layer %u could not be loaded (%s)",
                path.c_str(),
                layer,
                error.what());
        return false;
    }
}

bool runtime::terrain_component::set_virtual_albedo(const std::string& path, rendering_engine::asset_cache* cache)
{
    if (path.empty())
    {
        m_virtual_albedo = nullptr;
        m_virtual_albedo_path.clear();
        m_virtual_albedo_dirty = true;
        return true;
    }
    if (cache == nullptr)
    {
        LOG_WRN("runtime::terrain_component: no asset cache to load the virtual albedo '%s' with", path.c_str());
        return false;
    }
    std::shared_ptr<rendering_engine::virtual_texture> texture =
        cache->load_virtual_texture(core::os::utf8_path(path), assets::color_space::srgb);
    if (texture == nullptr)
    {
        LOG_WRN("runtime::terrain_component: the virtual albedo '%s' could not be loaded", path.c_str());
        return false;
    }
    m_virtual_albedo = std::move(texture);
    m_virtual_albedo_path = path;
    m_virtual_albedo_dirty = true;
    return true;
}

bool runtime::terrain_component::refresh_composed_albedo(const engine_services& services)
{
    if (m_virtual_albedo != nullptr || virtual_texels_per_metre <= 0.0f || services.assets == nullptr)
    {
        const bool had = m_composed_albedo != nullptr;
        m_composed_albedo = nullptr;
        m_composed = false;
        return had;
    }
    const core::math::vec2 origin = source_offset * (source_size > 0.0f ? source_size : size);
    const composed_inputs inputs{m_maps_revision, m_layer_paths, m_layers, size, virtual_texels_per_metre, origin};
    if (m_composed && m_composed_from == inputs)
    {
        return false;
    }
    m_composed_from = inputs;
    m_composed = true;
    const bool had = m_composed_albedo != nullptr;
    m_composed_albedo = nullptr;

    rendering_engine::asset_cache& cache = *services.assets;
    const std::optional<assets::virtual_texture_layout> layout = rendering_engine::terrain_virtual_layout(
        size, virtual_texels_per_metre, assets::default_virtual_page_size, assets::default_virtual_page_border);
    if (!layout.has_value())
    {
        LOG_WRN("runtime::terrain_component: %.0f texels per metre across %.0f m is no virtual albedo it can make",
                static_cast<double>(virtual_texels_per_metre),
                static_cast<double>(size));
        return had;
    }
    std::array<assets::image, rendering_engine::terrain_layer_count> layers;
    for (uint32_t layer = 0; layer < rendering_engine::terrain_layer_count; ++layer)
    {
        if (!m_layer_paths[layer].empty())
        {
            std::optional<assets::image> image = cache.decode_image(core::os::utf8_path(m_layer_paths[layer]));
            if (image.has_value())
            {
                layers[layer] = std::move(*image);
            }
        }
    }
    std::shared_ptr<const rendering_engine::terrain_composite_source> source =
        rendering_engine::make_terrain_composite_source(m_splat, layers, m_layers.colors, m_layers.scale, size, origin);
    const assets::virtual_texture_layout shape = *layout;
    m_composed_albedo = cache.virtual_textures().create(
        shape,
        [source, shape](const assets::virtual_page& page, std::span<std::byte> out)
        { return rendering_engine::composite_terrain_page(*source, shape, page, out); },
        "terrain layers");
    return true;
}

const std::string& runtime::terrain_component::layer_albedo_path(uint32_t layer) const noexcept
{
    return m_layer_paths[std::min(layer, rendering_engine::terrain_layer_count - 1u)];
}

void runtime::terrain_component::set_apron(bool apron)
{
    if (apron == m_apron)
    {
        return;
    }
    m_apron = apron;
    if (m_heights == nullptr || !m_heights->valid())
    {
        return;
    }
    std::optional<assets::heightmap> changed;
    if (apron && !m_heights->has_apron())
    {
        changed = assets::unpad_heightmap(*m_heights);
    }
    else if (!apron && m_heights->has_apron())
    {
        changed = assets::pad_heightmap(*m_heights);
    }
    if (changed.has_value())
    {
        m_heights = std::make_shared<assets::heightmap>(std::move(*changed));
        m_heights_dirty = true;
        m_maps_revision = next_revision();
    }
}

assets::terrain_heightfield runtime::terrain_component::heightfield() const noexcept
{
    return assets::terrain_heightfield{m_heights.get(), size, height_scale, joined_edges};
}

bool runtime::terrain_component::is_hole(float x, float y) const noexcept
{
    const uint32_t width = m_splat.get_width();
    const uint32_t height = m_splat.get_height();
    if (!m_has_holes || width == 0 || height == 0 || !(size > 0.0f))
    {
        return false;
    }
    const core::math::vec2 uv = heightfield().uv(x, y);
    const auto column = static_cast<uint32_t>(std::clamp(uv.x * static_cast<float>(width), 0.0f, width - 1.0f));
    const auto row = static_cast<uint32_t>(std::clamp(uv.y * static_cast<float>(height), 0.0f, height - 1.0f));
    return assets::is_terrain_hole(m_splat.get_pixel(column, row));
}

std::optional<float> runtime::terrain_component::height_at(const node& owner, float x, float y) const
{
    const assets::terrain_heightfield field = heightfield();
    if (!field.valid())
    {
        return std::nullopt;
    }
    const core::math::mat4 world = owner.world_matrix();
    const core::math::vec3 local = transform_point(core::math::inverse(world), core::math::vec3{x, y, 0.0f});
    if (!field.contains(local.x, local.y) || is_hole(local.x, local.y))
    {
        return std::nullopt;
    }
    return transform_point(world, core::math::vec3{local.x, local.y, field.height(local.x, local.y)}).z;
}

core::math::vec3 runtime::terrain_component::normal_at(const node& owner, float x, float y) const
{
    const core::math::mat4 world = owner.world_matrix();
    const core::math::vec3 local = transform_point(core::math::inverse(world), core::math::vec3{x, y, 0.0f});
    const core::math::vec3 normal = heightfield().normal(local.x, local.y);
    const core::math::vec4 turned =
        core::math::transpose(core::math::inverse(world)) * core::math::vec4{normal.x, normal.y, normal.z, 0.0f};
    return math::normalize(core::math::vec3{turned.x, turned.y, turned.z});
}

void runtime::terrain_component::prepare(const engine_services& services)
{
    if (m_material == nullptr)
    {
        if (m_material_failed)
        {
            return;
        }
        rendering_engine::material_library& library = services.renderer->materials();
        if (rendering_engine::terrain_material_template(library) == nullptr)
        {
            m_material_failed = true;
            return;
        }
        m_material = library.create_material(names::template_name);
        if (m_material == nullptr)
        {
            m_material_failed = true;
            return;
        }
        m_renderer.set_material(m_material.get());
        m_splat_dirty = true;
        m_layer_textures_dirty = true;
        m_virtual_albedo_dirty = true;
        m_applied_layers.reset();
        m_applied_texture_space = {};
    }

    if (m_splat_dirty)
    {
        m_splat_dirty = false;
        m_splat_texture.reset();
        const assets::color* pixels = m_splat.get_pixels();
        if (pixels != nullptr)
        {
            rendering_engine::gpu::device& device = *services.gpu;
            rendering_engine::gpu::texture_descriptor descriptor{};
            descriptor.format = rendering_engine::gpu::texture_format::rgba8_unorm;
            descriptor.width = m_splat.get_width();
            descriptor.height = m_splat.get_height();
            // One level, sampled with the edges clamped: a hole stays as
            // sharp at a distance as near by, as the queries see it.
            descriptor.address_u = rendering_engine::gpu::address_mode::clamp_edge;
            descriptor.address_v = rendering_engine::gpu::address_mode::clamp_edge;
            auto texture = std::make_shared<rendering_engine::texture_asset>(device);
            texture->texture = device.create_texture(descriptor);
            texture->width = descriptor.width;
            texture->height = descriptor.height;
            device.set_debug_name(texture->texture, "terrain splat map");
            device.write_texture(
                texture->texture, pixels, static_cast<std::size_t>(descriptor.width) * descriptor.height * 4u);
            m_splat_texture = std::move(texture);
            (void)m_material->set_texture(names::splat_map, m_splat_texture);
        }
        else
        {
            (void)m_material->clear_texture(names::splat_map);
        }
        m_pending_texels = {};
        m_applied_holes = m_has_holes;
        (void)m_material->set_keyword(rendering_engine::keyword_define(rendering_engine::material_keyword::alpha_test),
                                      m_has_holes);
    }
    else if (!m_pending_texels.empty())
    {
        // The texels the brushes painted, row by row.
        const assets::terrain_rect texels = m_pending_texels;
        m_pending_texels = {};
        if (m_splat_texture != nullptr)
        {
            const uint32_t width = texels.max_x - texels.min_x;
            const uint32_t height = texels.max_y - texels.min_y;
            std::vector<assets::color> region;
            region.reserve(static_cast<std::size_t>(width) * height);
            const assets::color* pixels = m_splat.get_pixels();
            for (uint32_t row = texels.min_y; row < texels.max_y; ++row)
            {
                const assets::color* first =
                    pixels + static_cast<std::size_t>(row) * m_splat.get_width() + texels.min_x;
                region.insert(region.end(), first, first + width);
            }
            rendering_engine::gpu::texture_write_region target{};
            target.x = texels.min_x;
            target.y = texels.min_y;
            target.width = width;
            target.height = height;
            (void)services.gpu->write_texture_region(
                m_splat_texture->texture, target, region.data(), region.size() * sizeof(assets::color));
        }
        if (m_applied_holes != m_has_holes)
        {
            m_applied_holes = m_has_holes;
            (void)m_material->set_keyword(
                rendering_engine::keyword_define(rendering_engine::material_keyword::alpha_test), m_has_holes);
        }
    }

    if (m_layer_textures_dirty || m_virtual_albedo_dirty)
    {
        m_layer_textures_dirty = false;
        m_virtual_albedo_dirty = true;
        for (uint32_t layer = 0; layer < rendering_engine::terrain_layer_count; ++layer)
        {
            if (m_layer_textures[layer] != nullptr)
            {
                (void)m_material->set_texture(names::layer_albedo[layer], m_layer_textures[layer]);
            }
            else
            {
                (void)m_material->clear_texture(names::layer_albedo[layer]);
            }
        }
    }

    if (refresh_composed_albedo(services))
    {
        m_virtual_albedo_dirty = true;
    }

    if (m_virtual_albedo_dirty)
    {
        // Bound over the first two layers' slots, after the layers, which
        // the loop above rebinds whenever this changes.
        m_virtual_albedo_dirty = false;
        const std::shared_ptr<rendering_engine::virtual_texture>& albedo =
            m_virtual_albedo != nullptr ? m_virtual_albedo : m_composed_albedo;
        const bool bound = albedo != nullptr && albedo->bind(*m_material,
                                                             names::virtual_albedo_table,
                                                             names::virtual_albedo_atlas,
                                                             names::virtual_albedo_layout,
                                                             names::virtual_albedo_pages);
        (void)m_material->set_keyword(names::virtual_albedo_keyword, bound);
    }

    if (!m_applied_layers.has_value() || *m_applied_layers != m_layers || m_applied_size != size)
    {
        for (uint32_t layer = 0; layer < rendering_engine::terrain_layer_count; ++layer)
        {
            (void)m_material->set_vector(names::layer_color[layer], m_layers.colors[layer]);
        }
        (void)m_material->set_vector(names::layer_scale, m_layers.scale);
        (void)m_material->set_vector(names::layer_roughness, m_layers.roughness);
        m_applied_layers = m_layers;
    }

    // The whole terrain's side and where this one lies in its texture space,
    // so the layers tile across a tile as across the terrain it was cut from.
    // A composed albedo covers this terrain alone, with the layers already
    // placed in the whole one's space, so it is sampled in its own.
    const bool own_space = m_virtual_albedo == nullptr && m_composed_albedo != nullptr;
    const float whole = source_size > 0.0f && !own_space ? source_size : size;
    const core::math::vec4 texture_space =
        own_space ? core::math::vec4{size, 0.0f, 0.0f, 1.0f}
                  : core::math::vec4{whole, source_offset.x, source_offset.y, whole > 0.0f ? size / whole : 1.0f};
    if (texture_space != m_applied_texture_space)
    {
        m_applied_texture_space = texture_space;
        (void)m_material->set_vector(names::terrain, texture_space);
    }

    if (m_heights_dirty || m_applied_size != size || m_applied_height_scale != height_scale ||
        m_applied_joined_edges != joined_edges)
    {
        m_heights_dirty = false;
        m_applied_size = size;
        m_applied_height_scale = height_scale;
        m_applied_joined_edges = joined_edges;
        m_pending_samples = {};
        m_renderer.set_heightfield(heightfield());
    }
    else if (!m_pending_samples.empty())
    {
        m_renderer.invalidate(m_pending_samples);
        m_pending_samples = {};
    }
}

void runtime::terrain_component::extract(const node& owner)
{
    if (m_world == nullptr)
    {
        return;
    }
    const engine_services* services = services_of(owner);
    if (services == nullptr || services->gpu == nullptr || services->renderer == nullptr)
    {
        return;
    }
    prepare(*services);
    if (m_material == nullptr)
    {
        return;
    }
    const core::math::mat4 world = render_matrix(owner, *m_world);
    rendering_engine::terrain_draw_settings settings{};
    settings.lod_distance = lod_distance;
    settings.casts_shadow = casts_shadow;
    m_renderer.update(*m_world, *services->gpu, world, viewer_of(*m_world, world), settings);
}
