// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/asset_cache.hpp>

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

#include <assets/asset_database.hpp>
#include <assets/bvh.hpp>
#include <assets/cluster_hierarchy.hpp>
#include <assets/color.hpp>
#include <assets/cooked_model.hpp>
#include <assets/derived_data_cache.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/image.hpp>
#include <assets/lightmap_uv.hpp>
#include <assets/mesh_distance_field.hpp>
#include <assets/mesh_optimize.hpp>
#include <assets/model_animation.hpp>
#include <assets/texture_decode.hpp>
#include <assets/virtual_texture.hpp>
#include <core/job_pool.hpp>
#include <core/log.hpp>
#include <core/os/directory_watcher.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <core/vfs/async_io.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/lighting/path_tracing_scene.hpp>
#include <rendering_engine/resources/cluster_streaming.hpp>
#include <rendering_engine/resources/gltf_model.hpp>
#include <rendering_engine/resources/texture_formats.hpp>
#include <rendering_engine/resources/texture_upload.hpp>

namespace rendering_engine
{
    namespace
    {
        // The stable identity of the file @p path names: resolved through the
        // VFS, made canonical and case-folded where the filesystem ignores
        // case, so "a/./b.png", "a/b.png" and a mount-relative spelling of
        // the same file collapse to one entry.
        std::string path_key(const std::filesystem::path& path)
        {
            return core::default_vfs().canonical_key(path);
        }

        // Milliseconds on the monotonic clock, for the hot-reload poll cadence.
        uint64_t steady_ms()
        {
            return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                             std::chrono::steady_clock::now().time_since_epoch())
                                             .count());
        }

        // The colour-space suffix of a texture key. An sRGB and a linear
        // upload of one file are different GPU resources (the sampler
        // decodes one and not the other), so they must not alias.
        const char* color_space_key(assets::color_space space)
        {
            return space == assets::color_space::srgb ? "srgb" : "linear";
        }

        std::string texture_key(const std::string& identity, assets::color_space space)
        {
            return identity + '|' + color_space_key(space);
        }

        // Erase every entry in @p map whose asset has been freed, returning the
        // number removed. Shared by all three asset maps. Caller holds the
        // exclusive lock.
        template<typename Map>
        std::size_t sweep_expired(Map& map)
        {
            std::size_t removed = 0;
            for (auto it = map.begin(); it != map.end();)
            {
                if (it->second.expired())
                {
                    it = map.erase(it);
                    ++removed;
                }
                else
                {
                    ++it;
                }
            }
            return removed;
        }

        // Count entries in @p map whose asset is still referenced. Caller
        // holds at least the shared lock.
        template<typename Map>
        std::size_t count_live(const Map& map)
        {
            std::size_t live = 0;
            for (const auto& entry : map)
            {
                if (!entry.second.expired())
                {
                    ++live;
                }
            }
            return live;
        }

        // The live asset under @p key in @p map, or null. Caller holds at
        // least the shared lock.
        template<typename T>
        std::shared_ptr<T> find_live(const std::unordered_map<std::string, std::weak_ptr<T>>& map,
                                     const std::string& key)
        {
            if (auto it = map.find(key); it != map.end())
            {
                return it->second.lock();
            }
            return nullptr;
        }

        const char* yes_no(bool value)
        {
            return value ? "yes" : "no";
        }
    } // namespace

    namespace
    {
        // The cooked file @p database maps @p path to, or nullopt.
        std::optional<std::filesystem::path> cooked_file_in(const assets::asset_database* database,
                                                            const std::filesystem::path& path)
        {
            if (database == nullptr || path.is_absolute())
            {
                return std::nullopt;
            }
            const std::optional<std::string> cooked =
                database->cooked_path_of(core::os::generic_path_to_utf8(path.lexically_normal()));
            if (!cooked.has_value())
            {
                return std::nullopt;
            }
            return core::os::utf8_path(*cooked);
        }

        // The base level of the texture file @p path (or of its cooked file
        // in @p database) as RGBA8 pixels, for a cooked model's images.
        std::optional<assets::image> decode_base_level(const assets::asset_database* database, const std::string& path)
        {
            const std::filesystem::path source = core::os::utf8_path(path);
            const std::filesystem::path file = cooked_file_in(database, source).value_or(source);
            try
            {
                assets::decoded_texture decoded =
                    assets::decode_texture_file(file, assets::color_space::linear, assets::compressed_format_support{});
                if (!decoded.has_levels())
                {
                    return std::move(decoded.image);
                }
                const std::size_t bytes =
                    static_cast<std::size_t>(decoded.width) * decoded.height * sizeof(assets::color);
                if (decoded.format != assets::texel_format::rgba8 || decoded.levels.front().size() != bytes)
                {
                    return std::nullopt;
                }
                auto texels =
                    std::make_unique<assets::color[]>(static_cast<std::size_t>(decoded.width) * decoded.height);
                std::memcpy(texels.get(), decoded.levels.front().data(), bytes);
                return assets::image{decoded.width, decoded.height, texels.release()};
            }
            catch (const std::exception&)
            {
                return std::nullopt; // the decoder logged why
            }
        }

        // The lightmap settings of the model @p path's meta in @p database,
        // read on the main thread when its load is queued (the database is
        // the main thread's), or none for a model without a meta or with
        // unusable settings, which are warned about.
        std::optional<assets::model_lightmap_settings> lightmap_settings_of(const assets::asset_database* database,
                                                                            const std::filesystem::path& path)
        {
            if (database == nullptr || path.is_absolute())
            {
                return std::nullopt;
            }
            const assets::asset_record* record =
                database->find(core::os::generic_path_to_utf8(path.lexically_normal()));
            if (record == nullptr || record->importer != "model")
            {
                return std::nullopt;
            }
            std::string error;
            std::optional<assets::model_lightmap_settings> settings =
                assets::read_model_lightmap_settings(record->settings, error);
            if (!settings.has_value())
            {
                LOG_WRN("asset_cache: %s: %s; imported without lightmap UVs",
                        core::os::path_to_utf8(path).c_str(),
                        error.c_str());
            }
            return settings;
        }

        // The animation settings of the model @p path's meta in @p database
        // (the events its animations fire), read on the main thread when its
        // load is queued, or none for a model without a meta or with unusable
        // settings, which are warned about. A cooked model carries its own.
        std::optional<assets::model_animation_settings> animation_settings_of(const assets::asset_database* database,
                                                                              const std::filesystem::path& path)
        {
            if (database == nullptr || path.is_absolute())
            {
                return std::nullopt;
            }
            const assets::asset_record* record =
                database->find(core::os::generic_path_to_utf8(path.lexically_normal()));
            if (record == nullptr || record->importer != "model")
            {
                return std::nullopt;
            }
            std::string error;
            std::optional<assets::model_animation_settings> settings =
                assets::read_model_animation_settings(record->settings, error);
            if (!settings.has_value())
            {
                LOG_WRN("asset_cache: %s: %s; its animations fire no events and it has no humanoid rig",
                        core::os::path_to_utf8(path).c_str(),
                        error.c_str());
            }
            return settings;
        }

        // The glTF at @p path imported as it is, given lightmap UVs as the
        // cook would when @p lightmap asks for them, so a lightmap baked from
        // loose content fits the cooked build: every primitive or, when one
        // cannot be unwrapped, none, as the cook refuses the whole model.
        // Its primitives get their clusters as the cook gives them, so loose
        // content is culled cluster by cluster as a cooked build is.
        assets::gltf_document import_loose_model(const std::filesystem::path& path,
                                                 const std::optional<assets::model_lightmap_settings>& lightmap,
                                                 const std::optional<assets::model_animation_settings>& animation,
                                                 assets::gltf_import_options options)
        {
            options.lightmap_uvs = lightmap.has_value() && lightmap->enabled;
            assets::gltf_document document = assets::import_gltf(path, options);
            if (animation.has_value())
            {
                for (const std::string& clip : assets::apply_animation_events(document, *animation))
                {
                    LOG_WRN("asset_cache: '%s' has no animation named '%s'; its events are dropped",
                            core::os::path_to_utf8(path).c_str(),
                            clip.c_str());
                }
                for (const std::string& node : assets::apply_humanoid_rig(document, *animation))
                {
                    LOG_WRN("asset_cache: '%s' has no node named '%s'; its humanoid bone is left out",
                            core::os::path_to_utf8(path).c_str(),
                            node.c_str());
                }
                for (const std::string& node : assets::apply_face_rig(document, *animation))
                {
                    LOG_WRN("asset_cache: '%s' has no node named '%s'; its face joint is left out",
                            core::os::path_to_utf8(path).c_str(),
                            node.c_str());
                }
            }
            if (options.lightmap_uvs)
            {
                std::string error;
                if (!assets::complete_lightmap_uvs(document.primitives, lightmap->unwrap, error).has_value())
                {
                    LOG_WRN("asset_cache: %s; '%s' is drawn without lightmap UVs",
                            error.c_str(),
                            core::os::path_to_utf8(path).c_str());
                    for (assets::gltf_primitive& primitive : document.primitives)
                    {
                        primitive.geometry.lightmap_uvs.clear();
                    }
                }
            }
            for (assets::gltf_primitive& primitive : document.primitives)
            {
                assets::build_clusters(primitive.geometry);
                assets::build_cluster_hierarchy(primitive.geometry);
            }
            return document;
        }

        // The loose model @p path of the content root @p database scans, imported through @p cache: taken from it
        // when it holds the import of the same glTF, files, meta settings and options, in the cooked model format,
        // else imported and stored there. A model outside the content root is imported as it is.
        assets::gltf_document
        import_loose_model_cached(const std::filesystem::path& path,
                                  const assets::asset_database* database,
                                  assets::derived_data_cache* cache,
                                  const std::optional<assets::model_lightmap_settings>& lightmap,
                                  const std::optional<assets::model_animation_settings>& animation,
                                  const assets::gltf_import_options& options)
        {
            if (cache == nullptr || database == nullptr || path.is_absolute())
            {
                return import_loose_model(path, lightmap, animation, options);
            }
            const std::string relative = core::os::generic_path_to_utf8(path.lexically_normal());
            const assets::asset_record* record = database->find(relative);
            assets::derived_data_key key{"loose_model", 2};
            key.add("cooked_model_version", std::to_string(assets::cooked_model_version));
            key.add("path", relative);
            key.add("settings", record != nullptr ? record->settings.dump() : std::string{});
            key.add("options",
                    std::to_string(static_cast<int>(options.base_color_space)) + " " +
                        std::to_string(options.generate_missing_tangents ? 1 : 0) + " " +
                        std::to_string(options.lightmap_uvs ? 1 : 0));
            assets::add_gltf_files(key, core::default_vfs().resolve(path));
            const std::string id = key.finish();
            if (std::optional<std::vector<std::byte>> hit = cache->get(id))
            {
                try
                {
                    return assets::read_cooked_model(
                        std::string_view{reinterpret_cast<const char*>(hit->data()), hit->size()},
                        path,
                        [database](const std::string& image) { return decode_base_level(database, image); });
                }
                catch (const std::exception& error)
                {
                    LOG_WRN("asset_cache: the cached import of %s does not read (%s); imported again",
                            relative.c_str(),
                            error.what());
                }
            }
            assets::gltf_document document = import_loose_model(path, lightmap, animation, options);
            cache->put(id, assets::write_cooked_model(document, database->root()));
            return document;
        }

        // The document for the model @p path: read from @p cooked, the cooked
        // model the database maps it to, or imported from the glTF when there
        // is none. A cooked model was imported with the cook's options, so
        // @p options applies to a glTF import only.
        assets::gltf_document import_model(const std::filesystem::path& path,
                                           const std::optional<std::filesystem::path>& cooked,
                                           const assets::asset_database* database,
                                           assets::derived_data_cache* cache,
                                           const std::optional<assets::model_lightmap_settings>& lightmap,
                                           const std::optional<assets::model_animation_settings>& animation,
                                           const assets::gltf_import_options& options)
        {
            if (!cooked.has_value())
            {
                return import_loose_model_cached(path, database, cache, lightmap, animation, options);
            }
            // A model with cluster pages is read without its page section,
            // which the cluster page streamer reads a page at a time.
            const core::vfs& files = core::default_vfs();
            std::optional<std::uint64_t> section;
            if (const std::optional<std::uint64_t> size = files.file_size(*cooked);
                size.has_value() && *size >= assets::cooked_model_trailer_size)
            {
                std::vector<std::byte> trailer;
                if (files.read_file_range(
                        *cooked, *size - assets::cooked_model_trailer_size, assets::cooked_model_trailer_size, trailer))
                {
                    section = assets::cooked_model_page_section(trailer);
                }
            }
            std::vector<std::byte> bytes;
            std::string error;
            const bool read = section.has_value() ? files.read_file_range(*cooked, 0, *section, bytes, &error)
                                                  : files.read_file(*cooked, bytes, &error);
            if (!read)
            {
                const std::string label = core::os::path_to_utf8(*cooked);
                LOG_ERR("asset_cache: could not read the cooked model %s: %s", label.c_str(), error.c_str());
                throw std::runtime_error{"could not read the cooked model " + label};
            }
            assets::gltf_document document = assets::read_cooked_model(
                std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()},
                path,
                [database](const std::string& image) { return decode_base_level(database, image); });
            for (assets::gltf_primitive& primitive : document.primitives)
            {
                assets::cluster_paging& paging = primitive.geometry.cluster_pages;
                if (paging.empty() || !section.has_value())
                {
                    continue;
                }
                paging.file = *cooked;
                paging.section = *section;
                // The root pages come with the model, so a streamed mesh
                // draws its coarsest surface from its first frame.
                for (assets::cluster_page& page : paging.pages)
                {
                    if (page.dependencies.empty() &&
                        !files.read_file_range(*cooked, *section + page.offset, page.size, page.bytes))
                    {
                        page.bytes.clear();
                    }
                }
            }
            return document;
        }
    } // namespace

    asset_cache::asset_cache() : m_clusters{std::make_unique<cluster_streaming>()} {}

    asset_cache::~asset_cache()
    {
        // A worker may still be running a job (which reaches back into this
        // cache to flag it done); let it finish before the members go, as
        // quit() would have.
        wait_pending();
    }

    void asset_cache::init(gpu::device& device, renderer& renderer)
    {
        LOG_INF("Init Asset Cache");
        m_device = &device;
        m_renderer = &renderer;
        m_mesh_arena = std::make_shared<mesh_arena>(device);
        m_streamer.init(device, m_io, m_streaming_settings);
        m_clusters->init(device,
                         m_io,
                         m_streaming_settings.clusters,
                         std::uint64_t{m_streaming_settings.cluster_budget_mb} << 20u,
                         m_streaming_settings.max_pending_reads);
        m_virtual_textures.init(device, m_io, m_virtual_texturing_settings);
    }

    std::optional<assets::image> asset_cache::decode_image(const std::filesystem::path& path) const
    {
        return decode_base_level(m_database, core::os::generic_path_to_utf8(path.lexically_normal()));
    }

    void asset_cache::set_virtual_texturing(const virtual_texturing_settings& settings)
    {
        m_virtual_texturing_settings = settings;
    }

    std::shared_ptr<virtual_texture> asset_cache::load_virtual_texture(const std::filesystem::path& path,
                                                                       assets::color_space space)
    {
        if (!m_virtual_textures.enabled())
        {
            return nullptr;
        }
        const std::string label = core::os::path_to_utf8(path);
        const std::filesystem::path file = readable_file(path);
        if (file.extension() == ".vtex")
        {
            return m_virtual_textures.open_file(file, label);
        }
        std::uint32_t page_size = assets::default_virtual_page_size;
        std::uint32_t border = assets::default_virtual_page_border;
        if (m_database != nullptr)
        {
            if (const assets::asset_record* record =
                    m_database->find(core::os::generic_path_to_utf8(path.lexically_normal())))
            {
                page_size = record->settings.value("page_size", page_size);
                border = record->settings.value("page_border", border);
            }
        }
        const std::optional<assets::image> image = decode_image(path);
        if (!image.has_value())
        {
            LOG_ERR("virtual texture '%s' could not be decoded", label.c_str());
            return nullptr;
        }
        return m_virtual_textures.create_from_image(*image, space, page_size, border, label);
    }

    void asset_cache::set_streaming(const streaming_settings& settings)
    {
        m_streaming_settings = settings;
    }

    void asset_cache::update_streaming(std::span<const texture_demand> demands)
    {
        m_streamer.update(demands);
    }

    void asset_cache::update_cluster_streaming(const render_world& world, float viewport_height, float lod_error_pixels)
    {
        collect_cluster_page_demand(world, viewport_height, lod_error_pixels, *m_clusters);
        m_clusters->update();
    }

    const streaming_stats& asset_cache::streaming() const noexcept
    {
        streaming_stats& stats = m_streaming_stats;
        stats = m_streamer.stats();
        const cluster_streaming_stats& clusters = m_clusters->stats();
        stats.cluster_meshes = m_clusters->mesh_count();
        stats.cluster_resident_bytes = clusters.residency.resident_bytes;
        stats.cluster_budget_bytes = clusters.residency.budget_bytes;
        stats.cluster_resident_pages = clusters.residency.resident_pages;
        stats.cluster_loading_pages = clusters.residency.loading_pages;
        stats.cluster_missing_pages = clusters.residency.missing_pages;
        stats.cluster_uploaded_pages = clusters.uploaded_pages;
        stats.cluster_released_pages = clusters.released_pages;
        return stats;
    }

    void asset_cache::quit()
    {
        LOG_INF("Quit Asset Cache");

        disable_hot_reload();
        m_streamer.quit();
        m_clusters->quit();
        m_virtual_textures.quit();

        // Jobs still running finish on their workers (they never touch the
        // device), then are dropped unresolved: a loading texture keeps the
        // placeholder handle, which is released right after, and a glTF
        // load is marked failed.
        wait_pending();
        std::vector<std::shared_ptr<pending_job>> abandoned;
        {
            std::lock_guard<std::mutex> lock{m_pending_mutex};
            abandoned.swap(m_pending);
        }
        for (const auto& job : abandoned)
        {
            job->abandon();
            job->release_closures();
        }
        m_reloading.clear();
        m_compressed_support.reset();
        m_placeholder.reset();
        // Meshes still held elsewhere keep the arena (and its buffers) alive
        // until the last of them is released.
        m_mesh_arena.reset();

        {
            std::unique_lock lock{m_mutex};
            m_textures.clear();
            m_fonts.clear();
            m_meshes.clear();
        }
        m_fallback_fonts.clear();
        m_renderer = nullptr;
        m_device = nullptr;
    }

    void asset_cache::set_jobs(core::job_pool* jobs)
    {
        m_jobs = jobs;
        m_virtual_textures.set_jobs(jobs);
    }

    void asset_cache::set_io(core::async_io* io)
    {
        m_io = io;
    }

    gpu::device& asset_cache::device()
    {
        if (m_device == nullptr)
        {
            // An asset created with no device installed — before init or
            // after quit — is a lifetime bug. It must fail loudly in every
            // configuration rather than become a null dereference.
            LOG_FTL("asset_cache used with no gpu device installed (before init or after quit)");
            throw std::logic_error{"asset_cache used with no gpu device installed"};
        }
        return *m_device;
    }

    const assets::compressed_format_support& asset_cache::compressed_support()
    {
        if (!m_compressed_support.has_value())
        {
            m_compressed_support = query_compressed_support(device());
            LOG_INF("asset_cache: block-compressed formats the device samples: BC1 %s, BC3 %s, BC4 %s, BC5 %s, "
                    "BC7 %s, ASTC 4x4 %s",
                    yes_no(m_compressed_support->bc1),
                    yes_no(m_compressed_support->bc3),
                    yes_no(m_compressed_support->bc4),
                    yes_no(m_compressed_support->bc5),
                    yes_no(m_compressed_support->bc7),
                    yes_no(m_compressed_support->astc_4x4));
        }
        return *m_compressed_support;
    }

    std::shared_ptr<texture_asset> asset_cache::load_texture(const std::filesystem::path& path,
                                                             assets::color_space space)
    {
        const std::string key = texture_key(path_key(path), space);
        {
            std::shared_lock lock{m_mutex};
            if (auto existing = find_live(m_textures, key))
            {
                return existing;
            }
        }

        // Miss: a cooked texture streams; anything else is decoded (throws on
        // failure) and uploaded once. Only a KTX2 file needs to know what
        // the device samples.
        const std::filesystem::path file = readable_file(path);
        if (std::shared_ptr<texture_asset> streamed = load_streamed(file, path, space))
        {
            std::unique_lock lock{m_mutex};
            m_textures[key] = streamed;
            return streamed;
        }
        const assets::decoded_texture decoded = assets::decode_texture_file(
            file, space, assets::is_ktx2_path(file) ? compressed_support() : assets::compressed_format_support{});
        const std::string label = core::os::path_to_utf8(path);
        const uploaded_texture uploaded = upload_decoded(device(), decoded, space, label);
        if (!uploaded.texture.valid())
        {
            throw std::runtime_error{"Could not upload texture (" + label + ")"};
        }
        auto asset = make_asset(device(), uploaded);
        std::unique_lock lock{m_mutex};
        m_textures[key] = asset;
        return asset;
    }

    std::shared_ptr<texture_asset> asset_cache::load_streamed(const std::filesystem::path& file,
                                                              const std::filesystem::path& path,
                                                              assets::color_space space)
    {
        if (!m_streamer.enabled() || !assets::is_ktx2_path(file))
        {
            return nullptr;
        }
        return m_streamer.try_load(file, space, core::os::path_to_utf8(path));
    }

    std::shared_ptr<texture_asset> asset_cache::placeholder_texture()
    {
        if (m_placeholder == nullptr)
        {
            // 1x1 mid grey: samples as 0.5 in every channel whatever the
            // colour space of the asset standing in on it, which keeps a
            // still-loading albedo or data map from flashing black or white.
            const assets::image pixel{1, 1, assets::color{128, 128, 128, 255}};
            m_placeholder = make_asset(device(), upload_image(device(), pixel, assets::color_space::linear));
        }
        return m_placeholder;
    }

    asset_cache::pending_job::~pending_job()
    {
        assert(((complete == nullptr && abandon == nullptr) || std::this_thread::get_id() == owner) &&
               "asset_cache: a pending job still holding its asset died off the thread that queued it");
    }

    void asset_cache::pending_job::release_closures()
    {
        complete = nullptr;
        abandon = nullptr;
    }

    void asset_cache::submit(const std::shared_ptr<pending_job>& job)
    {
        {
            std::lock_guard<std::mutex> lock{m_pending_mutex};
            m_pending.push_back(job);
        }
        if (m_jobs != nullptr)
        {
            m_jobs->dispatch([this, job] { run_pending(job); });
        }
        else
        {
            run_pending(job);
        }
    }

    void asset_cache::submit_after_read(const std::shared_ptr<pending_job>& job,
                                        const std::filesystem::path& path,
                                        std::function<void(std::vector<std::byte>, std::string)> take)
    {
        {
            std::lock_guard<std::mutex> lock{m_pending_mutex};
            m_pending.push_back(job);
        }
        m_io->read({.path = path},
                   [this, job, take = std::move(take)](core::io_ticket& ticket)
                   {
                       take(ticket.take_bytes(), ticket.error());
                       if (m_jobs != nullptr)
                       {
                           m_jobs->dispatch([this, job] { run_pending(job); });
                       }
                       else
                       {
                           run_pending(job);
                       }
                   });
    }

    void asset_cache::run_pending(const std::shared_ptr<pending_job>& job)
    {
        // The closure keeps its own results and catches its own failures.
        job->run();
        // Notify while still holding the lock: a waiter that wakes between
        // an unlocked "done = true" and this notify could see every job
        // done and return, letting the destructor tear the mutex and
        // condition variable down while this thread still touches them.
        std::lock_guard<std::mutex> lock{m_pending_mutex};
        job->done = true;
        m_pending_changed.notify_all();
    }

    void asset_cache::queue_texture_decode(const std::shared_ptr<texture_asset>& asset,
                                           const std::filesystem::path& path,
                                           assets::color_space space,
                                           bool reload)
    {
        // Everything the worker reads and writes; nothing else is shared
        // with it.
        struct decode_state
        {
            std::filesystem::path path;
            std::string label; // the path as given, for the log
            assets::color_space space{assets::color_space::srgb};
            assets::compressed_format_support support;
            assets::decoded_texture decoded;
            std::string error;
            // The file's bytes and the read's failure, when the I/O thread
            // read it.
            std::vector<std::byte> bytes;
            std::string read_error;
        };
        auto state = std::make_shared<decode_state>();
        state->path = readable_file(path);
        state->label = core::os::path_to_utf8(path);
        state->space = space;
        if (assets::is_ktx2_path(state->path))
        {
            // Queried here, on the main thread: the worker must not touch
            // the device.
            state->support = compressed_support();
        }

        auto job = std::make_shared<pending_job>();
        const bool read_first = m_io != nullptr;
        job->run = [state, read_first]
        {
            try
            {
                if (!read_first)
                {
                    state->decoded = assets::decode_texture_file(state->path, state->space, state->support);
                }
                else if (state->read_error.empty())
                {
                    state->decoded = assets::decode_texture_bytes(
                        state->bytes.data(), state->bytes.size(), state->path, state->space, state->support);
                    state->bytes = {};
                }
                else
                {
                    state->error = state->read_error;
                }
            }
            catch (const std::exception& e)
            {
                // The decoder already logged its reason; keep it for the
                // main-thread report too.
                state->error = e.what();
            }
            catch (...)
            {
                state->error = "unknown decode failure";
            }
        };

        if (reload)
        {
            // A reload holds the asset weakly: if every holder lets go while
            // the file decodes, there is nothing left to swap into.
            const texture_asset* key = asset.get();
            const std::weak_ptr<texture_asset> target = asset;
            m_reloading.insert(key);
            job->complete = [this, state, target, key]
            {
                m_reloading.erase(key);
                const std::shared_ptr<texture_asset> live = target.lock();
                if (live == nullptr)
                {
                    return;
                }
                if (!state->error.empty())
                {
                    LOG_WRN("asset_cache: hot reload of '%s' failed (%s); keeping the previous texture",
                            state->label.c_str(),
                            state->error.c_str());
                    return;
                }
                const uploaded_texture uploaded = upload_decoded(device(), state->decoded, state->space, state->label);
                if (!uploaded.texture.valid())
                {
                    return;
                }
                replace(device(), *live, uploaded);
                LOG_INF("asset_cache: hot-reloaded '%s' (%ux%u)", state->label.c_str(), live->width, live->height);
            };
            job->abandon = [this, key] { m_reloading.erase(key); };
        }
        else
        {
            job->complete = [this, state, asset]
            {
                if (!state->error.empty())
                {
                    LOG_ERR("asset_cache: asynchronous load of '%s' failed (%s); keeping the placeholder",
                            state->label.c_str(),
                            state->error.c_str());
                    asset->state = texture_asset::load_state::failed;
                    return;
                }
                const uploaded_texture uploaded = upload_decoded(device(), state->decoded, state->space, state->label);
                if (!uploaded.texture.valid())
                {
                    asset->state = texture_asset::load_state::failed;
                    return;
                }
                replace(device(), *asset, uploaded);
                LOG_DBG("asset_cache: resolved '%s' (%ux%u)", state->label.c_str(), asset->width, asset->height);
            };
            job->abandon = [asset] { asset->state = texture_asset::load_state::failed; };
        }
        if (read_first)
        {
            submit_after_read(job,
                              state->path,
                              [state](std::vector<std::byte> bytes, std::string error)
                              {
                                  state->bytes = std::move(bytes);
                                  state->read_error =
                                      error.empty() && state->bytes.empty() ? "empty file" : std::move(error);
                              });
        }
        else
        {
            submit(job);
        }
    }

    std::shared_ptr<texture_asset> asset_cache::load_texture_async(const std::filesystem::path& path,
                                                                   assets::color_space space)
    {
        const std::string key = texture_key(path_key(path), space);
        {
            std::shared_lock lock{m_mutex};
            if (auto existing = find_live(m_textures, key))
            {
                return existing;
            }
        }

        // Miss: a cooked texture streams, loading its smallest levels now.
        if (std::shared_ptr<texture_asset> streamed = load_streamed(readable_file(path), path, space))
        {
            std::unique_lock lock{m_mutex};
            if (auto existing = find_live(m_textures, key))
            {
                return existing;
            }
            m_textures[key] = streamed;
            return streamed;
        }

        // Otherwise hand out an asset that stands in on the placeholder and
        // queue the decode. The upload happens in pump(), on the main thread.
        const std::shared_ptr<texture_asset> placeholder = placeholder_texture();
        auto asset = std::make_shared<texture_asset>(device());
        asset->texture = placeholder->texture;
        asset->format = placeholder->format;
        asset->width = placeholder->width;
        asset->height = placeholder->height;
        asset->owns_texture = false;
        asset->state = texture_asset::load_state::loading;
        {
            std::unique_lock lock{m_mutex};
            // Re-check under the exclusive lock: another caller may have
            // queued the same key between the shared-lock check above and
            // here, in which case join its load instead of queueing a
            // second decode and clobbering its index entry.
            if (auto existing = find_live(m_textures, key))
            {
                return existing;
            }
            m_textures[key] = asset;
        }

        queue_texture_decode(asset, path, space, false);
        return asset;
    }

    std::size_t asset_cache::pump()
    {
        PROFILE_SCOPE("asset pump");
        std::vector<std::shared_ptr<pending_job>> completed;
        {
            std::lock_guard<std::mutex> lock{m_pending_mutex};
            const auto first_done = std::stable_partition(
                m_pending.begin(), m_pending.end(), [](const std::shared_ptr<pending_job>& job) { return !job->done; });
            completed.assign(std::make_move_iterator(first_done), std::make_move_iterator(m_pending.end()));
            m_pending.erase(first_done, m_pending.end());
        }

        for (const auto& job : completed)
        {
            job->complete();
            job->release_closures();
        }

        if (m_watcher != nullptr)
        {
            poll_hot_reload();
        }

        if (++m_pump_count % k_sweep_interval == 0)
        {
            collect_unused();
        }
        return completed.size();
    }

    void asset_cache::enable_hot_reload(const std::filesystem::path& root)
    {
        // Absolute, so every change the watcher reports is a native path
        // whose canonical identity matches the cache key of the same file
        // loaded through the VFS.
        std::error_code error;
        std::filesystem::path watched = std::filesystem::absolute(root, error);
        if (error)
        {
            watched = root;
        }
        m_watcher = std::make_unique<core::os::directory_watcher>(watched);
        m_last_watch_ms = steady_ms();
        LOG_INF("asset_cache: hot reload watching %s (%zu files)",
                core::os::path_to_utf8(watched).c_str(),
                m_watcher->tracked_count());
    }

    void asset_cache::disable_hot_reload()
    {
        m_watcher.reset();
    }

    bool asset_cache::hot_reload_enabled() const noexcept
    {
        return m_watcher != nullptr;
    }

    void asset_cache::poll_hot_reload()
    {
        const uint64_t now = steady_ms();
        if (now - m_last_watch_ms < k_hot_reload_interval_ms)
        {
            return;
        }
        m_last_watch_ms = now;

        for (const core::os::file_change& change : m_watcher->poll())
        {
            // A deleted file leaves its texture as it was; an editor that
            // saves by replacing the file reports it modified (or added).
            if (change.change == core::os::file_change::kind::removed)
            {
                continue;
            }
            const std::string identity = path_key(change.path);
            for (const assets::color_space space : {assets::color_space::srgb, assets::color_space::linear})
            {
                std::shared_ptr<texture_asset> asset;
                {
                    std::shared_lock lock{m_mutex};
                    asset = find_live(m_textures, texture_key(identity, space));
                }
                if (asset == nullptr || asset->state == texture_asset::load_state::loading ||
                    m_reloading.count(asset.get()) != 0)
                {
                    continue;
                }
                queue_texture_decode(asset, change.path, space, true);
            }
        }
    }

    gltf_model asset_cache::load_gltf(const std::filesystem::path& path, const assets::gltf_import_options& options)
    {
        if (m_renderer == nullptr)
        {
            LOG_FTL("asset_cache::load_gltf called with no renderer installed (before init or after quit)");
            throw std::logic_error{"asset_cache::load_gltf called with no renderer installed"};
        }
        return upload_gltf(import_model(path,
                                        cooked_file(path),
                                        m_database,
                                        m_derived_data,
                                        lightmap_settings_of(m_database, path),
                                        animation_settings_of(m_database, path),
                                        options),
                           *this,
                           *m_renderer);
    }

    std::shared_ptr<gltf_asset> asset_cache::load_gltf_async(const std::filesystem::path& path,
                                                             const assets::gltf_import_options& options)
    {
        auto asset = std::make_shared<gltf_asset>();
        const std::string label = core::os::path_to_utf8(path);
        if (m_renderer == nullptr)
        {
            asset->state = gltf_asset::load_state::failed;
            asset->error = "the asset cache is not initialised";
            LOG_ERR("asset_cache: cannot load glTF '%s': %s", label.c_str(), asset->error.c_str());
            return asset;
        }

        // Everything the worker reads and writes; nothing else is shared
        // with it.
        struct import_state
        {
            std::filesystem::path path;
            std::optional<std::filesystem::path> cooked;
            const assets::asset_database* database{nullptr};
            assets::derived_data_cache* cache{nullptr};
            std::optional<assets::model_lightmap_settings> lightmap;
            std::optional<assets::model_animation_settings> animation;
            assets::gltf_import_options options;
            std::optional<assets::gltf_document> document;
            std::string error;
        };
        auto state = std::make_shared<import_state>();
        state->path = path;
        state->cooked = cooked_file(path);
        state->database = m_database;
        state->cache = m_derived_data;
        state->lightmap = lightmap_settings_of(m_database, path);
        state->animation = animation_settings_of(m_database, path);
        state->options = options;

        auto job = std::make_shared<pending_job>();
        job->run = [state]
        {
            try
            {
                state->document = import_model(state->path,
                                               state->cooked,
                                               state->database,
                                               state->cache,
                                               state->lightmap,
                                               state->animation,
                                               state->options);
            }
            catch (const std::exception& e)
            {
                state->error = e.what(); // the importer logged why
            }
            catch (...)
            {
                state->error = "unknown import failure";
            }
        };
        job->complete = [this, state, asset, label]
        {
            if (state->document.has_value())
            {
                try
                {
                    asset->model = upload_gltf(std::move(*state->document), *this, *m_renderer);
                    asset->state = gltf_asset::load_state::ready;
                }
                catch (const std::exception& e)
                {
                    state->error = e.what();
                }
                // The decoded images and any geometry the cache already held
                // go now rather than with the handle.
                state->document.reset();
            }
            if (asset->state != gltf_asset::load_state::ready)
            {
                asset->state = gltf_asset::load_state::failed;
                asset->error = state->error.empty() ? "unknown import failure" : state->error;
                LOG_ERR("asset_cache: asynchronous load of glTF '%s' failed (%s)", label.c_str(), asset->error.c_str());
            }
        };
        job->abandon = [asset]
        {
            asset->state = gltf_asset::load_state::failed;
            asset->error = "the asset cache shut down before the load finished";
        };
        submit(job);
        return asset;
    }

    void asset_cache::wait_pending()
    {
        std::unique_lock<std::mutex> lock{m_pending_mutex};
        m_pending_changed.wait(lock,
                               [this]
                               {
                                   return std::all_of(m_pending.begin(),
                                                      m_pending.end(),
                                                      [](const std::shared_ptr<pending_job>& job)
                                                      { return job->done; });
                               });
    }

    std::size_t asset_cache::pending_count() const
    {
        std::lock_guard<std::mutex> lock{m_pending_mutex};
        return m_pending.size();
    }

    std::shared_ptr<texture_asset>
    asset_cache::load_texture_from_image(const std::string& key, const assets::image& image, assets::color_space space)
    {
        const std::string full_key = texture_key(key, space);
        {
            std::shared_lock lock{m_mutex};
            if (auto existing = find_live(m_textures, full_key))
            {
                return existing;
            }
        }

        auto asset = make_asset(device(), upload_image(device(), image, space));
        std::unique_lock lock{m_mutex};
        m_textures[full_key] = asset;
        return asset;
    }

    std::shared_ptr<texture_asset> asset_cache::load_animation_texture(const std::string& key,
                                                                       const assets::animation_texture& texture)
    {
        const std::string full_key = "animation-texture:" + key;
        {
            std::shared_lock lock{m_mutex};
            if (auto existing = find_live(m_textures, full_key))
            {
                return existing;
            }
        }

        const uploaded_texture uploaded = upload_animation_texture(device(), texture, key);
        if (!uploaded.texture.valid())
        {
            return nullptr;
        }
        auto asset = make_asset(device(), uploaded);
        std::unique_lock lock{m_mutex};
        m_textures[full_key] = asset;
        return asset;
    }

    std::shared_ptr<texture_asset> asset_cache::adopt_texture_image(const std::filesystem::path& path,
                                                                    const assets::image& image,
                                                                    assets::color_space space)
    {
        const std::string key = texture_key(path_key(path), space);
        {
            std::shared_lock lock{m_mutex};
            if (auto existing = find_live(m_textures, key))
            {
                return existing;
            }
        }

        auto asset = make_asset(device(), upload_image(device(), image, space));
        std::unique_lock lock{m_mutex};
        m_textures[key] = asset;
        return asset;
    }

    void asset_cache::set_database(const assets::asset_database* database) noexcept
    {
        m_database = database;
    }

    void asset_cache::set_derived_data_cache(assets::derived_data_cache* cache) noexcept
    {
        m_derived_data = cache;
    }

    void asset_cache::set_trace_geometry(bool enabled) noexcept
    {
        m_trace_geometry = enabled;
    }

    void asset_cache::set_distance_fields(bool enabled) noexcept
    {
        m_distance_fields = enabled;
    }

    void asset_cache::set_surface_cards(bool enabled) noexcept
    {
        m_surface_cards = enabled;
    }

    void asset_cache::queue_surface_data(const std::shared_ptr<mesh_asset>& asset,
                                         assets::mesh_data geometry,
                                         bool distance_field,
                                         bool surface_cards)
    {
        struct built
        {
            std::optional<assets::mesh_distance_field> field;
            std::vector<assets::surface_card> cards;
        };
        auto source = std::make_shared<assets::mesh_data>(std::move(geometry));
        auto result = std::make_shared<built>();
        auto job = std::make_shared<pending_job>();
        job->run = [source, result, distance_field, surface_cards]
        {
            if (distance_field)
            {
                result->field = assets::build_mesh_distance_field(*source);
            }
            if (surface_cards)
            {
                result->cards = assets::build_mesh_surface_cards(*source);
            }
        };
        job->complete = [asset, result]
        {
            if (result->field.has_value())
            {
                asset->distance_field = std::make_shared<const assets::mesh_distance_field>(std::move(*result->field));
            }
            if (!result->cards.empty())
            {
                asset->surface_cards =
                    std::make_shared<const std::vector<assets::surface_card>>(std::move(result->cards));
            }
        };
        job->abandon = [] {};
        submit(job);
    }

    const assets::asset_database* asset_cache::database() const noexcept
    {
        return m_database;
    }

    std::optional<std::filesystem::path> asset_cache::path_of(const core::guid& id) const
    {
        if (m_database == nullptr)
        {
            return std::nullopt;
        }
        const std::optional<std::string> path = m_database->path_of(id);
        if (!path.has_value())
        {
            return std::nullopt;
        }
        return core::os::utf8_path(*path);
    }

    std::optional<std::filesystem::path> asset_cache::cooked_file(const std::filesystem::path& path) const
    {
        return cooked_file_in(m_database, path);
    }

    std::filesystem::path asset_cache::readable_file(const std::filesystem::path& path) const
    {
        if (std::optional<std::filesystem::path> cooked = cooked_file(path))
        {
            return std::move(*cooked);
        }
        return path;
    }

    std::filesystem::path asset_cache::path_for(const core::guid& id) const
    {
        if (std::optional<std::filesystem::path> path = path_of(id))
        {
            return *path;
        }
        LOG_ERR("asset cache: %s %s",
                m_database == nullptr ? "no asset database to look up GUID" : "the asset database has no GUID",
                id.to_string().c_str());
        // A name no file has, so the load fails the way a missing file does.
        return core::os::utf8_path("<missing asset " + id.to_string() + ">");
    }

    std::shared_ptr<texture_asset> asset_cache::load_texture(const core::guid& id, assets::color_space space)
    {
        return load_texture(path_for(id), space);
    }

    std::shared_ptr<texture_asset> asset_cache::load_texture_async(const core::guid& id, assets::color_space space)
    {
        return load_texture_async(path_for(id), space);
    }

    gltf_model asset_cache::load_gltf(const core::guid& id, const assets::gltf_import_options& options)
    {
        return load_gltf(path_for(id), options);
    }

    std::shared_ptr<gltf_asset> asset_cache::load_gltf_async(const core::guid& id,
                                                             const assets::gltf_import_options& options)
    {
        return load_gltf_async(path_for(id), options);
    }

    std::shared_ptr<font_asset> asset_cache::load_font(const core::guid& id)
    {
        return load_font(path_for(id));
    }

    std::shared_ptr<font_asset> asset_cache::load_font(const std::filesystem::path& path)
    {
        const std::string key = path_key(path);
        {
            std::shared_lock lock{m_mutex};
            if (auto existing = find_live(m_fonts, key))
            {
                return existing;
            }
        }

        auto asset = std::make_shared<font_asset>(device(), core::os::path_to_utf8(path));
        asset->set_fallbacks(m_fallback_fonts);
        std::unique_lock lock{m_mutex};
        m_fonts[key] = asset;
        return asset;
    }

    void asset_cache::set_fallback_fonts(const std::vector<std::filesystem::path>& paths)
    {
        m_fallback_fonts.clear();
        std::vector<std::shared_ptr<font_asset>> fallbacks;
        for (const std::filesystem::path& path : paths)
        {
            try
            {
                fallbacks.push_back(load_font(path));
            }
            catch (const std::exception& error)
            {
                LOG_WRN("fallback font %s did not load: %s; it is left out of the chain",
                        core::os::path_to_utf8(path).c_str(),
                        error.what());
            }
        }
        // A font of the chain falls back to the fonts after it, so the
        // chain points one way and holds no cycle, and a label set in one
        // of them still draws what the others have.
        for (std::size_t index = 0; index < fallbacks.size(); ++index)
        {
            fallbacks[index]->set_fallbacks(
                {fallbacks.begin() + static_cast<std::ptrdiff_t>(index) + 1, fallbacks.end()});
        }
        std::unique_lock lock{m_mutex};
        for (const auto& [key, entry] : m_fonts)
        {
            const std::shared_ptr<font_asset> font = entry.lock();
            if (font != nullptr && std::find(fallbacks.begin(), fallbacks.end(), font) == fallbacks.end())
            {
                font->set_fallbacks(fallbacks);
            }
        }
        m_fallback_fonts = std::move(fallbacks);
    }

    std::shared_ptr<mesh_asset> asset_cache::get_or_create_mesh(const std::string& key,
                                                                const std::function<assets::mesh_data()>& builder)
    {
        {
            std::shared_lock lock{m_mutex};
            if (auto existing = find_live(m_meshes, key))
            {
                return existing;
            }
        }

        // Miss: build the geometry (outside the lock — a builder may reach
        // back into the cache) and upload it once, cut into clusters with
        // their level-of-detail hierarchy when it is large enough to cull by
        // parts.
        assets::mesh_data data = builder();
        assets::build_clusters(data);
        assets::build_cluster_hierarchy(data);
        if (data.vertex_stride == 0 || data.vertex_bytes.size() < data.vertex_stride)
        {
            LOG_ERR("asset_cache: mesh builder for '%s' produced no geometry (stride %u, %zu bytes); nothing uploaded",
                    key.c_str(),
                    data.vertex_stride,
                    data.vertex_bytes.size());
            return nullptr;
        }

        // A named format promises the matching struct's stride; a builder
        // that claims one over differently sized records would let a
        // renderable pass the format check and still fetch past the vertex,
        // so demote it to custom (stride-checked only) rather than trust it.
        assets::vertex_format format = data.format;
        if (format != assets::vertex_format::custom && assets::vertex_format_stride(format) != data.vertex_stride)
        {
            LOG_WRN("asset_cache: mesh '%s' claims format %s (stride %u) but has stride %u; treating as custom",
                    key.c_str(),
                    assets::vertex_format_name(format),
                    assets::vertex_format_stride(format),
                    data.vertex_stride);
            format = assets::vertex_format::custom;
        }

        if (!data.cluster_pages.empty())
        {
            if (const std::string_view refused = m_clusters->refusal(data); !refused.empty())
            {
                LOG_DBG("asset_cache: mesh '%s' holds its whole cluster hierarchy: %.*s",
                        key.c_str(),
                        static_cast<int>(refused.size()),
                        refused.data());
            }
            else
            {
                LOG_DBG("asset_cache: mesh '%s' streams its cluster pages", key.c_str());
            }
        }
        std::shared_ptr<mesh_asset> asset = upload_mesh(device(), data, format, key, m_mesh_arena, m_clusters.get());
        if (asset == nullptr)
        {
            return nullptr;
        }

        {
            std::unique_lock lock{m_mutex};
            if (auto raced = find_live(m_meshes, key))
            {
                // The builder (or something it called) cached this key
                // meanwhile; share that upload and let ours go with the
                // local handle.
                return raced;
            }
            m_meshes[key] = asset;
        }
        // Rigid geometry whose records lead with a position, as the cook
        // gives its fields to, while the renderer's distance fields run.
        const bool positioned = format == assets::vertex_format::position ||
                                format == assets::vertex_format::position_uv ||
                                format == assets::vertex_format::position_normal ||
                                format == assets::vertex_format::position_color_normal ||
                                format == assets::vertex_format::position_uv_normal ||
                                format == assets::vertex_format::position_uv_normal_tangent;
        if (m_trace_geometry && positioned && !data.indices.empty() && data.morph_targets.empty())
        {
            asset->trace_triangles =
                std::make_shared<const std::vector<assets::bvh_triangle>>(assets::full_level_triangles(data));
            std::vector<path_tracing_triangle_uvs> uvs = path_tracing_triangle_uvs_of(data, format);
            if (!uvs.empty())
            {
                asset->trace_uvs = std::make_shared<const std::vector<path_tracing_triangle_uvs>>(std::move(uvs));
            }
        }
        const bool field = m_distance_fields && asset->distance_field == nullptr;
        const bool cards = m_surface_cards && asset->surface_cards == nullptr;
        if ((field || cards) && positioned && !data.indices.empty() && data.morph_targets.empty())
        {
            queue_surface_data(asset, std::move(data), field, cards);
        }
        return asset;
    }

    std::shared_ptr<mesh_asset> asset_cache::find_mesh(const std::string& key) const
    {
        std::shared_lock lock{m_mutex};
        return find_live(m_meshes, key);
    }

    std::size_t asset_cache::collect_unused()
    {
        std::unique_lock lock{m_mutex};
        return sweep_expired(m_textures) + sweep_expired(m_fonts) + sweep_expired(m_meshes);
    }

    asset_cache::stats asset_cache::statistics() const
    {
        stats result;
        {
            std::shared_lock lock{m_mutex};
            result.textures = count_live(m_textures);
            result.texture_entries = m_textures.size();
            result.fonts = count_live(m_fonts);
            result.font_entries = m_fonts.size();
            result.meshes = count_live(m_meshes);
            result.mesh_entries = m_meshes.size();
        }
        result.pending_loads = pending_count();
        return result;
    }

    std::size_t asset_cache::texture_count() const
    {
        std::shared_lock lock{m_mutex};
        return count_live(m_textures);
    }

    std::size_t asset_cache::font_count() const
    {
        std::shared_lock lock{m_mutex};
        return count_live(m_fonts);
    }

    std::size_t asset_cache::mesh_count() const
    {
        std::shared_lock lock{m_mutex};
        return count_live(m_meshes);
    }

    assets::gltf_document import_loose_gltf(const std::filesystem::path& path,
                                            const assets::asset_database* database,
                                            assets::derived_data_cache* cache,
                                            const assets::gltf_import_options& options)
    {
        return import_loose_model_cached(path,
                                         database,
                                         cache,
                                         lightmap_settings_of(database, path),
                                         animation_settings_of(database, path),
                                         options);
    }
} // namespace rendering_engine
