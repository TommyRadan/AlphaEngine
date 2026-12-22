// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <assets/color.hpp>
#include <assets/image.hpp>
#include <assets/vertex.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/types.hpp>
#include <rendering_engine/materials/material_parameters.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct render_pass_encoder;
    } // namespace gpu

    struct material_template;
    struct texture_asset;

    // A material *instance*: the thing a @ref draw_item points at. It
    // owns the per-instance state — the shared @ref material_params
    // surface, the keyword set its maps imply, its parameter UBO and
    // the per-material bind group — and shares everything else
    // (shaders, layouts, the pipeline variants) with every other
    // instance of its @ref material_template.
    //
    // The instance is bound to one variant of the template at a time:
    // the pipeline for the key @ref make_pipeline_variant_key derives
    // from its params and keywords. Every setter that changes the key
    // rebinds through the template's cache, so a parameter change is a
    // hash lookup (or, the first time a key is seen anywhere, one
    // pipeline build) rather than a new material.
    //
    // A draw whose model matrix mirrors (negative determinant) reverses
    // every triangle's winding; the passes ask for @ref pipeline(true)
    // for such items, which is the same variant with the front face
    // flipped to clockwise, resolved lazily on first use. The depth
    // pre-pass twins (@ref depth_prepass_pipeline and
    // @ref depth_prepassed_pipeline) are resolved the same way.
    //
    // A template that declares named parameters, texture slots or keywords
    // of its own (material_parameters.hpp; a game-defined template does)
    // is served by this type itself: the instance owns the parameter
    // block, initialised to the declared defaults, and one binding per
    // texture slot, in the per-material bind group it builds, and the
    // setters below write them by name. The names make the surface a
    // scripting binding can wrap as it is.
    struct ALPHA_API material
    {
        // A new instance of @p tmpl, at the template's default params
        // (@ref material_template_descriptor::default_params), owning its
        // declared parameters and texture slots, if any. Prefer
        // @c material_library::create_material, which makes the instance
        // type the template names.
        explicit material(const std::shared_ptr<material_template>& tmpl);

        virtual ~material();

        material(const material&) = delete;
        material& operator=(const material&) = delete;

        material_template& get_template() const;

        // The shared handle to the template, for code that keeps it.
        const std::shared_ptr<material_template>& get_template_handle() const;

        // The pipeline bound for the current params and keywords, with
        // the engine's counter-clockwise front face: built (or found in the
        // template's cache) at the first call after they change, so a
        // material given several maps builds one variant, and builds it
        // when a pass first draws it rather than where it was set up (a
        // scene's load, a streamed cell's).
        gpu::pipeline pipeline() const;

        // The pipeline for a draw whose model matrix does (@p mirrored)
        // or does not flip handedness. The mirrored variant is looked
        // up or built on first request and cached until the key changes.
        //
        // With @p edges, a wireframe instance's twin that draws a line list
        // over the draw's edges (@ref edges_variant), which a pass asks for
        // for a draw that has them (@ref draw_item::wireframe_edges); an
        // instance that is no wireframe ignores it.
        gpu::pipeline pipeline(bool mirrored, bool edges = false);

        // Whether the depth pre-pass lays this surface's depth down ahead
        // of the scene pass: the bound variant is in the opaque queue
        // (not @c transparent, so unblended), depth-tested and
        // depth-writing, and the template allows it
        // (@ref material_template_descriptor::depth_prepass), and not
        // alpha-tested (@ref is_alpha_tested), and not reading the scene
        // colour (@ref reads_scene_color). Anything else keeps drawing with
        // @ref pipeline in the scene pass alone.
        bool draws_in_depth_prepass() const;

        // Whether the bound variant reads the copy of the opaque scene
        // colour (the @c USE_TRANSMISSION keyword, or a template that sets
        // @ref material_template_descriptor::reads_scene_color): the scene
        // pass then draws it after the opaque queue and the copy, in its
        // transmissive queue (@ref render_queue::transmissive), or in its
        // transparent one when it is transparent, blended over what lies
        // behind it.
        bool reads_scene_color() const;

        // Whether the bound variant draws into the order-independent
        // transparency targets (the @c ORDER_INDEPENDENT keyword): a
        // transparent instance that asks for it
        // (@ref material_params::order_independent) of a template that
        // supports it (@ref material_template::order_independent). The scene
        // pass leaves such a surface to the order-independent transparency
        // pass.
        bool draws_order_independent() const;

        // Whether the bound variant is alpha-tested (the @c ALPHA_TEST
        // keyword): its fragment stage discards below the material's
        // cutoff, so the shadow passes cast it through their alpha-tested
        // pipeline, which binds @ref per_material_bind_group.
        bool is_alpha_tested() const;

        // How the instance casts its shadow: its
        // @ref material_params::translucent_shadow while it is transparent,
        // not alpha-tested (an alpha-tested caster is cut out instead) and
        // of a template that can cast one
        // (@ref material_template::casts_translucent_shadows), @c opaque
        // otherwise. The shadow passes cast a translucent one through their
        // alpha-tested pipelines, which bind @ref per_material_bind_group.
        translucent_shadow_mode translucent_shadow() const;

        // The depth-only twin of @ref pipeline(bool) the depth pre-pass
        // draws this instance with (@ref depth_prepass_variant): the same
        // vertex module and rasterizer state, no fragment stage. Looked
        // up or built on first request and cached until the key changes,
        // like the mirrored variant.
        gpu::pipeline depth_prepass_pipeline(bool mirrored, bool edges = false);

        // The surface pre-pass twin of @ref depth_prepass_pipeline, which
        // also draws the surface target (@ref surface_prepass_variant):
        // through the template's fragment stage compiled for it where the
        // template writes the target, else depth-only with no colour
        // written. Cached like the other twins.
        gpu::pipeline surface_prepass_pipeline(bool mirrored, bool edges = false);

        // The twin of @ref pipeline(bool) the scene pass draws this
        // instance with once the depth pre-pass has laid it down
        // (@ref depth_prepassed_variant): depth writes off, compared with
        // @ref depth_prepassed_compare. Cached like the other twins.
        gpu::pipeline depth_prepassed_pipeline(bool mirrored, bool edges = false);

        // The surface cache's capture twin of @ref pipeline(bool)
        // (@ref surface_capture_variant), which draws a surface card into
        // the cache's atlas, or an invalid handle where the instance is not
        // captured: its template writes no capture
        // (@c material_template_descriptor::surface_capture), or it is
        // transparent, skinned or instanced. Cached like the other twins.
        gpu::pipeline surface_capture_pipeline();

        // Whether the instance draws the clusters the GPU culling keeps
        // through its template's mesh variants
        // (@ref material_template::mesh_variants): the template builds
        // them and the bound variant neither skins nor instances.
        bool draws_meshes() const;

        // Which twin of a variant @ref mesh_pipeline builds.
        enum class mesh_variant : uint8_t
        {
            // The mesh twin of @ref pipeline(bool).
            shading,
            // Of @ref depth_prepass_pipeline.
            depth_prepass,
            // Of @ref depth_prepassed_pipeline.
            depth_prepassed,
            // Of @ref surface_prepass_pipeline.
            surface_prepass,
        };

        // The mesh twin of the pipeline @p variant names for a draw that
        // does or does not mirror, or an invalid handle when the instance
        // does not @ref draws_meshes. Cached like the other twins.
        gpu::pipeline mesh_pipeline(mesh_variant variant, bool mirrored);

        // The variant key the instance is currently bound to.
        const pipeline_variant_key& variant_key() const;

        // Appends every shared cache texture (@ref texture_asset) the
        // instance samples to @p out, for the texture streamer to tell how
        // large it is drawn: the declared texture slots' assets, and a
        // derived type's own.
        virtual void collect_texture_assets(std::vector<const texture_asset*>& out) const;

        // The shared base parameters, and the keyword set the instance
        // itself contributes (its bound maps, the tangent flag). The
        // keywords the shaders were actually compiled with are
        // @c variant_key().keywords, which also carries the bits derived
        // from the params (@c WIREFRAME, @c NO_FOG).
        const material_params& params() const;
        uint64_t keywords() const;

        // Replace the whole parameter surface. Rebinds the pipeline when
        // the resulting key differs from the current one; always lets the
        // subclass push the parameters its shader reads (opacity).
        void set_params(const material_params& params);

        // Field-wise setters over @ref set_params.
        void set_transparent(bool transparent);
        void set_opacity(float opacity);
        void set_double_sided(bool double_sided);
        void set_blending(blend_mode blending);
        void set_wireframe(bool wireframe);
        void set_depth_test(bool depth_test);
        void set_depth_write(bool depth_write);
        void set_order_independent(bool order_independent);
        void set_translucent_shadow(translucent_shadow_mode mode);

        // Whether the scene fog and the air of the atmosphere blend over
        // this surface (on by default).
        // Off, a lit material rebinds to the @c NO_FOG variant of its
        // template, which carries no fog code.
        void set_fog(bool fog);

        // How far a temporal upscaler trusts the current frame over its
        // history where this surface is drawn, in [0, 1]: the value the
        // reactive mask pass writes for it, in FidelityFX FSR 2's reactive
        // mask convention (0 accumulates as usual, 1 takes the current
        // frame alone; FidelityFX suggests at most 0.9 for particles and
        // other surfaces with no motion vectors of their own). 0, the
        // default, leaves the surface out of the mask. Not part of the
        // render state: the scene pass draws a reactive surface with the
        // same pipeline. @ref set_reactive clamps to [0, 1].
        float reactive() const;
        void set_reactive(float reactive);

        // Write the declared parameter @p name. False, with nothing
        // written, when the template declares no parameter of that name or
        // it has another type: a float type takes a float or vector of its
        // own width, @c int1 / @c uint1 their integer. @ref set_color
        // writes a @c float4 (or @c float3) from 8-bit components, divided
        // by 255.
        bool set_float(std::string_view name, float value);
        bool set_vector(std::string_view name, const core::math::vec2& value);
        bool set_vector(std::string_view name, const core::math::vec3& value);
        bool set_vector(std::string_view name, const core::math::vec4& value);
        bool set_int(std::string_view name, int32_t value);
        bool set_uint(std::string_view name, uint32_t value);
        bool set_color(std::string_view name, const assets::color& color);

        // The declared parameter @p name, its components from @c x on (an
        // integer converted to float), or nothing when there is none.
        std::optional<core::math::vec4> parameter(std::string_view name) const;

        // Bind @p texture to the declared slot @p name, or the texture of
        // @p asset, which the instance keeps alive and follows when it is
        // replaced (an asynchronous load landing, a hot reload; see
        // @ref refresh_texture_assets). A texture handed as a handle stays
        // the caller's, and must outlive its use. Binding a texture sets
        // the slot's keyword, if it names one; @ref clear_texture clears
        // both. False when the template declares no slot of that name.
        bool set_texture(std::string_view name, gpu::texture texture);
        bool set_texture(std::string_view name, std::shared_ptr<texture_asset> asset);
        bool clear_texture(std::string_view name);

        // Set or clear the keyword @p name: one of the template's own
        // keywords (@ref material_template_descriptor::keywords) or an
        // engine keyword by its define. Rebinds the variant when the key
        // changes. False when the template knows no such keyword.
        bool set_keyword(std::string_view name, bool enabled);
        bool has_keyword(std::string_view name) const;

        // Rebuild the per-material bind group when a texture asset it
        // samples was replaced since it was built. The material library
        // calls it for every instance once per frame, with the frame open
        // and before any pass records. True when it rebuilt.
        virtual bool refresh_texture_assets();

        // Layout of the group bound at @ref per_draw_slot: the draw-data
        // group of a 3D material, a UI quad group's texture group for a ui
        // one.
        gpu::bind_group_layout per_draw_layout() const;

        // Whether the bound variant skins its vertices (the SKINNED keyword
        // on a template that supports it): a renderable drawing with it
        // must bind a joint palette in its per-draw group and feed the
        // skinned vertex record.
        bool is_skinned() const;

        // Slot index used for the per-draw bind group: 1 when the
        // template reserves slot 0 for a per-frame bind group, else 0.
        uint32_t per_draw_slot() const;

        // Slot index for the per-material bind group: the one after the
        // per-draw slot. Meaningful only when @ref per_material_bind_group
        // is valid.
        uint32_t per_material_slot() const;

        // The group a scene draw binds at @ref per_material_slot: the
        // template's record table when it draws by index
        // (material_template::draws_by_index), so every instance of a
        // variant binds the same, else @ref per_material_bind_group.
        gpu::bind_group draw_bind_group() const;

        // Binds what a scene draw with this instance binds past the
        // per-draw group: @ref draw_bind_group, and the device's bindless
        // group when the template draws by index. Nothing when the
        // template has no per-material resources.
        void bind_groups(gpu::render_pass_encoder& encoder) const;

        // The instance's slot in its template's record table, which a draw
        // record carries (draw_data.hpp) so a template that draws by index
        // reads the instance's record there; 0 for a template that does not.
        uint32_t record_slot() const noexcept
        {
            return m_record_slot;
        }

        // Optional per-material bind group; invalid when the template
        // declares no per-material resources. The dispatch loop binds it
        // whenever the material changes between draws.
        gpu::bind_group per_material_bind_group() const;

        // The vertex record layout the bound variant reads from vertex
        // slot 0. Renderables check the mesh they draw against it (see
        // @ref vertex_format_compatible) before emitting a @c draw_item;
        // @c custom means the template declared none and only the
        // stride can be checked.
        assets::vertex_format required_vertex_format() const;

        // Smallest vertex stride slot 0 can be bound with: the byte
        // extent of the bound variant's furthest-reaching slot-0
        // attribute.
        uint32_t min_vertex_stride() const;

    protected:
        // Binds the instance to @p tmpl's variant for @p params and
        // @p keywords (built on demand). The template must outlive the
        // instance's use; the shared handle keeps it alive.
        material(std::shared_ptr<material_template> tmpl, const material_params& params, uint64_t keywords = 0);

        gpu::device& device() const;

        // Set or clear one keyword (or replace the whole set) and rebind
        // the variant if that changed the key.
        void set_keyword(material_keyword keyword, bool enabled);
        void set_keywords(uint64_t keywords);

        // Hook for subclasses whose parameter block mirrors part of the
        // base params (opacity): called after every params change, once
        // the variant has been rebound.
        virtual void on_params_changed() {}

        // Writes @p bytes as the instance's record in its template's table,
        // laid out as the template's shaders read it; nothing for a
        // template that does not draw by index.
        void write_record(std::span<const std::byte> bytes);

        // Destroy @ref m_per_material_bind_group if valid and null it.
        void release_per_material_bind_group();

        // Upload an RGBA8 image to a fresh mipmapped, linearly filtered
        // 2D texture in the RGBA8 format for @p space, addressed with
        // @p address on every axis. Shared by every set_*_map.
        gpu::texture upload_map(const assets::image& image,
                                assets::color_space space,
                                gpu::address_mode address = gpu::address_mode::repeat) const;

        // Destroy @p map if valid and null it. Shared by every
        // clear_*_map and set_*_map (which replaces the previous map).
        void release_map(gpu::texture& map) const;

        std::shared_ptr<material_template> m_template;
        material_params m_params{};
        uint64_t m_keywords{0};
        float m_reactive{0.0f};

        // Built by subclasses against the template's per-material layout.
        gpu::bind_group m_per_material_bind_group{};

    private:
        friend struct material_template;

        // One declared texture slot's binding.
        struct texture_binding
        {
            gpu::texture texture{};
            std::shared_ptr<texture_asset> asset;
            uint64_t generation{0};
        };

        // What an instance holds under its template's declarations, kept
        // while @c material_template::redeclare replaces them: the
        // declarations, the parameter values, the texture bindings and the
        // keyword set.
        struct carried_declarations
        {
            material_parameter_layout layout;
            std::vector<std::byte> values;
            std::vector<material_texture_slot> textures;
            std::vector<texture_binding> bindings;
            std::vector<std::string> keywords;
            uint64_t texture_keywords{0};
            uint64_t keyword_set{0};
        };

        // Gives up what the template's declarations made the instance hold
        // (its parameter buffer, bind group, record slot and pipelines) and
        // returns its values, before the template replaces them.
        carried_declarations release_declarations();

        // Takes the template's new declarations, carrying @p carried over to
        // them.
        void adopt_declarations(carried_declarations carried);

        // The slot named @p name, or the slot count when there is none.
        std::size_t texture_slot_index(std::string_view name) const;

        // Write @p size bytes of @p value over the declared parameter
        // @p name when it has one of @p types, and upload the block.
        bool write_parameter(std::string_view name,
                             std::initializer_list<material_parameter_type> types,
                             const void* value,
                             std::size_t size);

        bool bind_texture_slot(std::size_t index, texture_binding binding);

        // (Re)create the bind group over the declared resources.
        void rebuild_declared_bind_group();

        // Write the declared resources as the instance's record, when the
        // template draws by index.
        void write_declared_record();

        // Recompute the key from params + keywords; the bound pipeline, its
        // mirrored and depth pre-pass twins are dropped and resolved lazily
        // when a pass asks for them.
        void rebind_variant();

        // The bound key, with the front face flipped to clockwise for a
        // @p mirrored draw.
        pipeline_variant_key facing_key(bool mirrored) const;

        // The declared parameter values (the block's bytes), the buffer
        // they are uploaded to and the declared texture slots' bindings;
        // empty for a template that declares none.
        std::vector<std::byte> m_parameter_values;
        gpu::buffer m_parameter_buffer{};
        std::vector<texture_binding> m_texture_bindings;
        uint32_t m_record_slot{0};
        // Scratch for the record write_declared_record builds.
        std::vector<std::byte> m_record_bytes;

        pipeline_variant_key m_key{};
        // The pipeline of m_key, resolved by pipeline() when m_pipeline_due.
        mutable gpu::pipeline m_pipeline{};
        mutable bool m_pipeline_due{false};
        gpu::pipeline m_mirrored_pipeline{};

        // The depth pre-pass twins of the bound variant, indexed by
        // mirroring (0 counter-clockwise, 1 clockwise front face);
        // invalid until first asked for.
        std::array<gpu::pipeline, 2> m_depth_prepass_pipelines{};
        std::array<gpu::pipeline, 2> m_surface_prepass_pipelines{};
        gpu::pipeline m_surface_capture_pipeline{};
        std::array<gpu::pipeline, 2> m_depth_prepassed_pipelines{};
        // The edges twins of the shading, depth pre-pass, surface pre-pass
        // and depth pre-passed variants, in that order, each indexed by
        // mirroring; invalid until first asked for.
        std::array<gpu::pipeline, 8> m_edge_pipelines{};

        // The edges twin of @p key, the @p kind of variant @ref m_edge_pipelines names.
        gpu::pipeline edge_twin(std::size_t kind, bool mirrored, const pipeline_variant_key& key);

        // The mesh twins, at mesh_variant * 2 + mirroring.
        std::array<gpu::pipeline, 8> m_mesh_pipelines{};
    };
} // namespace rendering_engine
