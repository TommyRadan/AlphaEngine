// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scene_assets.hpp
 * @brief How a scene file names the assets its components draw with — mesh
 *        references and material descriptions — and how a load turns them
 *        back into live assets through the asset cache.
 */

#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <core/export.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>

namespace assets
{
    struct asset_database;
    struct material_graph_shader;
} // namespace assets

namespace core
{
    struct guid;
} // namespace core

namespace rendering_engine
{
    struct asset_cache;
    struct material;
    struct material_library;
    struct material_template;
    struct mesh_asset;
    struct renderer;
} // namespace rendering_engine

namespace runtime
{
    /**
     * @brief How a scene file names the file a VFS canonical key
     *        (@c core::vfs::canonical_key) identifies: the mount-relative
     *        path that reaches it (see @c core::vfs::virtual_path), so the
     *        file does not depend on where the content root sits on the
     *        machine that saved it, or the key itself when no mount holds it.
     */
    ALPHA_API std::string file_reference(const std::string& canonical_key);

    /**
     * @brief The file inside the asset reference @p reference: the path
     *        between @c "gltf:" and the last @c '#' of a model's mesh
     *        reference, otherwise the whole reference.
     */
    ALPHA_API std::string_view referenced_file(std::string_view reference);

    /**
     * @brief The GUID of the file @p reference names (see
     *        @ref referenced_file) in @p database, or @c std::nullopt when
     *        the database has no asset at that path (a procedural mesh's
     *        key, a file outside the content root).
     */
    ALPHA_API std::optional<core::guid> referenced_guid(const assets::asset_database& database,
                                                        std::string_view reference);

    /**
     * @brief @p reference with its file replaced by the path the asset
     *        @p id has now in @p database, so a reference saved before the
     *        file was renamed or moved names it again; @p reference itself
     *        when the database does not know @p id.
     */
    ALPHA_API std::string
    retarget_reference(const assets::asset_database& database, std::string_view reference, const core::guid& id);

    /**
     * @brief The reference a scene file stores for @p mesh, or an empty
     *        string for an asset the cache never keyed.
     *
     * The asset's cache key (@ref rendering_engine::mesh_asset::key), except
     * that the file inside an imported model's key —
     * @c "gltf:<canonical path>#mesh<i>/prim<j>" — is re-spelled through
     * @ref file_reference (@c "gltf:models/duck.glb#mesh0/prim0").
     */
    ALPHA_API std::string mesh_reference(const rendering_engine::mesh_asset& mesh);

    /**
     * @brief The mesh @p reference names, or @c nullptr (with a warning)
     *        when it cannot be found or rebuilt.
     *
     * A mesh still alive in the asset cache is shared. Otherwise a
     * @c "gltf:" reference imports its file (held for the rest of the scene
     * load, see @c keep_alive_while_loading, so its other meshes resolve from
     * the same import), any other reference goes to the resolver
     * registered for the longest matching prefix
     * (@ref register_mesh_resolver), and a procedural shape's key that no
     * resolver rebuilt is generated again from the parameters it spells
     * (@c assets::mesh_generators::generate_from_cache_key). Looks in, and imports into, @p cache.
     * Main-thread-only; needs the cache's device to be up.
     */
    ALPHA_API std::shared_ptr<rendering_engine::mesh_asset> resolve_mesh_reference(rendering_engine::asset_cache& cache,
                                                                                   const std::string& reference);

    /** @brief Rebuilds the mesh a reference names; returns @c nullptr when it cannot. */
    using mesh_resolver = std::function<std::shared_ptr<rendering_engine::mesh_asset>(const std::string& reference)>;

    /**
     * @brief Teaches @ref resolve_mesh_reference to rebuild the meshes whose
     *        reference starts with @p prefix — procedural geometry cached
     *        under a structural key, typically — when the cache no longer
     *        holds them. Replaces a resolver registered for the same prefix.
     */
    ALPHA_API void register_mesh_resolver(std::string prefix, mesh_resolver resolver);

    /**
     * @brief Everything that makes one @ref rendering_engine::standard_material,
     *        as data: the shared parameter surface, the PBR values and the
     *        maps as VFS paths (empty for none).
     *
     * Colours are linear RGBA floats in [0, 1]; the material stores them as
     * 8-bit channels. Maps are decoded in the colour space their slot
     * implies (albedo and emissive sRGB, the others linear).
     */
    struct ALPHA_API standard_material_description
    {
        rendering_engine::material_params params{};
        core::math::vec4 base_color{1.0f, 1.0f, 1.0f, 1.0f};
        float metalness{0.0f};
        float roughness{1.0f};
        core::math::vec4 emissive{0.0f, 0.0f, 0.0f, 1.0f};
        float emissive_intensity{1.0f};
        float occlusion_strength{1.0f};
        float ibl_intensity{1.0f};
        // The dielectric specular: index of refraction, specular factor and
        // the linear specular colour (rendering_engine::standard_material::set_ior).
        float ior{1.5f};
        float specular_factor{1.0f};
        core::math::vec3 specular_color{1.0f, 1.0f, 1.0f};
        // The clear coat's factor and roughness, none by default
        // (rendering_engine::standard_material::set_clearcoat_factor).
        float clearcoat_factor{0.0f};
        float clearcoat_roughness{0.0f};
        // The sheen's linear colour and roughness, none by default
        // (rendering_engine::standard_material::set_sheen_color).
        core::math::vec3 sheen_color{0.0f, 0.0f, 0.0f};
        float sheen_roughness{0.0f};
        // The anisotropy's strength and its rotation in radians, none by
        // default (rendering_engine::standard_material::set_anisotropy_strength).
        float anisotropy_strength{0.0f};
        float anisotropy_rotation{0.0f};
        // The scattering profile's colour and radius, none by default
        // (rendering_engine::standard_material::set_subsurface_color).
        core::math::vec3 subsurface_color{0.0f, 0.0f, 0.0f};
        float subsurface_radius{0.0f};
        // The transmission, none by default
        // (rendering_engine::standard_material::set_transmission_factor),
        // the volume under it, a thin wall by default, with its attenuation
        // distance, 0 for none, and linear attenuation colour
        // (set_thickness), and the diffuse transmission, none by default,
        // with its linear colour (set_diffuse_transmission_factor).
        float transmission_factor{0.0f};
        float thickness{0.0f};
        float attenuation_distance{0.0f};
        core::math::vec3 attenuation_color{1.0f, 1.0f, 1.0f};
        float diffuse_transmission_factor{0.0f};
        core::math::vec3 diffuse_transmission_color{1.0f, 1.0f, 1.0f};
        bool tangents{true};
        bool skinned{false};
        // Whether the material draws an instanced mesh, each instance placed
        // by its own record (rendering_engine::standard_material::set_instanced);
        // set by the code that draws one, never read from a scene file.
        bool instanced{false};
        std::string albedo_map;
        std::string normal_map;
        std::string metalness_map;
        std::string roughness_map;
        std::string occlusion_map;
        std::string orm_map;
        std::string emissive_map;
        std::string specular_map;
        std::string specular_color_map;
        std::string clearcoat_map;
        std::string clearcoat_roughness_map;
        std::string clearcoat_normal_map;
        std::string sheen_color_map;
        std::string sheen_roughness_map;
        std::string anisotropy_map;
        std::string transmission_map;
        std::string thickness_map;
        std::string diffuse_transmission_map;
        std::string diffuse_transmission_color_map;
    };

    /**
     * @brief The standard material @p description describes: a live one made
     *        from an identical description is shared, otherwise a new one is
     *        built (a map that fails to load is warned about and left
     *        unbound). Freed when the last holder lets go.
     *
     * A new one is made by @p renderer, which must be up. Its maps are the
     * shared textures @p cache loads (so in cooked content the cooked
     * textures, see assets/cook.hpp) when a cache is given, else images
     * decoded for this material alone. A shared material
     * is one object: changing it at runtime changes it for every holder, as
     * with any shared asset.
     */
    ALPHA_API std::shared_ptr<rendering_engine::material>
    acquire_standard_material(rendering_engine::renderer& renderer,
                              const standard_material_description& description,
                              rendering_engine::asset_cache* cache = nullptr);

    /**
     * @brief The description @p material was built from by
     *        @ref acquire_standard_material, or @c nullptr for a material
     *        made any other way (whose colours, scalars and maps cannot be
     *        read back).
     */
    ALPHA_API const standard_material_description*
    find_material_description(const rendering_engine::material& material);

    /**
     * @brief The content path a scene file and a script name the material
     *        graph @p reference names by: @c shaders/ and the graph's path
     *        under it, spelled as the material library registers it
     *        (@c rendering_engine::material_graph_path), so every spelling of
     *        one graph names it once; empty when @p reference is no
     *        @c .matgraph.json under the content's @c shaders/.
     */
    ALPHA_API std::string material_graph_reference(std::string_view reference);

    /**
     * @brief What the material graph at the content path @p reference
     *        generates (assets/material_graph.hpp: its template's name and
     *        declarations), read through the VFS; null, with a warning, when
     *        @p reference names no graph (@ref material_graph_reference), its
     *        file cannot be read or it does not generate. The result is kept
     *        while the file holds the same text, so a scene that names one
     *        graph on many meshes generates it once.
     */
    ALPHA_API std::shared_ptr<const assets::material_graph_shader> load_material_graph(std::string_view reference);

    /**
     * @brief The template of the material graph @p reference names, its
     *        content path (@c shaders/<path>.matgraph.json) or its GUID in
     *        @p database, which @p materials registers the first time
     *        (@c material_library::register_graph) and hands back from then
     *        on; null, with the reason in @p error, when @p reference names
     *        no graph or the template does not register.
     */
    ALPHA_API std::shared_ptr<rendering_engine::material_template>
    register_material_graph(rendering_engine::material_library& materials,
                            std::string_view reference,
                            const assets::asset_database* database,
                            std::string& error);

    /**
     * @brief Everything that makes one instance of a material graph's
     *        template (assets/material_graph.hpp), as data: the graph, the
     *        shared parameter surface, and the values the instance gives the
     *        graph's parameters, texture slots and keywords of its own.
     *
     * A scene file names it as the material type @c "graph": its fields are
     * @c graph (the graph's content path, or its GUID beside it), the
     * instance's @c alpha_test and @c tangents keywords, the render state
     * (@c transparent, @c double_sided, @c blending, @c wireframe,
     * @c depth_test, @c depth_write, @c fog, @c order_independent, @c translucent_shadow), then one field for each
     * declaration of the graph: a parameter as a number or a @c vec2 to
     * @c vec4 by its width, a 2D texture slot as a texture reference, decoded
     * in the colour space its meta names (sRGB without one), and a keyword of
     * the graph's own as a boolean. A declaration the file leaves out is at
     * the graph's default (a slot unbound, a keyword off). The environment's
     * declarations, which the renderer binds, a cube slot and a declaration
     * named like one of the type's own fields have no field.
     */
    struct graph_material_description
    {
        /** @brief The graph's content path, as @ref material_graph_reference spells it. */
        std::string graph;
        /** @brief What @ref graph declares (@ref load_material_graph), or null before it names a graph. */
        std::shared_ptr<const assets::material_graph_shader> declarations;
        rendering_engine::material_params params{};
        /** @brief Whether the instance is cut out by its opacity (@c ALPHA_TEST); naming a graph sets the graph's. */
        bool alpha_test{false};
        /** @brief Whether the instance draws a mesh with tangents (@c HAS_TANGENTS), as a graph's instances start. */
        bool tangents{true};
        /** @brief The parameters given a value, by name, in their leading components. */
        std::map<std::string, core::math::vec4, std::less<>> parameters;
        /** @brief The texture slots given a texture, by name: its VFS path. */
        std::map<std::string, std::string, std::less<>> textures;
        /** @brief The graph's own keywords given a value, by name. */
        std::map<std::string, bool, std::less<>> keywords;
    };

    /**
     * @brief Points @p description at the material graph @p reference names
     *        (its content path; @ref material_graph_reference), with what the
     *        graph declares and its @c alpha_test; false, leaving
     *        @p description as it was, when the graph does not load
     *        (@ref load_material_graph).
     */
    ALPHA_API bool set_material_graph(graph_material_description& description, std::string_view reference);

    /**
     * @brief The instance of a material graph's template @p description
     *        describes, as @ref acquire_standard_material gives a standard
     *        material: a live one made from an identical description is
     *        shared, otherwise @p renderer's material library makes one,
     *        registering the graph's template the first time
     *        (@ref register_material_graph). Its textures are the shared
     *        ones @p cache loads, in the colour space each texture's meta in
     *        @p database names (sRGB without one); with no cache they are
     *        left unbound, with a warning. Null, with a warning, when the
     *        graph's template does not register.
     */
    ALPHA_API std::shared_ptr<rendering_engine::material>
    acquire_graph_material(rendering_engine::renderer& renderer,
                           const graph_material_description& description,
                           rendering_engine::asset_cache* cache = nullptr,
                           const assets::asset_database* database = nullptr);

    /**
     * @brief The description @p material was built from by
     *        @ref acquire_graph_material, or @c nullptr for a material made
     *        any other way.
     */
    ALPHA_API const graph_material_description*
    find_graph_material_description(const rendering_engine::material& material);
} // namespace runtime
