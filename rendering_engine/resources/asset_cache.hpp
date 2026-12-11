// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file asset_cache.hpp
 * @brief Deduplicating, reference-counted store for textures, meshes and fonts.
 */

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <assets/color.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/image.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/texture_decode.hpp>
#include <core/export.hpp>
#include <core/guid.hpp>
#include <rendering_engine/resources/font_asset.hpp>
#include <rendering_engine/resources/mesh_arena.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <rendering_engine/resources/texture_streamer.hpp>
#include <rendering_engine/resources/virtual_texture.hpp>
#include <rendering_engine/resources/virtual_texturing_settings.hpp>

namespace assets
{
    struct animation_texture;
    struct asset_database;
    class derived_data_cache;
} // namespace assets

namespace core
{
    struct job_pool;
    class async_io;

    namespace os
    {
        struct directory_watcher;
    }
} // namespace core

namespace rendering_engine
{
    class cluster_streaming;
    struct gltf_asset;
    struct gltf_model;
    struct render_world;
    struct renderer;

    namespace gpu
    {
        struct device;
    }

    /**
     * @brief Owns the engine's shared asset registry: the renderer-side
     *        half of asset loading, which turns what the CPU asset module
     *        (@c assets) decodes into GPU resources.
     *
     * Owned by @ref runtime::engine and brought up with the same
     * @ref init / @ref quit shape as the other subsystems; @ref init hands
     * it the gpu device every upload (and every asset's release) goes to,
     * and the renderer glTF materials are built through. Each loader returns
     * a @c std::shared_ptr to the asset; the cache itself keeps only a matching
     * @c std::weak_ptr keyed by a normalized identity (file path, or a
     * caller-supplied structural key for procedural meshes). A second request
     * for a key whose asset is still alive returns the same handle — so a given
     * image is decoded and uploaded once, and identical geometry is uploaded
     * once — while the underlying GPU resource is released by the asset's own
     * destructor as soon as the last handle drops.
     *
     * File assets are read through the virtual filesystem
     * (@c core::default_vfs): a relative path is looked up in the mounted
     * content root, an absolute one names a native file. Their keys are the
     * VFS's canonical identity (@c vfs::canonical_key — resolved, made
     * canonical, case-folded where the filesystem ignores case), so two
     * spellings of one file share one entry. Numeric parameters in a
     * structural key go through @c assets::cache_key_number so the text is
     * locale-independent and distinguishes every distinct value.
     *
     * Meshes are cached by structural key via @ref get_or_create_mesh rather
     * than by path: procedural builders — the @c assets::mesh_generators
     * shapes among them — key on their parameters, and a glTF model
     * (@ref load_gltf) keys each primitive on the file's canonical identity
     * plus its mesh / primitive index, so a model loaded twice shares its
     * uploads through the same @c shared_ptr / @c weak_ptr machinery.
     *
     * Textures can also be loaded asynchronously (@ref load_texture_async):
     * the file is read and decoded on the @c core::job_pool worker pool and the
     * handle returned at once carries the cache's placeholder texture until
     * @ref pump, called once per frame from the main thread, performs the
     * device upload. A decode failure is logged and leaves the placeholder in
     * place — nothing on that path throws into the frame. glTF models load the
     * same way (@ref load_gltf_async): @c assets::import_gltf (the parse,
     * image decodes and geometry build) runs on a worker, the uploads and
     * materials (@ref upload_gltf) in @ref pump.
     *
     * Besides PNG / JPEG / ... (stb_image), @ref load_texture reads KTX2
     * containers through libktx, uploading their block-compressed levels as
     * they are or transcoding Basis Universal content to the best format the
     * device samples (see @c assets::decode_ktx2).
     *
     * With an asset database installed (@ref set_database) whose content is
     * cooked (assets/cook.hpp), a texture or glTF load of a source path the
     * database maps to a cooked file reads that file instead — the KTX2
     * texture, or the cooked model (@c assets::read_cooked_model) — and keys
     * the asset on the source path as ever, so the scene files, materials
     * and mesh references that name the source reach the cooked data.
     *
     * With @ref enable_hot_reload (the engine turns it on in tools builds for
     * the content root) @ref pump also polls a directory watcher: a texture
     * file that changes on disk is decoded again on a worker and its new
     * upload swapped into the live @ref texture_asset, whose
     * @c generation then moves so bound materials rebuild.
     *
     * Depends on the gpu device being live, so it is initialised after the
     * renderer (which brings the device up) and torn down before it; every
     * asset it hands out keeps the device it was created on and releases
     * its resources there, so the engine drops every handle before it
     * destroys the device. The loaders and @ref pump are main-thread calls;
     * the indices are guarded by a shared mutex so the counters and sweeps
     * are safe from any thread, and the worker side of an asynchronous load
     * (or reload) touches only the state its own job carries.
     */
    struct ALPHA_API asset_cache
    {
        asset_cache();

        /** @brief Waits for any in-flight asynchronous work (decode, reload, glTF import), then drops the indices. */
        ~asset_cache();

        asset_cache(const asset_cache&) = delete;
        asset_cache& operator=(const asset_cache&) = delete;

        /**
         * @brief Initializes the asset cache subsystem against the live
         *        @p device (every upload and every asset's release) and
         *        @p renderer (the standard materials glTF models are drawn
         *        with). Both must outlive every asset handed out.
         */
        void init(gpu::device& device, renderer& renderer);

        /**
         * @brief Shuts the subsystem down: stops the hot-reload watch,
         *        finishes (and discards) any in-flight asynchronous load or
         *        reload — a texture keeps the placeholder, a glTF load is
         *        marked failed — releases the placeholder texture, clears the
         *        cache's weak indices and forgets the device and renderer.
         *
         * The assets themselves are owned by the @c shared_ptr handles handed
         * out to callers, not by the cache, so clearing the maps only drops
         * bookkeeping. Any asset still referenced is freed by its holder's
         * handle (which runs the asset destructor and releases the GPU
         * resource); the engine guarantees that happens before the gpu device
         * is destroyed by tearing this subsystem and the renderer / scene graph
         * down ahead of it.
         */
        void quit();

        /**
         * @brief Installs the worker pool asynchronous loads decode on. With
         *        none installed (or @c nullptr) the decode runs inline on
         *        the caller and still completes through @ref pump.
         */
        void set_jobs(core::job_pool* jobs);

        /**
         * @brief Installs the I/O thread asynchronous texture loads read
         *        their file on before they decode on the worker pool. With
         *        none installed (or @c nullptr) the worker reads the file
         *        itself. The thread must outlive the cache's @ref quit, which
         *        waits for every read it queued.
         */
        void set_io(core::async_io* io);

        /**
         * @brief How cooked textures stream (@ref texture_streamer), from
         *        the next @ref init on; streaming is off until set.
         */
        void set_streaming(const streaming_settings& settings);

        /**
         * @brief One frame of texture streaming (@ref texture_streamer::update):
         *        @p demands says how large each texture is drawn this frame.
         *        Main thread, before the renderer records the frame.
         */
        void update_streaming(std::span<const texture_demand> demands);

        /**
         * @brief What the texture streamer and the cluster streaming hold and
         *        did in the latest @ref update_streaming and
         *        @ref update_cluster_streaming.
         */
        const streaming_stats& streaming() const noexcept;

        /**
         * @brief One frame of cluster page streaming
         *        (resources/cluster_streaming.hpp): asks for the pages the
         *        active camera of @p world needs at @p lod_error_pixels on a
         *        viewport @p viewport_height pixels high, and carries out the
         *        plan. Main thread, before the renderer records the frame.
         */
        void update_cluster_streaming(const render_world& world, float viewport_height, float lod_error_pixels);

        /** @brief The streamed meshes' cluster pages. */
        cluster_streaming& clusters() noexcept
        {
            return *m_clusters;
        }

        /**
         * @brief How virtual textures stream their pages
         *        (@ref virtual_texture_system), from the next @ref init on;
         *        virtual texturing is off until set.
         */
        void set_virtual_texturing(const virtual_texturing_settings& settings);

        /** @brief The virtual textures' pages and page tables, which the feedback pass updates every frame. */
        virtual_texture_system& virtual_textures() noexcept
        {
            return m_virtual_textures;
        }

        /**
         * @brief A virtual texture of the texture @p path names: its cooked
         *        @c .vtex file where the asset database maps it to one (a
         *        texture whose meta sets @c virtual), read a page at a time,
         *        or else the image decoded and cut into pages in memory, of
         *        the meta's @c page_size and @c page_border, in @p space. Null,
         *        logged, when virtual texturing is off or it cannot be made.
         *        Not cached: each call makes a texture of its own.
         */
        std::shared_ptr<virtual_texture> load_virtual_texture(const std::filesystem::path& path,
                                                              assets::color_space space);

        /**
         * @brief The base level of the texture @p path names (its cooked file
         *        where the asset database maps it to one) decoded on the CPU
         *        as RGBA8, as stored, with nothing uploaded; @c std::nullopt,
         *        logged, when it cannot be decoded. For work that reads a
         *        texture's texels, such as compositing a virtual texture's
         *        pages.
         */
        std::optional<assets::image> decode_image(const std::filesystem::path& path) const;

        /**
         * @brief Returns the texture decoded from @p path, loading it on a miss.
         *
         * On a cache miss the image is read through the VFS and decoded (via
         * @c assets::image), a 2D RGBA8 texture with a full mip chain is
         * uploaded, and the result is cached. A @c .ktx2 file is decoded by
         * @c assets::decode_ktx2 instead and uploaded with the levels it
         * carries, in the block-compressed format it holds or was transcoded
         * to (the colour space then picks that format's sRGB or unorm form,
         * where it has one). @p space names the colour space the file was
         * authored in and selects the texel format through
         * @ref rgba8_format: @c srgb (the default, right for albedo /
         * base-colour / emissive images and anything else meant for the eye)
         * uploads @c rgba8_srgb so the GPU decodes to linear on sample;
         * @c linear uploads @c rgba8_unorm for data maps (normals, metalness,
         * roughness, AO) whose bytes are already linear. The colour space is
         * part of the cache key, so the same file requested in both spaces
         * is two assets, never one mis-decoded one.
         * Throws @c std::runtime_error if the file cannot be decoded
         * (propagated from @c assets::image or @c assets::decode_ktx2) or
         * the device refuses the upload. A request for a key whose
         * asynchronous load is still in flight returns that asset, still
         * resolving.
         */
        std::shared_ptr<texture_asset> load_texture(const std::filesystem::path& path,
                                                    assets::color_space space = assets::color_space::srgb);

        /**
         * @brief Like @ref load_texture, but reads and decodes on the worker
         *        pool and returns immediately.
         *
         * The returned asset starts in @ref texture_asset::load_state::loading
         * with @ref texture_asset::texture set to the cache's shared 1x1
         * placeholder, so it can be bound at once. When the decode has landed,
         * the next @ref pump uploads it on the main thread, swaps the asset's
         * handle to its own texture (moving its @c generation) and marks it
         * @c ready; if the decode
         * failed, @ref pump logs the error and marks it @c failed, keeping
         * the placeholder. Never throws for a missing or corrupt file. A hit
         * on a live entry returns that asset whatever its state.
         */
        std::shared_ptr<texture_asset> load_texture_async(const std::filesystem::path& path,
                                                          assets::color_space space = assets::color_space::srgb);

        /**
         * @brief Completes the asynchronous work whose worker half has
         *        finished: uploads each decoded texture and resolves its
         *        asset, swaps each hot-reloaded texture in, and finishes each
         *        glTF load. Call once per frame from the main thread (the
         *        engine does, from @c engine::tick). Every
         *        @c k_sweep_interval calls it also runs @ref collect_unused,
         *        and with @ref enable_hot_reload it polls the watched
         *        directory every @c k_hot_reload_interval_ms.
         * @return The number of loads resolved (successfully or not) by this call.
         */
        std::size_t pump();

        /**
         * @brief Watches the directory tree under @p root and, from then on,
         *        reloads every live texture whose file under it changes.
         *
         * @ref pump polls a @c core::os::directory_watcher at most
         * every @c k_hot_reload_interval_ms. A file that was modified (or
         * re-created) is matched to the cached textures by its canonical
         * identity, in both colour spaces; each live one is decoded again on
         * the worker pool and, in a later @ref pump, its new upload replaces
         * the old texture inside the same @ref texture_asset (the old one is
         * released, @c generation bumped, the reload logged). A file that
         * fails to decode — often one caught half-written — is logged and
         * leaves the previous texture in place; the next change retries. A
         * load still in flight is not reloaded, and removed files are
         * ignored. The engine enables this for the content root in tools
         * builds; a second call replaces the watched root.
         */
        void enable_hot_reload(const std::filesystem::path& root);

        /** @brief Stops watching for changes (a no-op when not watching). */
        void disable_hot_reload();

        /** @brief Whether @ref enable_hot_reload is in effect. */
        bool hot_reload_enabled() const noexcept;

        /** @brief Minimum milliseconds between two directory scans of the hot-reload watcher. */
        static constexpr uint64_t k_hot_reload_interval_ms = 1000;

        /**
         * @brief Loads the .gltf / .glb at @p path on the calling thread:
         *        @c assets::import_gltf, then @ref upload_gltf through this
         *        cache and the renderer @ref init was given.
         *
         * Throws @c std::runtime_error (after logging) when the file cannot
         * be parsed, its buffers cannot be loaded, or it fails validation.
         */
        gltf_model load_gltf(const std::filesystem::path& path, const assets::gltf_import_options& options = {});

        /**
         * @brief Starts loading the .gltf / .glb at @p path in the
         *        background and returns its handle at once.
         *
         * The worker pool runs @c assets::import_gltf (parse and validate
         * through the VFS, decode every texture image, build every
         * primitive's geometry, the nodes, skins and animations); once it
         * has finished, @ref pump runs @ref upload_gltf on the main thread
         * (the geometry and texture uploads through this cache, the
         * materials through the renderer) and marks the handle @c ready, or
         * @c failed with the reason logged. It never throws. The model
         * shares its meshes and textures with the cache exactly as one from
         * @ref load_gltf does, and each call returns a model of its own.
         */
        std::shared_ptr<gltf_asset> load_gltf_async(const std::filesystem::path& path,
                                                    const assets::gltf_import_options& options = {});

        /** @brief Blocks until every in-flight decode has finished (they still resolve through @ref pump). */
        void wait_pending();

        /** @brief Number of asynchronous loads not yet resolved by @ref pump. */
        std::size_t pending_count() const;

        /**
         * @brief The 1x1 mid-grey texture asynchronous assets stand in on,
         *        created on first use. Owned by the cache; released in
         *        @ref quit.
         */
        std::shared_ptr<texture_asset> placeholder_texture();

        /**
         * @brief Returns the texture for an already-decoded @p image under
         *        @p key, uploading it on a miss.
         *
         * For images that have no file of their own — a PNG embedded in a
         * GLB chunk or a data URI — where @ref load_texture cannot key on a
         * path. @p key is a caller-chosen identity that uniquely names the
         * pixels (the glTF importer uses the model's canonical identity plus
         * the image index); it lives in the same index as the path keys, so
         * pick one a path can never spell. @p image is read only on a miss
         * and never retained: the upload copies the pixels, so the caller may
         * drop the decoded image as soon as this returns. @p space selects
         * the texel format and is part of the key exactly as in
         * @ref load_texture.
         */
        std::shared_ptr<texture_asset> load_texture_from_image(const std::string& key,
                                                               const assets::image& image,
                                                               assets::color_space space = assets::color_space::srgb);

        /**
         * @brief Returns the texture for the file @p path, taking the
         *        already-decoded @p image on a miss instead of reading the
         *        file again.
         *
         * Keyed exactly like @ref load_texture (the file's canonical
         * identity plus @p space), so the result is the very asset
         * @ref load_texture returns for that file and hot reload follows it;
         * @p image is read only on a miss and never retained. For decodes
         * made off the main thread — the asynchronous glTF import decodes
         * the model's image files on a worker.
         */
        std::shared_ptr<texture_asset> adopt_texture_image(const std::filesystem::path& path,
                                                           const assets::image& image,
                                                           assets::color_space space = assets::color_space::srgb);

        /**
         * @brief Returns the GPU texture of the baked animation texture
         *        @p texture under @p key, uploading it on a miss.
         *
         * An RGBA32F texture of one level, point-sampled and clamped,
         * whose texels a vertex stage reads one by one
         * (assets/animation_texture.hpp has the layout). @p key names the
         * bake, such as the reference
         * @c runtime::animation::load_animation_texture loaded it from;
         * it lives in the texture index beside the path keys, prefixed so
         * a path never spells it. @p texture is read only on a miss and
         * never retained. Null when the device refuses the texture
         * (logged).
         */
        std::shared_ptr<texture_asset> load_animation_texture(const std::string& key,
                                                              const assets::animation_texture& texture);

        /**
         * @brief Returns the font for @p path, loading it on a miss.
         *
         * Keyed on the path alone: its glyphs are distance fields, which
         * draw at any size, so every label set in the face shares one
         * glyph cache whatever size it draws at.
         */
        std::shared_ptr<font_asset> load_font(const std::filesystem::path& path);

        /**
         * @brief Has every font the cache holds, and every one it loads
         *        later, fall back to the fonts at @p paths, in order, for a
         *        codepoint it has no glyph for (@c font_asset::set_fallbacks):
         *        the fallback chain that draws, say, Japanese and Arabic
         *        text in a Latin font's labels. A font that does not load is
         *        logged and left out; a font of the list falls back to the
         *        ones after it. Every label set in one of these fonts lays its
         *        text out again with the new chain before it is next drawn;
         *        an empty list removes it.
         */
        void set_fallback_fonts(const std::vector<std::filesystem::path>& paths);

        /** @brief The fonts @ref set_fallback_fonts set, in order. */
        const std::vector<std::shared_ptr<font_asset>>& fallback_fonts() const noexcept
        {
            return m_fallback_fonts;
        }

        /**
         * @brief Returns the mesh named by @p key, building it on a miss.
         *
         * @p key is a caller-chosen structural identity (e.g. @c "sphere:32x16"
         * or @c "unit_cube") that uniquely describes the geometry @p builder
         * would produce. @p builder is invoked only on a miss; on a hit the
         * cached upload is shared and @p builder is never called. This is how
         * many renderables sharing identical procedural geometry collapse to a
         * single GPU upload. A builder that produces no geometry (not one
         * whole vertex record, or a zero stride) is an error: it is logged,
         * nothing is uploaded or cached, and @c nullptr is returned.
         */
        std::shared_ptr<mesh_asset> get_or_create_mesh(const std::string& key,
                                                       const std::function<assets::mesh_data()>& builder);

        /**
         * @brief Returns the mesh a procedural @p shape describes (an
         *        @c assets::mesh_generators description such as
         *        @c mesh_generators::sphere{}), generating it on a miss.
         *
         * Keyed by @c mesh_generators::cache_key, so every request for the
         * same shape shares one upload, which @c mesh_generators::generate
         * builds only when no live mesh has that key.
         */
        template<assets::mesh_shape Shape>
        std::shared_ptr<mesh_asset> get_or_create_mesh(const Shape& shape)
        {
            return get_or_create_mesh(assets::mesh_generators::cache_key(shape),
                                      [&shape] { return assets::mesh_generators::generate(shape); });
        }

        /**
         * @brief The live mesh cached under @p key, or @c nullptr; never
         *        builds one.
         *
         * For a caller that holds only a key (a scene file's mesh reference,
         * see @ref mesh_asset::key) and so has no builder to hand
         * @ref get_or_create_mesh.
         */
        std::shared_ptr<mesh_asset> find_mesh(const std::string& key) const;

        /**
         * @brief Drops cache entries whose asset is no longer referenced.
         *
         * Sweeps the weak indices and erases any whose @c shared_ptr count has
         * reached zero, returning the number of entries removed. The GPU
         * resources were already released when those handles dropped; this only
         * reclaims the map slots. The engine calls it at scene teardown, and
         * @ref pump every @c k_sweep_interval frames, so the indices never
         * grow without bound.
         */
        std::size_t collect_unused();

        /** @brief How many @ref pump calls pass between automatic @ref collect_unused sweeps. */
        static constexpr std::size_t k_sweep_interval = 300;

        /** @brief A snapshot of the index sizes; see @ref statistics. */
        struct stats
        {
            std::size_t textures{0};        /**< Texture entries with at least one live handle. */
            std::size_t texture_entries{0}; /**< Texture entries in the index, expired ones included. */
            std::size_t fonts{0};           /**< Font entries with at least one live handle. */
            std::size_t font_entries{0};    /**< Font entries in the index, expired ones included. */
            std::size_t meshes{0};          /**< Mesh entries with at least one live handle. */
            std::size_t mesh_entries{0};    /**< Mesh entries in the index, expired ones included. */
            std::size_t pending_loads{0};   /**< Asynchronous loads (and reloads) not yet resolved by @ref pump. */
        };

        /**
         * @brief Live counts next to raw index sizes: the difference is what
         *        @ref collect_unused would reclaim.
         */
        stats statistics() const;

        /**
         * @brief Installs the asset database the GUID overloads look assets
         *        up in (@c nullptr for none). The engine installs the content
         *        root's; the database must outlive its use here.
         */
        void set_database(const assets::asset_database* database) noexcept;

        /** @brief The installed asset database, or @c nullptr. */
        const assets::asset_database* database() const noexcept;

        /**
         * @brief Installs the derived data cache (assets/derived_data_cache.hpp)
         *        a loose glTF model's import is kept in (@c nullptr for none):
         *        the imported document with its lightmap UVs and clusters, in
         *        the cooked model format, keyed by the glTF, the files it
         *        reads, its meta's settings and the import options. The engine
         *        installs its own in tools builds; it must outlive its use
         *        here, the asynchronous loads included.
         */
        void set_derived_data_cache(assets::derived_data_cache* cache) noexcept;

        /**
         * @brief Whether a mesh that arrives without a signed distance field
         *        (a loose glTF primitive, a procedural mesh) has one built,
         *        on the worker pool, and set on its asset by @ref pump: the
         *        renderer turns it on while its global distance field runs
         *        (@c graphics_settings::distance_fields). Only indexed, rigid
         *        geometry whose records lead with a position gets one, as
         *        the cook builds it (@c assets::build_mesh_distance_field).
         */
        void set_distance_fields(bool enabled) noexcept;

        /**
         * @brief Whether a mesh that arrives without surface cards has them
         *        placed, on the worker pool, and set on its asset by
         *        @ref pump: the renderer turns it on while its dynamic global
         *        illumination runs (@c graphics_settings::global_illumination).
         *        The same geometry gets them as gets a distance field
         *        (@c assets::build_mesh_surface_cards).
         */
        void set_surface_cards(bool enabled) noexcept;

        /**
         * @brief Whether a mesh keeps the triangles of its full level on the
         *        CPU's side (@c mesh_asset::trace_triangles) as it uploads,
         *        for the path tracer's bounding volume hierarchy: the
         *        renderer turns it on while its path tracer runs
         *        (@c graphics_settings::path_tracer). Only indexed, rigid
         *        geometry whose records lead with a position keeps them. It
         *        sets @c set_trace_geometry_kept, which every upload reads,
         *        the meshes uploaded outside the cache among them.
         */
        void set_trace_geometry(bool enabled) noexcept;

        /**
         * @brief The path, relative to the content root, of the asset @p id
         *        names in the installed database, or @c std::nullopt (no
         *        database, or a GUID it does not know).
         */
        std::optional<std::filesystem::path> path_of(const core::guid& id) const;

        /**
         * @name Loading by GUID
         * Each overload looks @p id up in the installed asset database and
         * loads the file it names exactly as the path overload does, so an
         * asset loaded by GUID and by path is one asset. A GUID the database
         * does not know (or no database) is logged and loads like a file
         * that does not exist: the synchronous loaders throw, the
         * asynchronous ones hand back an asset that ends up failed.
         * @{
         */
        std::shared_ptr<texture_asset> load_texture(const core::guid& id,
                                                    assets::color_space space = assets::color_space::srgb);
        std::shared_ptr<texture_asset> load_texture_async(const core::guid& id,
                                                          assets::color_space space = assets::color_space::srgb);
        gltf_model load_gltf(const core::guid& id, const assets::gltf_import_options& options = {});
        std::shared_ptr<gltf_asset> load_gltf_async(const core::guid& id,
                                                    const assets::gltf_import_options& options = {});
        std::shared_ptr<font_asset> load_font(const core::guid& id);
        /** @} */

        /** @brief Number of textures with at least one live handle (see @ref statistics for the index size). */
        std::size_t texture_count() const;
        /** @brief Number of fonts with at least one live handle (see @ref statistics for the index size). */
        std::size_t font_count() const;
        /** @brief Number of meshes with at least one live handle (see @ref statistics for the index size). */
        std::size_t mesh_count() const;

    private:
        // The cooked file the installed database maps @p path to, or nullopt.
        std::optional<std::filesystem::path> cooked_file(const std::filesystem::path& path) const;

        // The file to read for @p path: its cooked file, or @p path itself.
        std::filesystem::path readable_file(const std::filesystem::path& path) const;

        // The texture @p file (what @p path reads, @ref readable_file) as a
        // streamed texture when streaming is on and it can stream; null for
        // the caller to load it whole.
        std::shared_ptr<texture_asset>
        load_streamed(const std::filesystem::path& file, const std::filesystem::path& path, assets::color_space space);

        // The path @p id names in the database, or, logged, one no file has.
        std::filesystem::path path_for(const core::guid& id) const;

        const assets::asset_database* m_database{nullptr};
        assets::derived_data_cache* m_derived_data{nullptr};
        std::atomic<bool> m_distance_fields{false};
        std::atomic<bool> m_surface_cards{false};

        // Builds @p geometry's distance field on the worker pool and sets it
        // on @p asset in pump().
        void queue_surface_data(const std::shared_ptr<mesh_asset>& asset,
                                assets::mesh_data geometry,
                                bool distance_field,
                                bool surface_cards);

        // One piece of asynchronous work. `run` executes on a worker (or
        // inline without a pool) and touches only the state its closure
        // owns, never the device or the indices; `done` is then set under
        // `m_pending_mutex`. pump() runs `complete` on the main thread for
        // each finished job, and quit() runs `abandon` instead for every
        // job still queued; either then releases both closures, which hold
        // the asset, so the asset never dies with the job. The worker's
        // dispatch closure holds the job too and may be the last to let go
        // of it, after pump() is done with it: were the closures still set,
        // an asset the game had dropped would be destroyed, and its GPU
        // resource released, on that worker. A Debug build asserts that a
        // job holding either closure dies on the thread that queued it.
        struct ALPHA_API pending_job
        {
            pending_job() = default;
            ~pending_job();
            pending_job(const pending_job&) = delete;
            pending_job& operator=(const pending_job&) = delete;
            pending_job(pending_job&&) = delete;
            pending_job& operator=(pending_job&&) = delete;

            // Drops `complete` and `abandon` (and what they hold) on the
            // calling thread; pump() and quit() call it on the main thread.
            void release_closures();

            std::function<void()> run;
            std::function<void()> complete;
            std::function<void()> abandon;
            bool done{false};
            std::thread::id owner{std::this_thread::get_id()};
        };

        // Queues @p job and hands its `run` to the worker pool.
        void submit(const std::shared_ptr<pending_job>& job);

        // Queues @p job, reads @p path on the I/O thread, hands the bytes to
        // @p take (on the I/O thread) and then @p job's `run` to the worker
        // pool. Falls back to submit when no I/O thread is installed.
        void submit_after_read(const std::shared_ptr<pending_job>& job,
                               const std::filesystem::path& path,
                               std::function<void(std::vector<std::byte>, std::string)> take);

        // Runs @p job's worker half (on whichever thread) and flags it done.
        void run_pending(const std::shared_ptr<pending_job>& job);

        // Decodes @p path on the worker pool and, in pump(), uploads it into
        // @p asset: resolving an asynchronous load, or (@p reload) swapping
        // a hot-reloaded texture in.
        void queue_texture_decode(const std::shared_ptr<texture_asset>& asset,
                                  const std::filesystem::path& path,
                                  assets::color_space space,
                                  bool reload);

        // Scans the watched directory (rate-limited) and queues a reload of
        // every live texture whose file changed.
        void poll_hot_reload();

        // The device @ref init installed; fails loudly (a fatal log and a
        // throw) before init or after quit, where an upload is a lifetime
        // bug.
        gpu::device& device();

        // The block-compressed families the live device samples, queried on
        // first use (main thread) and kept until quit().
        const assets::compressed_format_support& compressed_support();

        // Installed by init(), cleared by quit().
        gpu::device* m_device{nullptr};
        renderer* m_renderer{nullptr};

        // The shared buffers the cached meshes' geometry is placed in.
        // Installed by init(), released by quit(); every mesh placed in it
        // holds it too.
        std::shared_ptr<mesh_arena> m_mesh_arena;

        // Guards the three indices.
        mutable std::shared_mutex m_mutex;
        std::unordered_map<std::string, std::weak_ptr<texture_asset>> m_textures;
        std::unordered_map<std::string, std::weak_ptr<font_asset>> m_fonts;
        std::unordered_map<std::string, std::weak_ptr<mesh_asset>> m_meshes;
        // Every font's fallbacks, held for as long as they are set (main thread only).
        std::vector<std::shared_ptr<font_asset>> m_fallback_fonts;

        // Asynchronous loading.
        core::job_pool* m_jobs{nullptr};
        core::async_io* m_io{nullptr};
        streaming_settings m_streaming_settings{.enabled = false};
        texture_streamer m_streamer;
        std::unique_ptr<cluster_streaming> m_clusters;
        // The latest texture and cluster streaming statistics, gathered by streaming().
        mutable streaming_stats m_streaming_stats;
        virtual_texturing_settings m_virtual_texturing_settings{.enabled = false};
        virtual_texture_system m_virtual_textures;
        std::shared_ptr<texture_asset> m_placeholder;
        mutable std::mutex m_pending_mutex;
        std::condition_variable m_pending_changed;
        std::vector<std::shared_ptr<pending_job>> m_pending;
        std::size_t m_pump_count{0};
        std::optional<assets::compressed_format_support> m_compressed_support;

        // Hot reload (main thread only): the watcher, when enabled, the time
        // of its last scan, and the assets with a reload in flight.
        std::unique_ptr<core::os::directory_watcher> m_watcher;
        uint64_t m_last_watch_ms{0};
        std::unordered_set<const texture_asset*> m_reloading;
    };

    /**
     * @brief The document a load of the loose glTF model @p path (a path of
     *        the content root @p database scans) imports: its meta's lightmap
     *        UVs, animation events and humanoid rig applied and every
     *        primitive given its clusters and their hierarchy, taken from
     *        @p cache when it holds the same import and stored there when it
     *        does not (@ref asset_cache::set_derived_data_cache). What
     *        @ref asset_cache::load_gltf uploads for loose content.
     */
    ALPHA_API assets::gltf_document import_loose_gltf(const std::filesystem::path& path,
                                                      const assets::asset_database* database,
                                                      assets::derived_data_cache* cache,
                                                      const assets::gltf_import_options& options = {});
} // namespace rendering_engine
