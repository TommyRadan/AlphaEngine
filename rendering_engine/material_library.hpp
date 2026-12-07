// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file material_library.hpp
 * @brief The renderer's material templates — the built-in ones and those a
 *        game registers — and the instances made from them.
 */

#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/materials/material_template.hpp>

namespace assets
{
    struct material_graph_shader;
}

namespace rendering_engine
{
    struct environment_probe;
    class shading_tables;
    struct material;
    struct basic_material;
    struct instanced_material;
    struct phong_material;
    struct standard_material;
    struct point_cloud_material;
    struct line_material;
    struct grid_material;
    struct ui_material;

    namespace gpu
    {
        struct device;
    }

    /**
     * @brief Owns the material templates, the built-in ones and those a game
     *        registers, and the built-in instances.
     *
     * Every template is registered here by name: the built-in ones in
     * @ref init, a game's with @ref register_template, from a descriptor
     * that names its shaders (library paths, so asset shaders under the
     * content's @c shaders/ directory as well as the engine's), its vertex
     * format, its parameters, texture slots and keywords, and its default
     * render state; the library supplies the per-frame layout of the pass
     * it draws in and the per-draw layout. @ref create_material then makes
     * a new instance of any of them by name, with parameters of its own,
     * so each object can own its material instead of changing a shared
     * one. The by-name surface is what a scripting binding wraps.
     *
     * Owned by the @ref renderer, which brings it up in @ref init once the
     * passes exist (the templates are built against the per-frame layouts
     * those passes own) and takes it down in @ref quit after the passes and
     * before the device. One template per built-in type (shaders, layouts,
     * the pipeline-variant cache) and one built-in instance of each; the
     * standard template is also kept here, so @ref create_standard_material
     * hands every extra PBR instance the same one and
     * @ref set_environment reaches every live standard instance through the
     * template's instance registry. Main-thread only, like the renderer.
     */
    struct ALPHA_API material_library
    {
        material_library();
        // Out-of-line so the std::unique_ptr members' destructors are only
        // instantiated where the material types are complete.
        ~material_library();

        material_library(const material_library&) = delete;
        material_library& operator=(const material_library&) = delete;

        /**
         * @brief Builds every built-in template and instance on @p device.
         *
         * The 3D templates reserve slot 0 for @p scene_frame_layout (the
         * scene pass's per-frame group), the ui template for
         * @p ui_frame_layout (the UI pass's pixel-space projection).
         */
        void
        init(gpu::device& device, gpu::bind_group_layout scene_frame_layout, gpu::bind_group_layout ui_frame_layout);

        /**
         * @brief Releases every instance, then the standard template (the
         *        other templates go with their last instance). Call before
         *        the device is torn down.
         */
        void quit();

        /**
         * @brief Registers a game-defined material template, drawn in the
         *        scene passes, and returns it.
         *
         * The library fills in what belongs to the renderer when the
         * descriptor leaves it unset: the scene pass's per-frame layout at
         * slot 0 and the draw-data group at slot 1, and, for a descriptor
         * that names a @c required_vertex_format but no vertex layout, the
         * layout of that format (@ref material_vertex_layout). The
         * template's pre-warm list is compiled at once
         * (@ref material_template::prewarm). A template that declares the
         * environment's @c float4 parameter and its three texture slots
         * (assets::material_graph_environment) has the scene's environment
         * bound on its instances (@ref set_environment), as a material
         * graph's has, and its shaders light through it as
         * @c shaders/include/material_graph.hlsli does.
         *
         * @return The template, or null — with the reason logged — when the
         *         descriptor is invalid (@ref validate_material_template), a
         *         template of that name is registered already, its shaders
         *         do not compile, or the library is not initialised.
         */
        std::shared_ptr<material_template> register_template(material_template_descriptor descriptor);

        /**
         * @brief Registers the material template the material graph at
         *        @p graph_path generates (assets/material_graph.hpp) and
         *        returns it, or the template registered from that graph
         *        already.
         *
         * @p graph_path is the graph's path under the content's @c shaders/
         * directory, ending in @c .matgraph.json, in any spelling of it
         * (@c game/../game/rust.matgraph.json registers
         * @c game/rust.matgraph.json once). The template
         * (@ref material_graph_template) is named after the graph's @c name
         * and declares its parameters, texture slots and keywords; its
         * shaders are the graph's generated source, which the shader library
         * serves as @c <path>.matgraph.hlsl, so a game's manifest of shader
         * variants lists them under that path. It
         * draws as the standard material does, over the same vertex
         * formats (with tangents, skinned and instanced variants) and
         * lights; its instances are plain @ref material s, which start with
         * the @c HAS_TANGENTS keyword set (clear it for a mesh without
         * tangents), take the parameters and textures the graph names, and
         * pick up the environment @ref set_environment applies, through
         * the environment's declarations the generator adds. In a tools
         * build an edit of the graph reloads its shaders, and an edit that
         * changes a parameter, a texture slot or a keyword (one added or
         * removed, a type, a default, a slot's dimension or keyword)
         * registers the template again in place before the next frame
         * records (@ref apply_graph_edits): its live instances take the new
         * declarations, keeping their values, textures and keywords where
         * the edit keeps them (material_template::redeclare). The
         * template's name stays the one it was registered with.
         *
         * @return The template, or null — with the reason logged — when the
         *         graph cannot be read or does not generate, another
         *         template has its name, its shaders do not compile, or the
         *         library is not initialised.
         */
        std::shared_ptr<material_template> register_graph(std::string_view graph_path);

        /** @brief Whether @ref init has brought the library up on a device that @ref quit has not taken it from. */
        bool is_initialized() const noexcept
        {
            return m_device != nullptr;
        }

        /** @brief The registered template named @p name, or null. */
        std::shared_ptr<material_template> find_template(std::string_view name) const;

        /** @brief The names of every registered template, sorted. */
        std::vector<std::string> template_names() const;

        /**
         * @brief A new instance of the template named @p template_name,
         *        owned by the caller: the template's own instance type
         *        (@c phong_material for @c "phong", ...), or a plain
         *        @ref material for a game-defined template, at the
         *        template's defaults. A standard instance, and an instance
         *        of a template that declares the environment's parameter
         *        and texture slots (assets::material_graph_environment), as
         *        a material graph's does, picks up the current environment.
         *        Null when no such template is registered. The instance must
         *        not outlive the library.
         */
        std::unique_ptr<material> create_material(std::string_view template_name);

        /**
         * @brief @ref create_material as the instance type @p T, or null when
         *        the template makes another type.
         */
        template<typename T>
        std::unique_ptr<T> create_material_as(std::string_view template_name)
        {
            std::unique_ptr<material> instance = create_material(template_name);
            if (dynamic_cast<T*>(instance.get()) == nullptr)
            {
                return nullptr;
            }
            return std::unique_ptr<T>{static_cast<T*>(instance.release())};
        }

        /**
         * @brief @ref create_material, shared: the @c std::shared_ptr is made
         *        here, in the engine, so its control block is the engine's
         *        code. A game module library hands a scene shared materials
         *        made this way: one it makes itself (@c std::make_shared, or
         *        from a @c std::unique_ptr) has a control block of the
         *        library's code, which a reload refuses to unload
         *        (@c runtime::code_left_in_image).
         */
        std::shared_ptr<material> create_shared_material(std::string_view template_name);

        /**
         * @brief @ref create_shared_material as the instance type @p T, or
         *        null when the template makes another type; the cast shares
         *        the engine's control block.
         */
        template<typename T>
        std::shared_ptr<T> create_shared_material_as(std::string_view template_name)
        {
            return std::dynamic_pointer_cast<T>(create_shared_material(template_name));
        }

        /** @brief Built-in unlit 3D scene material. */
        basic_material& get_basic_material();

        /**
         * @brief Built-in unlit instanced material fronted by
         *        @ref instanced_mesh.
         *
         * Shares the scene per-frame layout (camera at slot 0); its
         * per-draw slot reads the per-instance transform / colour storage
         * buffer the @ref instanced_mesh renderable builds.
         */
        instanced_material& get_instanced_material();

        /** @brief Built-in Blinn-Phong lit 3D scene material. */
        phong_material& get_phong_material();

        /** @brief Built-in PBR metallic-roughness lit 3D scene material. */
        standard_material& get_standard_material();

        /**
         * @brief Creates a fresh @ref standard_material instance of the
         *        shared standard template, owned by the caller.
         *
         * Use this when a scene needs several PBR surfaces with different
         * parameters (a material grid, distinct objects) rather than the
         * single shared @ref get_standard_material. Every instance shares
         * the one template (see @ref get_standard_material_template):
         * N materials cost one set of shaders and layouts, and only
         * instances whose keywords or base params differ draw through a
         * different pipeline variant. When @p environment is set it is
         * applied to the new material so it picks up image-based ambient
         * immediately; the renderer passes the scene's current environment
         * (see @ref renderer::create_standard_material). The returned
         * material must not outlive the library.
         */
        std::unique_ptr<standard_material> create_standard_material(const environment_probe* environment);

        /**
         * @brief The template every @ref standard_material shares, built
         *        in @ref init over the scene pass's per-frame layout.
         *
         * Exposed so game code can construct instances directly; prefer
         * @ref create_standard_material, which also applies the current
         * environment.
         */
        const std::shared_ptr<material_template>& get_standard_material_template() const;

        /**
         * @brief Points every live @ref standard_material instance — the
         *        built-in one and each one made by
         *        @ref create_standard_material, whenever it was created —
         *        and every instance of a template that declares the
         *        environment's parameter and texture slots
         *        (assets::material_graph_environment), every material
         *        graph's among them, at @p environment, or back to flat
         *        ambient for @c nullptr.
         */
        void set_environment(const environment_probe* environment);

        /**
         * @brief Registers again, in place, the template of every material
         *        graph whose edit changed its declarations since the last
         *        call (@ref register_graph), and logs each: the shader library
         *        then serves the edit's source, the template takes its
         *        declarations (material_template::redeclare) and its live
         *        instances are carried over to them and the environment, and
         *        its pre-warm list compiles again. An edit the template cannot
         *        take is logged as an error, and the template keeps the last
         *        declarations it took. The renderer calls it once per frame,
         *        with the frame open and before any pass records.
         */
        void apply_graph_edits();

        /**
         * @brief Lets every standard material that samples shared texture
         *        assets rebuild its bind group when an asset's texture was
         *        replaced (an asynchronous load resolved, or a debug hot
         *        reload swapped it). The renderer calls it once per frame,
         *        with the frame open and before any pass records.
         */
        void refresh_texture_assets();

        /** @brief Built-in unlit point-cloud material (point topology). */
        point_cloud_material& get_point_cloud_material();

        /** @brief Built-in unlit line material (line topology). */
        line_material& get_line_material();

        /**
         * @brief Built-in line material for debug drawing — line topology
         *        with depth testing disabled.
         *
         * Shares the scene per-frame layout (camera at slot 0) with
         * @ref get_line_material, but draws depth-less so the on-top debug
         * lines always read on top in the depth-less debug pass (see
         * @ref debug_draw::line_batches).
         */
        line_material& get_debug_line_material();

        /**
         * @brief Creates a line material on the built-in line template,
         *        owned by the caller: depth tested and written, or with
         *        neither when @p depth_tested is false (see
         *        @ref line_material). It shares the template's pipeline
         *        cache. Valid between @ref init and @ref quit; the returned
         *        material must not outlive the library.
         */
        std::unique_ptr<line_material> create_line_material(bool depth_tested);

        /**
         * @brief Built-in analytic infinite-grid material (the CAD-style
         *        ground grid) at the default fade distance.
         *
         * Shares the scene per-frame layout (camera at slot 0). The
         * @ref debug_draw::infinite_grid renderable builds its own material
         * through @ref create_grid_material so its fade distance is
         * honoured; this shared one serves callers that want the default.
         */
        grid_material& get_grid_material();

        /**
         * @brief Creates a @ref grid_material bound to the scene pass's
         *        per-frame layout that fades out @p fade_distance world
         *        units from the camera, owned by the caller.
         *
         * The fade distance is baked into the grid template's fragment
         * shader as a define, so the material comes with a grid
         * template of its own (@ref grid_material::create_template),
         * which it keeps alive; repeat compiles of a distance are served
         * from the SPIR-V cache. Valid between @ref init and @ref quit;
         * the returned material must not outlive the library.
         */
        std::unique_ptr<grid_material> create_grid_material(float fade_distance);

        /** @brief Built-in 2D overlay material (@ref ui_shading::color). */
        ui_material& get_ui_material();

        /**
         * @brief Built-in 2D overlay material for distance-field text
         *        (@ref ui_shading::distance_field), what a @c ui::label
         *        draws with.
         */
        ui_material& get_ui_text_material();

    private:
        using instance_factory = std::function<std::unique_ptr<material>(std::shared_ptr<material_template>)>;

        // One registered template and how its instances are made; for a
        // material graph's, the graph's path and what the graph generates
        // that the template matches: the declarations it registered with
        // and the source the shader library last served, and an edit whose
        // declarations differ, which @ref apply_graph_edits registers the
        // template again with. @c environment is set for a template that
        // declares the environment's parameter and texture slots
        // (assets::material_graph_environment), as every graph's does,
        // whose instances take the environment through them.
        struct registered_template
        {
            std::shared_ptr<material_template> tmpl;
            instance_factory create;
            std::string graph;
            std::shared_ptr<assets::material_graph_shader> generated;
            std::shared_ptr<std::optional<assets::material_graph_shader>> pending;
            bool environment{false};
        };

        // Registers @p tmpl under its name; false when the name is taken.
        bool add_template(std::shared_ptr<material_template> tmpl, instance_factory create, std::string graph = {});

        // The shader library's generator of a material graph's source, the
        // graph at @p graph_path with the text @p text: for a registered
        // graph, @ref reload_material_graph_source, which serves an edit
        // whose declarations differ from its template's as the last source
        // that matches and keeps it for @ref apply_graph_edits. Throws,
        // naming the graph, when it does not generate.
        std::string generate_graph_source(std::string_view graph_path, std::string_view text);

        // Binds @p environment (or none) to an instance of a material
        // graph's template, through the environment's declarations.
        void apply_graph_environment(material& instance, const environment_probe* environment) const;

        gpu::device* m_device{nullptr};
        gpu::bind_group_layout m_scene_frame_layout{};

        // The environment set_environment last applied, which a standard
        // instance, or a material graph's, made by create_material picks
        // up.
        const environment_probe* m_environment{nullptr};

        // Every registered template, by name. Declared before the
        // instances, so it outlives them; quit releases it last.
        std::map<std::string, registered_template, std::less<>> m_templates;

        // The standard material's shared template: shaders, layouts and
        // the pipeline-variant cache every @ref standard_material
        // instance draws through. Declared first so it is released after
        // the instances; @ref quit releases it last, explicitly.
        std::shared_ptr<material_template> m_standard_template;

        // The line template the built-in line instances and
        // @ref create_line_material share, held and released like the
        // standard one.
        std::shared_ptr<material_template> m_line_template;

        // The built-in instances, released in reverse order by @ref quit.
        // Each keeps its template alive; the scene lines and the
        // depth-disabled debug lines are two instances of one line
        // template, bound to two pipeline variants.
        std::unique_ptr<basic_material> m_basic_material;
        std::unique_ptr<instanced_material> m_instanced_material;
        std::unique_ptr<phong_material> m_phong_material;
        std::unique_ptr<standard_material> m_standard_material;
        // The lit materials' look-up tables, built before the templates and
        // released after them.
        std::unique_ptr<shading_tables> m_shading_tables;
        std::unique_ptr<point_cloud_material> m_point_cloud_material;
        std::unique_ptr<line_material> m_line_material;
        std::unique_ptr<line_material> m_debug_line_material;
        // Analytic infinite-grid material at the default fade distance.
        // debug_draw::infinite_grid builds its own through
        // create_grid_material, on a template made like this one's.
        std::unique_ptr<grid_material> m_grid_material;
        std::unique_ptr<ui_material> m_ui_material;
        std::unique_ptr<ui_material> m_ui_text_material;
    };
} // namespace rendering_engine
