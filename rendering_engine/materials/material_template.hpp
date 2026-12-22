// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file material_template.hpp
 * @brief One material *type*: its shaders, vertex and bind-group layouts,
 *        and the cache of pipeline variants its instances draw with.
 *
 * A @ref material_template is built once per material type and shared
 * by every @ref material instance of that type: the renderer's material
 * library builds one standard, one phong, ... template in
 * @c material_library::init, and a game registers its own types there
 * (@c material_library::register_template) from a descriptor naming its
 * shaders, vertex format, named parameters, texture slots, keywords and
 * default render state. It owns no per-instance state: an instance
 * carries its own parameter block, textures and per-material bind group
 * and points at the template for everything else.
 *
 * @section material_binding_model The binding model of a material shader
 *
 * A material pipeline of the scene passes reads, by group:
 *   - group 0, the scene pass's per-frame group: the view
 *     (@c include/per_frame.hlsli, @c u_frame), the lights
 *     (@c include/lights.hlsli), the shadows (@c include/shadows.hlsli)
 *     and the light clusters (@c include/light_clusters.hlsli);
 *   - group 1, the draw-data group, and the push-constant draw index:
 *     the draw's model, normal and previous model matrices and, for a
 *     skinned draw, its joint palettes (@c include/per_draw.hlsli,
 *     @c u_draw);
 *   - group 2, the instance's per-material group: for a template that
 *     declares parameters and texture slots, the block and textures
 *     @c include/per_material.hlsli reads through @c material_param and
 *     @c material_texture_2d / @c material_texture_cube (see
 *     material_parameters.hpp, whose file comment says why a shader
 *     names them only through those macros).
 * A template that draws by index (@ref material_template::draws_by_index,
 * the built-in @c standard and any template that declares parameters or
 * textures, on a device with the bindless tier) binds at
 * group 2 instead the template's table of instance records, and at group 3
 * the device's bindless tables: its shaders, compiled with
 * @c AE_MATERIAL_BY_INDEX, read the record at the draw's material slot
 * (handed from the vertex to the fragment stage through
 * @c AE_MATERIAL_SLOT_VARYING, @c ae_material_vertex and
 * @c ae_material_fragment)
 * and sample its maps through the bindless indices the record holds.
 * A game-defined shader includes the headers of the parts it reads, the
 * way the built-in ones do; its vertex inputs are the locations of
 * @ref material_vertex_layout.
 *
 * Pipelines are built lazily, keyed by @ref pipeline_variant_key. The
 * first instance to need a given (keyword set, fixed-function state)
 * compiles the shaders for that keyword set (shader modules are cached
 * per keyword mask, so two variants that differ only in blend or depth
 * state share one SPIR-V pair) and creates the pipeline; every later
 * instance with the same key gets the same handle. N instances of one
 * template with the same key therefore cost one pipeline, and a scene
 * of many standard materials sorts down to a handful of pipeline
 * switches.
 *
 * The modules are created through @ref gpu::create_library_shader_module,
 * so in a tools build an edit of a template's shader (or of an include it
 * reads) is swapped in behind the cached module handles and every variant
 * built from them is rebuilt in place (see shader_hot_reload.hpp); the
 * cache and the handles instances hold stay valid.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <assets/vertex.hpp>
#include <core/export.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/materials/material_parameters.hpp>
#include <rendering_engine/materials/material_records.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }

    struct material;
    struct material_template;

    // Everything a material type declares up front. The template copies
    // it and derives the rest (layouts, strides) at construction.
    struct material_template_descriptor
    {
        // Sentinel for @ref tangent_location: the slot-0 layout carries
        // no optional tangent channel.
        static constexpr uint32_t no_tangent_location = UINT32_MAX;

        // Label for log lines.
        std::string name;

        // The two stages by shader-library path (see shaders/materials/)
        // plus the defines every variant of this template is compiled
        // with; the keyword defines are appended per variant.
        gpu::shader_variant vertex_shader;
        gpu::shader_variant fragment_shader;

        // Vertex buffer slots in declaration order. Slot 0 is the
        // per-vertex geometry stream every renderable binds; a per-
        // instance stream, if any, follows.
        std::vector<gpu::vertex_buffer_layout> vertex_layouts;

        // Whether the template draws a fullscreen triangle from the vertex
        // index alone, outside the scene's passes (a light function, which
        // a layer of the light-function atlas is drawn with): it names no
        // vertex format or layout, binds no per-frame group (its
        // @ref draw_layout takes slot 0) and never draws by index.
        bool fullscreen{false};

        // The record layout the slot-0 attributes read (see
        // @ref vertex_format), and the layout a variant without the
        // @c has_tangents keyword reads instead. Both @c custom when the
        // material declares none.
        assets::vertex_format required_vertex_format{assets::vertex_format::custom};
        assets::vertex_format vertex_format_without_tangents{assets::vertex_format::custom};

        // Attribute location of the optional tangent channel in slot 0.
        // A variant built without @ref material_keyword::has_tangents
        // drops this attribute from its layout (and reports
        // @ref vertex_format_without_tangents) so a tangent-less record
        // binds without any fetch running past the vertex.
        uint32_t tangent_location{no_tangent_location};

        // Per-draw bind-group layout (the slot after the per-frame group,
        // if any): the draw-data group (@ref draw_data_layout_descriptor)
        // for every 3D template, a UI quad group's texture for the ui one.
        gpu::bind_group_layout_descriptor draw_layout;

        // Skinning support. A template that can skin lists the slot-0
        // attributes a variant with @ref material_keyword::skinned appends
        // (the joint indices and weights) and the record that variant
        // reads; the palettes come with the draw-data group. Leave
        // @ref skin_attributes empty for a template that cannot skin: the
        // keyword then changes nothing but the shader defines.
        std::vector<gpu::vertex_attribute> skin_attributes;
        assets::vertex_format skinned_vertex_format{assets::vertex_format::custom};

        // Instancing support. A template that can draw instanced geometry
        // names the per-instance stream a variant with
        // @ref material_keyword::instanced reads after the geometry: the
        // layout of @c mesh_instance (a model matrix and a tint), stepped
        // once per instance. Leave its attributes empty for a template
        // that cannot: the keyword then changes nothing but the defines.
        gpu::vertex_buffer_layout instance_layout{};

        // The pass-owned per-frame layout bound at slot 0, or an invalid
        // handle for materials without one (the per-draw group then
        // takes slot 0).
        gpu::bind_group_layout frame_layout{};

        // Per-material (trailing) bind-group layout: the instance's
        // parameter block and sampled maps, for a template whose instance
        // type builds that group itself (the built-in ones). Leave it
        // empty for a template that declares @ref parameters or
        // @ref textures, whose layout is derived from them, and for one
        // with no per-instance GPU resources.
        gpu::bind_group_layout_descriptor material_layout;

        // The named parameters every instance carries, in the order of the
        // block the shaders read through @c material_param (see
        // material_parameters.hpp); each instance owns their values,
        // starting at the defaults, and writes them by name.
        std::vector<material_parameter> parameters;

        // The textures every instance binds by name, read through
        // @c material_texture_2d / @c material_texture_cube.
        std::vector<material_texture_slot> textures;

        // Keywords of the template's own, beside the engine's
        // (@ref material_keyword): each becomes a @c #define, under its
        // own name, in the variants of an instance that sets it
        // (@ref material::set_keyword), so a game-defined template has a
        // permutation space of its own.
        std::vector<std::string> keywords;

        // The fixed-function state a new instance of the template starts
        // with (the plain @ref material constructor).
        material_params default_params{};

        // Keyword sets, by name, whose pipelines the template compiles as
        // soon as it is registered with the material library, at the
        // default params, instead of when a draw first needs them; the
        // set with no keyword is always compiled. The pipelines compile on
        // the device's job pool for every attachment set of its pre-warm
        // list (@c gpu::device::prewarm_attachment_formats).
        std::vector<std::vector<std::string>> prewarm;

        // How the material library makes an instance of the template
        // (@c material_library::create_material). Empty makes a plain
        // @ref material, which manages the declared parameters and
        // textures; a built-in template makes its own instance type.
        std::function<std::unique_ptr<material>(std::shared_ptr<material_template>)> create_instance;

        gpu::primitive_topology topology{gpu::primitive_topology::triangles};

        // The size of an instance's record, a multiple of 16, for a
        // template that draws by index; 0 for one that does not (a template
        // that declares @ref parameters or @ref textures gets
        // @c material_record_size of them when it leaves it 0). Where the
        // device has the bindless tier (@c gpu::device_features::bindless)
        // and the template a per-frame layout, the template then keeps
        // every instance's record (its parameters and the bindless indices
        // of its textures, laid out as the template's shaders read them)
        // in one table, and its variants read the record of the draw's
        // material slot (@c u_draw_material_slot) through the
        // @c AE_MATERIAL_BY_INDEX define instead of an instance's group:
        // see @ref draws_by_index.
        std::size_t material_record_size{0};

        // Whether the template's fragment stage, compiled with
        // @c AE_SURFACE_PREPASS, writes the surface target
        // (passes/surface_target.hpp: its normal and roughness) for its
        // depth pre-pass twin while the pre-pass draws that target
        // (@c pipeline_variant_key::surface): @c standard and the material
        // graphs. A template without one is drawn depth-only there,
        // leaving no surface where it covers.
        bool surface_prepass{false};

        // Whether the template's fragment stage, compiled with
        // @c AE_SURFACE_CAPTURE, writes a surface card's capture into the
        // surface cache (lighting/surface_cache.hpp: albedo, normal, depth
        // and emission; @c pipeline_variant_key::capture): @c standard and
        // the material graphs. A template without one is left out of the
        // cache.
        bool surface_capture{false};

        // Whether the depth pre-pass may lay this template's opaque
        // surfaces down through their vertex stage alone (see
        // @ref material::draws_in_depth_prepass). Clear it for a template
        // whose fragment stage decides coverage or depth itself — a
        // @c discard, an alpha test, a @c gl_FragDepth write — since a
        // depth-only pipeline has no fragment stage to run it: the
        // pre-pass then skips its draws, and the scene pass draws them
        // with their ordinary depth-tested, depth-writing variant.
        bool depth_prepass{true};

        // Whether every instance of the template reads the copy of the
        // opaque scene colour and the depth behind it
        // (passes/scene_color_copy.hpp, include/scene_color_copy.hlsli), as
        // a variant with the @c USE_TRANSMISSION keyword does (see
        // @ref material::reads_scene_color): water, which sees through to
        // what lies under it. A transparent instance reads it from the
        // transparent queue, which the copy does not hold.
        bool reads_scene_color{false};

        // Whether the template's vertex shader also builds as the mesh
        // stage of a mesh pipeline (an @c ms_main, compiled with
        // @c AE_MESH_SHADER; the lit surfaces' include/lit_vertex.hlsli
        // has one), which the scene pass draws the clusters the GPU culling
        // kept through on a device with mesh shaders
        // (@ref material::draws_meshes). Its opaque variants of the
        // standard records (without skinning or instancing) qualify.
        bool mesh_stage{false};

        // Whether the template's fragment stage writes the order-independent
        // transparency targets under the @c ORDER_INDEPENDENT keyword
        // (@ref material_keyword::order_independent), through
        // @c shaders/include/order_independent.hlsli: its @c ps_main returns
        // @c ae_fragment_output, built by @c ae_fragment_result from the
        // surface's colour, opacity and @c SV_Position. Left clear, an
        // instance that asks for order-independent transparency stays in
        // the sorted transparent queue (@ref material_template::order_independent).
        bool order_independent{false};

        // Whether a transparent instance of the template may cast a
        // translucent shadow (@ref material_params::translucent_shadow):
        // its shadow caster (@ref shadow_caster), or without one the shadow
        // passes' own alpha-tested pipeline, which reads the standard
        // material's block, also compiles with @c AE_SHADOW_DITHER, where it
        // discards what does not cover the texel's dither threshold, and
        // with @c AE_SHADOW_COLOR, where its @c ps_main returns the
        // transmittance map's texel (@c shaders/include/translucent_shadow.hlsli).
        // Left clear, every instance casts opaque.
        bool translucent_shadow{false};

        // The shader the shadow passes cast an alpha-tested instance
        // (@c ALPHA_TEST) of the template with, by shader-library path,
        // with the defines every variant of it compiles with; an empty
        // path for a template without one, whose alpha-tested instances
        // cast through the shadow passes' own alpha-tested pipeline, which
        // reads the standard material's block. Its @c vs_main places the
        // caster through the shadow light block at group 0
        // (@c include/shadow_light.hlsli), from its draw record at group 1
        // or, compiled with @c INSTANCED, from its instance's record at
        // locations 6 to 9 of the per-instance stream at vertex slot 1,
        // and reads the position, texture coordinate and normal at
        // locations 0, 1 and 2; its @c ps_main discards what is cut out,
        // reading the instance's own group at group 2. It is compiled with
        // the template's declarations and the keywords
        // @ref material_template::shadow_caster_keywords keeps
        // (@ref material_template::shadow_caster_variant).
        gpu::shader_variant shadow_caster;
    };

    /** @brief The vertex input a material reads from one named vertex format. */
    struct material_vertex_input
    {
        // The slot-0 layout: every channel of the record, at location
        // 0, 1, 2, ... in the record's channel order (so for the formats
        // with a uv, the position at 0, the uv at 1, the normal at 2 and
        // the tangent at 3, as the built-in materials read them), with a
        // stride of 0 so each mesh binds it with its own.
        gpu::vertex_buffer_layout layout;

        // The tangent's location, or @c no_tangent_location for a record
        // without one, and the format a variant without the
        // @c HAS_TANGENTS keyword reads instead.
        uint32_t tangent_location{material_template_descriptor::no_tangent_location};
        assets::vertex_format without_tangents{assets::vertex_format::custom};
    };

    /**
     * @brief The vertex input for @p format, or nothing for @c custom and the
     *        skinned record (whose layout a template declares itself).
     */
    ALPHA_API std::optional<material_vertex_input> material_vertex_layout(assets::vertex_format format);

    /**
     * @brief Why @p descriptor cannot make a template, or nothing when it
     *        can: no name or shader, an invalid declaration
     *        (@ref validate_material_declarations), a hand-written
     *        per-material layout beside declared parameters or textures,
     *        or a pre-warm set naming an unknown keyword.
     */
    ALPHA_API std::optional<std::string> validate_material_template(const material_template_descriptor& descriptor);

    struct ALPHA_API material_template
    {
        // Creates the bind-group layouts on @p device; no shader is
        // compiled and no pipeline built until the first @ref pipeline
        // request. @p device must outlive the template.
        material_template(gpu::device& device, material_template_descriptor descriptor);
        ~material_template();

        material_template(const material_template&) = delete;
        material_template& operator=(const material_template&) = delete;

        gpu::device& device() const;
        const std::string& name() const;
        const material_template_descriptor& descriptor() const;

        // The pipeline for @p key: served from the cache, or compiled
        // (shader modules per keyword set) and created on first use. A
        // @c depth_only key builds the vertex stage of the same shader
        // set alone.
        gpu::pipeline pipeline(const pipeline_variant_key& key);

        // Whether @ref pipeline for @p key would be a cache hit.
        bool has_variant(const pipeline_variant_key& key) const;

        // Pipelines built so far / keyword sets compiled so far.
        std::size_t variant_count() const;
        std::size_t shader_set_count() const;

        // Whether the template builds mesh variants
        // (@ref pipeline_variant_key::mesh): it has a mesh stage
        // (@ref material_template_descriptor::mesh_stage) and a per-frame
        // slot, and the device has mesh shaders.
        bool mesh_variants() const;

        // Layouts and slots shared by every instance. The per-draw group
        // takes slot 1 when the template reserves slot 0 for the per-
        // frame group, else slot 0; the per-material group, when the
        // template has one, always follows the per-draw group.
        gpu::bind_group_layout per_draw_layout() const;
        gpu::bind_group_layout per_material_layout() const;
        bool has_frame_layout() const;
        bool has_material_layout() const;
        uint32_t per_draw_slot() const;
        uint32_t per_material_slot() const;

        // Whether the template draws by index: every variant binds, in
        // place of an instance's group, the template's record table
        // (@ref record_group, at @ref per_material_slot) and the device's
        // bindless group (at @c gpu::bindless_group), and reads the
        // record of the draw's material slot, so draws of different
        // instances that share a variant share every binding and one
        // indirect draw covers them. Instances keep their own group too,
        // for the passes that bind it (the alpha-tested shadow casters).
        bool draws_by_index() const noexcept
        {
            return m_records != nullptr;
        }

        // The group over the record table; invalid unless
        // @ref draws_by_index. It is replaced when the table grows.
        gpu::bind_group record_group() const noexcept
        {
            return m_record_group;
        }

        // A slot in the record table for a new instance, and its release
        // when the instance goes; only while @ref draws_by_index.
        uint32_t allocate_record();
        void release_record(uint32_t slot);

        // Writes @p bytes as @p slot's record, uploading it when it changed.
        void write_record(uint32_t slot, std::span<const std::byte> bytes);

        // Whether a variant with @p keywords skins: the keyword is set and
        // the template declares
        // @ref material_template_descriptor::skin_attributes.
        bool skins(uint64_t keywords) const;

        // Whether a variant with @p keywords reads a per-instance stream:
        // the keyword is set and the template declares
        // @ref material_template_descriptor::instance_layout.
        bool instances(uint64_t keywords) const;

        // Whether an instance's order-independent transparency
        // (@ref material_params::order_independent) applies: the template
        // declares @ref material_template_descriptor::order_independent.
        // Without, the instance keeps the sorted transparent queue.
        bool order_independent() const;

        // The vertex record a variant with @p keywords reads from slot 0
        // and the narrowest stride it can be bound with (the byte extent
        // of its furthest-reaching slot-0 attribute). A skinning variant
        // reads @ref material_template_descriptor::skinned_vertex_format.
        assets::vertex_format required_vertex_format(uint64_t keywords) const;
        uint32_t min_vertex_stride(uint64_t keywords) const;

        // The declared parameters with their offsets (empty for a
        // template that declares none), and the declared texture slots.
        const material_parameter_layout& parameter_layout() const;
        const std::vector<material_texture_slot>& texture_slots() const;

        // Whether instances manage a declared parameter block or texture
        // slots (@ref material_template_descriptor::parameters,
        // @ref material_template_descriptor::textures).
        bool declares_resources() const;

        // The keyword bit @p name sets: an engine keyword by its define
        // (@c "USE_ALBEDO_MAP"), or one of the template's own keywords.
        std::optional<uint64_t> keyword_mask(std::string_view name) const;

        // The keyword bits set while texture slot @p index has a texture
        // (0 when its slot names no keyword).
        uint64_t texture_keyword_mask(std::size_t index) const;

        // Whether the template names its own shadow-caster stages
        // (@ref material_template_descriptor::shadow_caster).
        bool has_shadow_caster() const noexcept
        {
            return !m_descriptor.shadow_caster.path.empty();
        }

        // The keywords of @p keywords a shadow caster is compiled with:
        // all but those of the vertex stream and the shading a caster has
        // none of (@c has_tangents, @c skinned, @c wireframe, @c no_fog),
        // so instances that differ in those alone cast with one caster. An
        // instanced instance (@c instanced) casts through a caster placed
        // by its per-instance stream.
        static uint64_t shadow_caster_keywords(uint64_t keywords) noexcept;

        // The template's shadow caster for @p keywords: its path, and the
        // defines of the template's declarations and of the keywords
        // @ref shadow_caster_keywords keeps of @p keywords, and for a
        // translucent shadow @p translucent's (@c AE_SHADOW_DITHER,
        // @c AE_SHADOW_COLOR; @ref translucent_shadow_defines). A caster
        // binds the instance's own group, never the record table, so it is
        // not compiled with @c AE_MATERIAL_BY_INDEX. Empty (no path) for a
        // template without one.
        gpu::shader_variant
        shadow_caster_variant(uint64_t keywords,
                              translucent_shadow_mode translucent = translucent_shadow_mode::opaque) const;

        // Whether a transparent instance may cast a translucent shadow
        // (@ref material_template_descriptor::translucent_shadow).
        bool casts_translucent_shadows() const noexcept
        {
            return m_descriptor.translucent_shadow;
        }

        // Builds the pipeline of every key @ref material_template_descriptor::prewarm
        // names, at the default params, plus the one with no keyword: the
        // shader modules compile here and the pipelines on the device's
        // job pool. The material library calls it at registration.
        void prewarm();

        // Replaces the template's declarations with @p descriptor's — its
        // parameters, texture slots and keywords of its own, its shaders and
        // their defines, its pre-warm list and record size — and carries
        // every live instance over to them (@ref carry_material_parameters,
        // @ref carry_material_textures, @ref carry_template_keywords), so a
        // template whose declarations are edited, a material graph's, keeps
        // its instances, and the handles and pointers to them and to it, as
        // they are. The pipelines and shader modules built so far are
        // released (through the device's deferred destroy) and rebuilt on
        // demand; the vertex input, the per-frame and per-draw layouts and
        // the render state must be the template's as it was. Call it between
        // frames, or with the frame open before any pass records. Nothing,
        // with the reason, changes when @p descriptor is invalid
        // (@ref validate_material_template) or names another template, or
        // when either is not a template of declared resources (the template
        // declares no parameter or texture slot, or the descriptor has a
        // hand-written per-material layout): a built-in template's instance
        // type keeps resources of its own.
        std::optional<std::string> redeclare(material_template_descriptor descriptor);

        // Every live instance bound to this template, in creation order.
        // Instances register in the @ref material constructor and leave
        // in its destructor, so scene-wide state (the image-based-
        // lighting environment) can be broadcast to all of them.
        const std::vector<material*>& instances() const;

        // The lit materials' look-up tables (lighting/shading_tables.hpp),
        // which a lit template's instances bind where the split-sum BRDF
        // table goes, environment or not; set by the material library.
        gpu::texture shading_tables() const noexcept
        {
            return m_shading_tables;
        }
        void set_shading_tables(gpu::texture tables) noexcept
        {
            m_shading_tables = tables;
        }

    private:
        friend struct material;
        void register_instance(material* instance);
        void unregister_instance(material* instance);

        // Derives the declarations' layout, defines and record size from
        // the descriptor and creates the per-material layout and the record
        // table's; @ref release_declarations releases them, with every
        // pipeline and shader module built from them.
        void declare();
        void release_declarations();

        struct shader_set
        {
            gpu::shader_module vertex{};
            gpu::shader_module fragment{};
            // The mesh stage, made the first time a mesh variant asks.
            gpu::shader_module mesh{};
            // The fragment stage compiled with AE_SURFACE_PREPASS, made the
            // first time a surface pre-pass variant asks.
            gpu::shader_module surface{};
            // The fragment stage compiled with AE_SURFACE_CAPTURE, made the
            // first time a capture variant asks.
            gpu::shader_module capture{};
        };

        // Compile (or fetch) the stage pair for @p keywords.
        const shader_set& shaders_for(uint64_t keywords);

        // The vertex layouts a variant with @p keywords binds: the
        // descriptor's, with the tangent attribute dropped when
        // @c has_tangents is off and the skin attributes appended when
        // the variant skins.
        std::vector<gpu::vertex_buffer_layout> vertex_layouts_for(uint64_t keywords) const;

        bool reads_tangents(uint64_t keywords) const;

        // The defines a variant with @p keywords compiles @p base with: the
        // engine keywords', the declared resources' and the template's own
        // keywords', and @c AE_MATERIAL_BY_INDEX while the template draws
        // by index.
        gpu::shader_defines variant_defines(uint64_t keywords, const gpu::shader_defines& base) const;

        // The defines the fragment stage of a variant with @p keywords
        // compiles with: @ref variant_defines over the descriptor's, and
        // @c AE_REDUCED_LIT where the device takes the reduced lit path.
        gpu::shader_defines fragment_defines(uint64_t keywords) const;

        // @ref variant_defines without @c AE_MATERIAL_BY_INDEX.
        gpu::shader_defines keyword_and_declaration_defines(uint64_t keywords, const gpu::shader_defines& base) const;

        gpu::device* m_device{nullptr};
        // The render feature plan's bindless materials on the device, asked at construction.
        bool m_bindless_materials{false};
        // Whether the plan has the device take the reduced lit path, asked with it.
        bool m_reduced_lit{false};
        material_template_descriptor m_descriptor;

        material_parameter_layout m_parameter_layout;
        std::vector<uint64_t> m_texture_keyword_masks;
        gpu::shader_defines m_declaration_defines;

        gpu::bind_group_layout m_per_draw_layout{};
        // The slot-1 layout of the mesh variants (mesh_draw_layout_descriptor),
        // made where the template has a mesh stage and the device mesh
        // shaders.
        gpu::bind_group_layout m_mesh_draw_layout{};
        gpu::bind_group_layout m_per_material_layout{};

        // The record table of a template drawing by index (null for one
        // that does not): the records, the storage buffer they are
        // uploaded to, its capacity in records, and the group over it.
        std::unique_ptr<material_records> m_records;
        gpu::bind_group_layout m_record_layout{};
        gpu::buffer m_record_buffer{};
        uint32_t m_record_capacity{0};
        gpu::bind_group m_record_group{};

        std::unordered_map<uint64_t, shader_set> m_shaders;
        std::unordered_map<uint64_t, gpu::pipeline> m_pipelines;
        std::vector<material*> m_instances;
        gpu::texture m_shading_tables{};
    };
} // namespace rendering_engine
