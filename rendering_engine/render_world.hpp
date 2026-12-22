// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file render_world.hpp
 * @brief What the renderer draws: mesh, UI, light and camera proxies, the
 *        debug-draw list, the environment probe and the scene-wide fog.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <core/dense_pool.hpp>
#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/frustum.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/debug_draw/draw_list.hpp>
#include <rendering_engine/decals/decal.hpp>
#include <rendering_engine/fog.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/hair/hair.hpp>
#include <rendering_engine/lighting/atmosphere.hpp>
#include <rendering_engine/lighting/clouds.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/particles/particle_proxy.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/scene_index.hpp>
#include <rendering_engine/ui_proxy.hpp>
#include <rendering_engine/volumes/fluid.hpp>
#include <rendering_engine/volumes/volume.hpp>
#include <rendering_engine/wind/wind_field.hpp>

namespace rendering_engine
{
    struct environment_probe;

    /**
     * @brief The renderer's view of the world.
     *
     * Owned by the @ref renderer, which reads it once per frame to fill the
     * @ref frame_context. It owns:
     *
     * - the mesh proxies (@ref mesh_proxy) the scene, depth pre-pass and
     *   shadow passes draw, and the debug overlay's, in creation order,
     *   which is the order the passes walk them in (@ref meshes);
     * - the UI proxies (@ref ui_proxy), in creation order, which is the
     *   order they paint in (@ref ui_elements);
     * - the light proxies (@ref light_proxy), and the order the enabled ones
     *   are packed into the lights UBO in (@ref enabled_lights);
     * - the decal proxies (@ref decal_proxy), in creation order, which
     *   orders decals of equal sort order (@ref decals);
     * - the volume proxies (@ref volume_proxy), in creation order, which
     *   orders volumes equally far from a view;
     * - the fluid proxies (@ref fluid_proxy), in creation order, each
     *   under an id of its own the renderer keeps its grid by;
     * - the hair proxies (@ref hair_proxy), in creation order, each under
     *   an id of its own the renderer keeps its strands' buffers by;
     * - the particle effect proxies (@ref particle_proxy), in creation
     *   order, the order their emitters are simulated and drawn in
     *   (@ref particle_effects);
     * - the camera proxies (@ref camera_proxy) and the arbitration that picks
     *   the camera a frame renders with (@ref active_camera);
     * - the debug-draw list (@ref debug_draw_list): what the immediate-mode
     *   debug-draw functions (debug_draw/debug_draw.hpp) recorded and has not
     *   expired, which the renderer turns into its debug line proxies
     *   between frames and no pass reads;
     * - the environment probe the skybox and the standard materials use;
     * - the scene-wide atmospheric fog.
     *
     * A proxy is a plain copy the world owns, addressed by a handle: its
     * creator (a runtime mesh, renderable, UI element, light or camera
     * component, or the renderer's debug line batches) creates it, enables
     * it, writes it before the renderer reads it, and destroys it. The
     * renderer and its passes read only the proxies, never the objects they
     * were copied from, so everything a frame draws with is fixed before the
     * frame starts: a mesh proxy's instance records and joint palette and a
     * UI proxy's quads are copies too, which the renderer uploads from here.
     * Proxies are created and destroyed between frames only (see
     * @ref begin_frame). Passes read the world only through the one a
     * frame's @ref frame_context carries, never through a global, so more
     * than one world can exist in a process (an editor's preview viewport, a
     * render-to-texture scene) without them interfering. Main-thread only,
     * like the renderer.
     */
    struct ALPHA_API render_world
    {
        /**
         * @brief Withdraws the drawable aspect reported to cameras and
         *        drops the debug-draw list: the renderer is going down, so
         *        there is no drawable to match. The proxies are left as they
         *        are — every proxy's creator destroys it.
         */
        void quit();

        /**
         * @brief Marks the frame the renderer is recording: until
         *        @ref end_frame, the passes hold pointers into the proxy
         *        storage, so creating or destroying a proxy asserts in
         *        debug builds.
         */
        void begin_frame() noexcept;

        /** @brief Ends the frame @ref begin_frame opened. */
        void end_frame() noexcept;

        /**
         * @brief Adds a mesh proxy drawing @p source at @p world and returns
         *        its handle. It is the last in draw order.
         */
        mesh_proxy_handle create_mesh(const mesh_description& source, const core::math::mat4& world);

        /** @brief Removes the mesh proxy @p mesh names. No-op for a stale handle. */
        void destroy_mesh(mesh_proxy_handle mesh);

        /**
         * @brief Replaces what @p mesh draws.
         *
         * Checks the geometry's vertex format against the material's
         * (@ref validate_vertex_format) when the description asks for it,
         * logging a mismatch once per geometry and material, and a missing
         * material once, and recomputes the world bounds.
         */
        void set_mesh_source(mesh_proxy_handle mesh, const mesh_description& source);

        /**
         * @brief Places @p mesh at @p world: rebuilds its normal matrix
         *        (@ref normal_matrix), its mirror flag and its world bounds.
         */
        void set_mesh_world(mesh_proxy_handle mesh, const core::math::mat4& world);

        /**
         * @brief Shows or hides @p mesh. A hidden proxy draws nothing but
         *        keeps its place in the draw order.
         */
        void set_mesh_visible(mesh_proxy_handle mesh, bool visible);

        /**
         * @brief Replaces the joint palette a skinning material draws @p mesh
         *        with (see @ref mesh_proxy::joints).
         */
        void set_mesh_joints(mesh_proxy_handle mesh, std::span<const core::math::mat4> joints);

        /**
         * @brief Replaces the weights @p mesh's morph targets are blended
         *        with (see @ref mesh_proxy::morph_weights).
         */
        void set_mesh_morph_weights(mesh_proxy_handle mesh, std::span<const float> weights);

        /**
         * @brief Captures an instance source's records and draw arguments
         *        into @p mesh's instance snapshot.
         *
         * @p records is every instance slot of the source, of which the first
         * @p args.instance_count are drawn, and [@p changed_begin,
         * @p changed_end) the slots written since the last capture; only
         * those are copied. A change in the number of slots copies them all.
         * The copied range joins the ones the renderer has yet to upload.
         */
        void write_mesh_instances(mesh_proxy_handle mesh,
                                  std::span<const mesh_instance> records,
                                  uint32_t changed_begin,
                                  uint32_t changed_end,
                                  const mesh_indirect_args& args);

        /**
         * @brief Captures a GPU-animated instance source's records, their
         *        animations and its draw arguments into @p mesh's instance
         *        snapshot, as the overload without animations does.
         *
         * @p animations holds one animation per record, or none for a draw
         * that is not animated; a draw that starts or stops being animated
         * is copied whole. Animations of another count than the records
         * are dropped, with an error.
         */
        void write_mesh_instances(mesh_proxy_handle mesh,
                                  std::span<const mesh_instance> records,
                                  std::span<const instance_animation> animations,
                                  uint32_t changed_begin,
                                  uint32_t changed_end,
                                  const mesh_indirect_args& args);

        /** @brief The proxy @p mesh names, or @c nullptr for a stale handle. */
        mesh_proxy* mesh(mesh_proxy_handle mesh) noexcept;

        /** @copydoc mesh(mesh_proxy_handle) */
        const mesh_proxy* mesh(mesh_proxy_handle mesh) const noexcept;

        /**
         * @brief Every mesh proxy, in creation order — the order the scene,
         *        depth pre-pass and shadow passes walk them in.
         */
        std::span<const mesh_proxy> meshes() const noexcept
        {
            return m_meshes.values();
        }

        /** @brief The handle of the proxy at @p position of @ref meshes. */
        mesh_proxy_handle mesh_at(std::size_t position) const noexcept
        {
            return m_meshes.handle_at(position);
        }

        /**
         * @brief Brings the spatial index up to date with every mesh proxy
         *        created, destroyed, placed, given a new description or a
         *        new joint palette since the last call.
         *
         * Those calls queue their proxy on the world's dirty list (once per
         * proxy between updates); this drains it. For each, it derives the
         * proxy's culling box (@ref mesh_proxy::cull_bounds) and indexes the
         * proxy under its handle index when it is a scene proxy (not an
         * overlay one) with a box, or takes it out of the index otherwise;
         * a destroyed proxy leaves the index. The renderer calls it before
         * it builds a frame's draws, and the queries below call it first.
         */
        void update_spatial_index();

        /**
         * @brief The mesh proxies @ref update_spatial_index has taken in
         *        since the last @ref clear_changed_meshes, in the order it
         *        took them in: every proxy created, destroyed, placed,
         *        redescribed or re-skinned since then, each at most once per
         *        update (a destroyed one's handle is stale).
         *
         * The renderer's mesh draw builder rebuilds the resident draw
         * records of these proxies alone, then clears the list. When it
         * would grow past a few times the number of proxies (updates with
         * no frame between them, such as gameplay queries while the window
         * is minimized), it is emptied and @ref all_meshes_changed set
         * instead.
         */
        std::span<const mesh_proxy_handle> changed_meshes() const noexcept
        {
            return m_changed_meshes;
        }

        /**
         * @brief Whether every mesh proxy is to be treated as changed,
         *        whatever @ref changed_meshes holds.
         */
        bool all_meshes_changed() const noexcept
        {
            return m_all_meshes_changed;
        }

        /** @brief Empties @ref changed_meshes and clears @ref all_meshes_changed. */
        void clear_changed_meshes() noexcept
        {
            m_changed_meshes.clear();
            m_all_meshes_changed = false;
        }

        /**
         * @brief The spatial index over the scene mesh proxies' culling
         *        boxes, as of the last @ref update_spatial_index: what the
         *        passes cull by. Each item is a proxy's handle index.
         */
        const scene_index& spatial_index() const noexcept
        {
            return m_index;
        }

        /**
         * @brief Replaces @p out with the scene mesh proxies that pass
         *        @p filter and whose culling box overlaps @p box, ordered by
         *        handle index. Proxies without a culling box are not
         *        reported.
         */
        void
        query_meshes(const core::math::aabb& box, std::vector<mesh_proxy_handle>& out, scene_index_filter filter = {});

        /**
         * @brief Replaces @p out with the scene mesh proxies that pass
         *        @p filter and whose culling box meets @p view, ordered by
         *        handle index: what a camera with that frustum would not
         *        cull. Proxies without a culling box are not reported.
         */
        void query_meshes(const core::math::frustum& view,
                          std::vector<mesh_proxy_handle>& out,
                          scene_index_filter filter = {});

        /**
         * @brief Adds a UI proxy holding @p data and returns its handle. It
         *        paints over every UI proxy created before it.
         */
        ui_proxy_handle create_ui_element(ui_element_data data);

        /** @brief Removes the UI proxy @p element names. No-op for a stale handle. */
        void destroy_ui_element(ui_proxy_handle element);

        /**
         * @brief Replaces what @p element draws with @p data and advances
         *        its revision, so the renderer uploads the quads again.
         */
        void set_ui_element(ui_proxy_handle element, ui_element_data data);

        /** @brief The proxy @p element names, or @c nullptr for a stale handle. */
        const ui_proxy* ui_element(ui_proxy_handle element) const noexcept;

        /** @brief Every UI proxy, in creation order — the order they paint in. */
        std::span<const ui_proxy> ui_elements() const noexcept
        {
            return m_ui_elements.values();
        }

        /**
         * @brief Where the proxy @p element names stands in @ref ui_elements,
         *        its paint order; @c npos for a stale handle.
         */
        std::size_t ui_element_position(ui_proxy_handle element) const noexcept
        {
            const ui_proxy* proxy = m_ui_elements.get(element);
            return proxy != nullptr ? static_cast<std::size_t>(proxy - m_ui_elements.values().data())
                                    : static_cast<std::size_t>(-1);
        }

        /** @brief The handle of the proxy at @p position of @ref ui_elements. */
        ui_proxy_handle ui_element_at(std::size_t position) const noexcept
        {
            return m_ui_elements.handle_at(position);
        }

        /** @brief Adds a UI canvas holding @p canvas and returns its handle. */
        ui_canvas_handle create_ui_canvas(ui_canvas canvas);

        /** @brief Removes the UI canvas @p canvas names. No-op for a stale handle. */
        void destroy_ui_canvas(ui_canvas_handle canvas);

        /** @brief Replaces the target and background of the canvas @p handle names. No-op for a stale handle. */
        void set_ui_canvas(ui_canvas_handle handle, ui_canvas canvas);

        /** @brief The canvas @p canvas names, or @c nullptr for a stale handle. */
        const ui_canvas* find_ui_canvas(ui_canvas_handle canvas) const noexcept;

        /** @brief Every UI canvas, in creation order. */
        std::span<const ui_canvas> ui_canvases() const noexcept
        {
            return m_ui_canvases.values();
        }

        /** @brief The handle of the canvas at @p position of @ref ui_canvases. */
        ui_canvas_handle ui_canvas_at(std::size_t position) const noexcept
        {
            return m_ui_canvases.handle_at(position);
        }

        /**
         * @brief Adds a light proxy holding @p proxy and returns its handle.
         *        An @p enabled one is appended to @ref enabled_lights.
         */
        light_proxy_handle create_light(const light_proxy& proxy, bool enabled);

        /** @brief Removes the light proxy @p light names. No-op for a stale handle. */
        void destroy_light(light_proxy_handle light);

        /**
         * @brief Adds @p light to, or takes it out of, the enabled list.
         *
         * Disabling removes it from the list; enabling appends it at the
         * end, so a light enabled again packs after every light that stayed
         * enabled. A no-op when the light is already in the requested state
         * or @p light is stale.
         */
        void set_light_enabled(light_proxy_handle light, bool enabled);

        /** @brief Whether @p light is in the enabled list. */
        bool is_light_enabled(light_proxy_handle light) const noexcept;

        /** @brief The proxy @p light names, or @c nullptr for a stale handle. */
        light_proxy* light(light_proxy_handle light) noexcept;

        /** @copydoc light(light_proxy_handle) */
        const light_proxy* light(light_proxy_handle light) const noexcept;

        /**
         * @brief The enabled lights, in the order they were enabled, which
         *        is the order a view packs the ones it selects in (see
         *        @ref view_lights).
         */
        const std::vector<light_proxy_handle>& enabled_lights() const noexcept
        {
            return m_enabled_lights;
        }

        /**
         * @brief Replaces @p out with the enabled lights' proxies, in
         *        @ref enabled_lights order. The pointers stay valid until a
         *        light proxy is created or destroyed.
         */
        void collect_enabled_lights(std::vector<const light_proxy*>& out) const;

        /**
         * @brief As @ref collect_enabled_lights, and replaces @p keys with
         *        each light's key at its index in @p out: its handle's index
         *        and generation, which no other light shares while it lives.
         */
        void collect_enabled_lights(std::vector<const light_proxy*>& out, std::vector<uint64_t>& keys) const;

        /** @brief Adds a decal proxy holding @p proxy and returns its handle. It is the last in creation order. */
        decal_proxy_handle create_decal(const decal_proxy& proxy);

        /** @brief Removes the decal proxy @p decal names. No-op for a stale handle. */
        void destroy_decal(decal_proxy_handle decal);

        /** @brief The proxy @p decal names, or @c nullptr for a stale handle. */
        decal_proxy* decal(decal_proxy_handle decal) noexcept;

        /** @copydoc decal(decal_proxy_handle) */
        const decal_proxy* decal(decal_proxy_handle decal) const noexcept;

        /** @brief Every decal proxy, drawn or not, in creation order. */
        std::span<const decal_proxy> decals() const noexcept
        {
            return m_decals.values();
        }

        /**
         * @brief Replaces @p out with the decals that are drawn (active and
         *        enabled), in creation order. The pointers stay valid until a
         *        decal proxy is created or destroyed.
         */
        void collect_drawn_decals(std::vector<const decal_proxy*>& out) const;

        /** @brief Adds a volume proxy holding @p proxy and returns its handle. It is the last in creation order. */
        volume_proxy_handle create_volume(const volume_proxy& proxy);

        /** @brief Removes the volume proxy @p volume names. No-op for a stale handle. */
        void destroy_volume(volume_proxy_handle volume);

        /** @brief The proxy @p volume names, or @c nullptr for a stale handle. */
        volume_proxy* volume(volume_proxy_handle volume) noexcept;

        /** @copydoc volume(volume_proxy_handle) */
        const volume_proxy* volume(volume_proxy_handle volume) const noexcept;

        /**
         * @brief Replaces @p out with the volumes that are drawn
         *        (@ref volume_drawn), in creation order. The pointers stay
         *        valid until a volume proxy is created or destroyed.
         */
        void collect_drawn_volumes(std::vector<const volume_proxy*>& out) const;

        /** @brief Adds a fluid proxy holding @p proxy, under an id no other fluid of the world has, and returns its
         * handle. */
        fluid_proxy_handle create_fluid(const fluid_proxy& proxy);

        /** @brief Removes the fluid proxy @p fluid names. No-op for a stale handle. */
        void destroy_fluid(fluid_proxy_handle fluid);

        /** @brief The proxy @p fluid names, or @c nullptr for a stale handle. */
        fluid_proxy* fluid(fluid_proxy_handle fluid) noexcept;

        /** @copydoc fluid(fluid_proxy_handle) */
        const fluid_proxy* fluid(fluid_proxy_handle fluid) const noexcept;

        /**
         * @brief Replaces @p out with the fluids that are active and enabled,
         *        in creation order. The pointers stay valid until a fluid
         *        proxy is created or destroyed.
         */
        void collect_drawn_fluids(std::vector<const fluid_proxy*>& out) const;

        /** @brief Adds a hair proxy holding @p proxy, under an id no other hair of the world has, and returns its
         * handle. */
        hair_proxy_handle create_hair(const hair_proxy& proxy);

        /** @brief Removes the hair proxy @p hair names. No-op for a stale handle. */
        void destroy_hair(hair_proxy_handle hair);

        /** @brief The proxy @p hair names, or @c nullptr for a stale handle. */
        hair_proxy* hair(hair_proxy_handle hair) noexcept;

        /** @copydoc hair(hair_proxy_handle) */
        const hair_proxy* hair(hair_proxy_handle hair) const noexcept;

        /**
         * @brief Replaces @p out with the hair that is active, enabled and has
         *        strands, in creation order. The pointers stay valid until a
         *        hair proxy is created or destroyed.
         */
        void collect_drawn_hair(std::vector<const hair_proxy*>& out) const;

        /**
         * @brief Adds a particle effect proxy holding @p proxy, under an
         *        @c id no proxy of this world had before, and returns its
         *        handle. Between frames only.
         */
        particle_proxy_handle create_particle_effect(const particle_proxy& proxy);

        /** @brief Removes the particle effect proxy @p effect names. No-op for a stale handle. */
        void destroy_particle_effect(particle_proxy_handle effect);

        /** @brief The proxy @p effect names, or @c nullptr for a stale handle. */
        particle_proxy* particle_effect(particle_proxy_handle effect) noexcept;

        /** @copydoc particle_effect(particle_proxy_handle) */
        const particle_proxy* particle_effect(particle_proxy_handle effect) const noexcept;

        /** @brief Every particle effect proxy, active or not, in creation order. */
        std::span<const particle_proxy> particle_effects() const noexcept
        {
            return m_particle_effects.values();
        }

        /**
         * @brief Adds a reflection probe proxy holding @p proxy and returns
         *        its handle. Between frames only.
         */
        reflection_probe_proxy_handle create_reflection_probe(const reflection_probe_proxy& proxy);

        /** @brief Removes the probe @p probe names. No-op for a stale handle. Between frames only. */
        void destroy_reflection_probe(reflection_probe_proxy_handle probe);

        /** @brief The probe @p probe names, or @c nullptr for a stale handle. */
        reflection_probe_proxy* reflection_probe(reflection_probe_proxy_handle probe) noexcept;

        /** @copydoc reflection_probe(reflection_probe_proxy_handle) */
        const reflection_probe_proxy* reflection_probe(reflection_probe_proxy_handle probe) const noexcept;

        /** @brief Every reflection probe, enabled or not, in creation order. */
        std::span<const reflection_probe_proxy> reflection_probes() const noexcept
        {
            return m_reflection_probes.values();
        }

        /** @brief The handle of the probe at @p position of @ref reflection_probes. */
        reflection_probe_proxy_handle reflection_probe_at(std::size_t position) const noexcept
        {
            return m_reflection_probes.handle_at(position);
        }

        /**
         * @brief Adds an irradiance volume proxy holding @p proxy and returns
         *        its handle. Between frames only.
         */
        irradiance_volume_proxy_handle create_irradiance_volume(const irradiance_volume_proxy& proxy);

        /** @brief Removes the volume @p volume names. No-op for a stale handle. Between frames only. */
        void destroy_irradiance_volume(irradiance_volume_proxy_handle volume);

        /** @brief The volume @p volume names, or @c nullptr for a stale handle. */
        irradiance_volume_proxy* irradiance_volume(irradiance_volume_proxy_handle volume) noexcept;

        /** @copydoc irradiance_volume(irradiance_volume_proxy_handle) */
        const irradiance_volume_proxy* irradiance_volume(irradiance_volume_proxy_handle volume) const noexcept;

        /** @brief Every irradiance volume, enabled or not, in creation order. */
        std::span<const irradiance_volume_proxy> irradiance_volumes() const noexcept
        {
            return m_irradiance_volumes.values();
        }

        /**
         * @brief Adds a camera proxy holding @p proxy and returns its handle.
         *        It is the newest camera, so it wins arbitration ties against
         *        every camera created before it.
         */
        camera_proxy_handle create_camera(const camera_proxy& proxy);

        /** @brief Removes the camera proxy @p camera names. No-op for a stale handle. */
        void destroy_camera(camera_proxy_handle camera);

        /** @brief The proxy @p camera names, or @c nullptr for a stale handle. */
        camera_proxy* camera(camera_proxy_handle camera) noexcept;

        /** @copydoc camera(camera_proxy_handle) */
        const camera_proxy* camera(camera_proxy_handle camera) const noexcept;

        /** @brief Number of camera proxies. */
        std::size_t camera_count() const noexcept
        {
            return m_cameras.size();
        }

        /** @brief Every camera proxy, in creation order. */
        std::span<const camera_proxy> cameras() const noexcept
        {
            return m_cameras.values();
        }

        /** @brief The handle of the proxy at @p position of @ref cameras. */
        camera_proxy_handle camera_at(std::size_t position) const noexcept
        {
            return m_cameras.handle_at(position);
        }

        /**
         * @brief The camera the main view renders with: the highest-priority
         *        enabled camera proxy without a view of its own
         *        (@ref camera_proxy::own_view: no render target and the whole
         *        swapchain), a priority tie going to the camera tagged main,
         *        then to the most recently created; or an invalid handle when
         *        there is none.
         *
         * @ref renderer::render evaluates this once per frame for its main
         * view, so destroying or disabling the winner promotes the
         * runner-up on the next frame with no bookkeeping by the owner.
         */
        camera_proxy_handle active_camera() const;

        /**
         * @brief The enabled camera tagged main with the highest priority
         *        (the most recently created on a tie), or an invalid handle.
         *
         * A way for game code to find "the player's camera" while a
         * higher-priority camera (a cutscene, a debug fly-cam) is
         * rendering.
         */
        camera_proxy_handle main_camera() const;

        /**
         * @brief Records the drawable's width / height, the aspect cameras
         *        follow, and advances @ref aspect_revision.
         *
         * A value of zero or less clears the recorded aspect and leaves the
         * revision alone: there is no drawable for a camera to follow.
         */
        void set_drawable_aspect(float aspect_ratio);

        /** @brief The last value given to @ref set_drawable_aspect, or 0 when none is known. */
        float drawable_aspect() const noexcept
        {
            return m_drawable_aspect;
        }

        /**
         * @brief Advances whenever @ref set_drawable_aspect reports a
         *        drawable, so a camera's owner hands the aspect to the
         *        camera (@ref camera::set_aspect_ratio) once per report.
         */
        uint64_t aspect_revision() const noexcept
        {
            return m_aspect_revision;
        }

        /**
         * @brief The world position render space is relative to
         *        (rendering_engine/render_origin.hpp): every proxy's pose is
         *        written relative to it.
         */
        const core::math::dvec3& render_origin() const noexcept
        {
            return m_render_origin;
        }

        /**
         * @brief Advances whenever @ref render_origin moves, so a proxy's
         *        owner writes its pose again relative to the new origin.
         */
        uint64_t origin_revision() const noexcept
        {
            return m_origin_revision;
        }

        /**
         * @brief Moves the render origin to where @ref next_render_origin
         *        puts it for a camera at @p eye (a world position), and
         *        returns whether it moved.
         *
         * A move shifts every proxy's pose by the move, so what is not
         * written again before the frame still draws in its place, and
         * shifts the poses the proxies were drawn with the frame before,
         * so the motion vectors see no motion where nothing moved; the
         * shift is kept for the renderer (@ref take_origin_shift), which
         * moves what it keeps from frame to frame in render space.
         */
        bool update_render_origin(const core::math::dvec3& eye);

        /**
         * @brief Sets the render origin to @p origin, as
         *        @ref update_render_origin does when it moves.
         */
        void set_render_origin(const core::math::dvec3& origin);

        /**
         * @brief How far render space moved since the last call (the new
         *        origin less the old, summed over the moves between), and
         *        resets it: what the renderer subtracts from the positions
         *        it kept from the frame before.
         */
        core::math::vec3 take_origin_shift() noexcept;

        /**
         * @brief What the debug-draw functions (debug_draw/debug_draw.hpp)
         *        recorded into this world and has not yet expired.
         *
         * The engine ages it once per tick (@ref debug_draw::draw_list::advance);
         * in tools builds the renderer draws its segments through its debug
         * line proxies and the editor draws its text labels. It stays empty
         * in other builds, where the functions compile to nothing.
         */
        debug_draw::draw_list& debug_draw_list() noexcept
        {
            return m_debug_draw;
        }

        /** @copydoc debug_draw_list() */
        const debug_draw::draw_list& debug_draw_list() const noexcept
        {
            return m_debug_draw;
        }

        /**
         * @brief Sets (or, with @c nullptr, clears) the scene's environment
         *        probe. Non-owning: @p probe must outlive the scene (or be
         *        cleared first). Only stored here; the renderer points the
         *        skybox and the standard materials at it.
         */
        void set_environment(const environment_probe* probe);

        /** @brief The scene's environment probe, or @c nullptr. */
        const environment_probe* environment() const noexcept
        {
            return m_environment;
        }

        /**
         * @brief The environment probe's BRDF look-up table (a 2D
         *        scale/bias table), or an invalid handle when no probe is
         *        set.
         */
        gpu::texture environment_brdf_lut() const;

        /**
         * @brief Sets the scene-wide atmospheric fog, copied into the
         *        frame context every frame. A @ref fog_settings with
         *        @ref fog_mode::none (the default) disables fog.
         */
        void set_fog(const fog_settings& fog);

        /** @brief The scene-wide atmospheric fog currently in effect. */
        const fog_settings& fog() const noexcept
        {
            return m_fog;
        }

        /**
         * @brief Sets the scene's atmosphere, which the renderer draws the
         *        sky through and lights the scene with while it is enabled
         *        (see @ref atmosphere_settings).
         */
        void set_atmosphere(const atmosphere_settings& atmosphere);

        /** @brief The scene's atmosphere; disabled by default. */
        const atmosphere_settings& atmosphere() const noexcept
        {
            return m_atmosphere;
        }

        /**
         * @brief Sets the scene's cloud layer, which the volumetric clouds
         *        pass draws while it is enabled (see @ref cloud_settings).
         */
        void set_clouds(const cloud_settings& clouds);

        /** @brief The scene's cloud layer; disabled by default. */
        const cloud_settings& clouds() const noexcept
        {
            return m_clouds;
        }

        /**
         * @brief Sets the scene's wind (@ref wind_field), blown until
         *        @p time seconds, the time its frame is drawn at: what the
         *        shaders sample (@c shaders/include/wind.hlsli).
         */
        void set_wind(wind_field wind, double time);

        /** @brief The scene's wind; none by default. */
        const wind_field& wind() const noexcept
        {
            return m_wind;
        }

        /** @brief The time the frame draws the wind at, in seconds of the simulation's clock. */
        double wind_time() const noexcept
        {
            return m_wind_time;
        }

    private:
        // Queues @p mesh for the next update_spatial_index, unless it is
        // queued already.
        void mark_mesh_dirty(mesh_proxy_handle mesh);

        // Replaces @p out with the handles of the indexed proxies that pass
        // @p filter and the monotone test @p overlaps, ordered by index.
        template<class Overlaps>
        void collect_meshes(const Overlaps& overlaps, scene_index_filter filter, std::vector<mesh_proxy_handle>& out);

        core::dense_pool<mesh_proxy, mesh_proxy_tag> m_meshes;

        // The spatial index over the scene proxies' culling boxes, keyed by
        // handle index, and the generation of the proxy each slot indexes
        // (0 for none), so a stale handle never removes a newer proxy.
        scene_index m_index;
        std::vector<uint32_t> m_indexed_generation;

        // The proxies changed since the last update_spatial_index, and for
        // each handle index the generation queued (0 for none), which keeps
        // a proxy from being queued twice.
        std::vector<mesh_proxy_handle> m_dirty_meshes;
        std::vector<uint32_t> m_dirty_generation;

        // The proxies update_spatial_index took in since the last
        // clear_changed_meshes, or, once that list overflowed, the flag
        // that stands for every proxy.
        std::vector<mesh_proxy_handle> m_changed_meshes;
        bool m_all_meshes_changed{false};
        core::dense_pool<ui_proxy, ui_proxy_tag> m_ui_elements;
        core::dense_pool<ui_canvas, ui_canvas_tag> m_ui_canvases;

        core::dense_pool<light_proxy, light_proxy_tag> m_lights;
        std::vector<light_proxy_handle> m_enabled_lights;
        core::dense_pool<decal_proxy, decal_proxy_tag> m_decals;
        core::dense_pool<volume_proxy, volume_proxy_tag> m_volumes;
        core::dense_pool<fluid_proxy, fluid_proxy_tag> m_fluids;
        // The id the next fluid proxy gets.
        uint64_t m_next_fluid_id{1};
        core::dense_pool<hair_proxy, hair_proxy_tag> m_hair;
        // The id the next hair proxy gets.
        uint64_t m_next_hair_id{1};
        core::dense_pool<particle_proxy, particle_proxy_tag> m_particle_effects;
        // The id the next particle effect proxy gets.
        uint64_t m_next_particle_effect_id{1};
        core::dense_pool<camera_proxy, camera_proxy_tag> m_cameras;
        core::dense_pool<reflection_probe_proxy, reflection_probe_proxy_tag> m_reflection_probes;
        core::dense_pool<irradiance_volume_proxy, irradiance_volume_proxy_tag> m_irradiance_volumes;
        debug_draw::draw_list m_debug_draw;

        // See render_origin, origin_revision and take_origin_shift.
        core::math::dvec3 m_render_origin{};
        uint64_t m_origin_revision{0};
        core::math::dvec3 m_pending_origin_shift{};

        // The last value handed to set_drawable_aspect; 0 when none is
        // known yet (see drawable_aspect).
        float m_drawable_aspect{0.0f};
        uint64_t m_aspect_revision{0};

        // Set between begin_frame and end_frame.
        bool m_in_frame{false};

        // The active environment probe, or null. Non-owning.
        const environment_probe* m_environment{nullptr};

        // Defaults to fog_mode::none (disabled).
        fog_settings m_fog{};

        // Disabled by default.
        atmosphere_settings m_atmosphere{};

        // Disabled by default.
        cloud_settings m_clouds{};

        // No wind by default.
        wind_field m_wind{};
        double m_wind_time{0.0};
    };
} // namespace rendering_engine
