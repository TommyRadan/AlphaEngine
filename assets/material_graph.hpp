// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file material_graph.hpp
 * @brief A material graph: a material described as nodes, from which the
 *        HLSL of a material template and its declarations are generated.
 *
 * A material graph is a JSON file whose name ends in @c .matgraph.json,
 * kept under a content root's @c shaders/ (the asset database lists it
 * under the @c material_graph importer). Its nodes compute the surface
 * of a lit material from the fragment's inputs, constants, parameters
 * and textures, and its @c output names what drives each part of the
 * surface:
 * @code{.json}
 * {
 *     "format": "alphaengine.material_graph",
 *     "version": 1,
 *     "name": "rusty_metal",
 *     "nodes": [
 *         { "id": "tint", "type": "parameter", "name": "tint", "value_type": "float3", "default": [1, 1, 1] },
 *         { "id": "albedo", "type": "texture", "slot": "albedo", "keyword": "USE_ALBEDO_MAP" },
 *         { "id": "base", "type": "multiply", "inputs": { "a": "tint", "b": "albedo.rgb" } },
 *         { "id": "rust", "type": "parameter", "name": "rust", "value_type": "float", "default": 0.3 },
 *         { "id": "rough", "type": "lerp", "inputs": { "a": 0.2, "b": 0.9, "t": "rust" } }
 *     ],
 *     "output": { "base_color": "base", "metalness": 1.0, "roughness": "rough" }
 * }
 * @endcode
 *
 * @c name is the name the material template is registered under (its
 * @c domain, @c "surface" when it is left out, and its @c shading_model,
 * @c "standard" when it is left out, are described below), and
 * @c alpha_test, @c false when it is left out, whether a new instance is
 * alpha-tested: it starts with the @c ALPHA_TEST keyword, under which the
 * surface is cut out where its @c opacity falls below its @c alpha_cutoff
 * and drawn opaque elsewhere, in the image and in the shadow maps (an
 * instance sets or clears the keyword as any other). A node
 * has an @c id (an identifier, unique in the graph), a @c type and the
 * fields and @c inputs its type takes. An input, and an output, is a node's
 * value by its id, with a swizzle of one to four of its components after a
 * dot (@c "albedo.rgb", @c "uv.yx"; @c xyzw or @c rgba), or a literal: a
 * number, or an array of two to four. An @c "editor" field, at the top
 * level or in a node, is left for the tools and never read here.
 *
 * Values are @c float to @c float4. Where an operation takes two values
 * of different widths, a scalar is widened to the other's width; two
 * vectors of different widths are an error. The node types:
 *
 * | type | fields and inputs | value |
 * |------|-------------------|-------|
 * | @c uv | | the mesh's texture coordinate, @c float2 |
 * | @c world_position | | @c float3 |
 * | @c world_normal | | the unit interpolated normal, @c float3 |
 * | @c view_direction | | the unit direction from the surface to the camera, @c float3 |
 * | @c camera_position | | @c float3 |
 * | @c time | | seconds since the start, @c float |
 * | @c instance_tint | | an instanced draw's tint, else 1, @c float4 |
 * | @c light_direction | | a light function's direction from the light, in the light's frame, @c float3 |
 * | @c iris_uv | | an eye's point on its iris, @c [0, 1] across it, @c float2 |
 * | @c constant | @c value: a literal | the literal |
 * | @c parameter | @c name, @c value_type (@c float to @c float4), @c default | a parameter of the material instance |
 * | @c texture | @c slot, @c dimension (@c 2d or @c cube), @c keyword; input @c uv or @c direction | @c float4 |
 * | @c add, @c subtract, @c multiply, @c divide, @c min, @c max, @c power | inputs @c a, @c b | |
 * | @c dot | inputs @c a, @c b of one width | @c float |
 * | @c cross | inputs @c a, @c b, @c float3 | @c float3 |
 * | @c lerp | inputs @c a, @c b, @c t | @c a to @c b by @c t |
 * | @c clamp | inputs @c x, @c min, @c max | |
 * | @c one_minus, @c negate, @c saturate, @c abs, @c sqrt, @c floor, @c frac, @c sin, @c cos | input @c x | |
 * | @c normalize | input @c x, a vector | |
 * | @c length | input @c x | @c float |
 * | @c combine | inputs @c x, @c y and, in turn, @c z, @c w, each a @c float | @c float2 to @c float4 |
 * | @c keyword_switch | @c keyword; inputs @c on, @c off | @c on where the instance has the keyword, else @c off |
 * | @c normal_map | input @c normal, a tangent-space normal in [-1, 1] | the world normal it stands for, @c float3 |
 *
 * A @c texture node samples a 2D slot (@c dimension @c 2d, the default) at
 * its @c float2 input @c uv, the mesh's texture coordinate when it has
 * none, and a cube slot at its @c float3 input @c direction, which it
 * requires. A texture slot is declared on the template once, however many
 * nodes sample it (their @c dimension and @c keyword agree); binding a
 * texture to a slot that names a @c keyword sets the keyword on the
 * instance, so a @c keyword_switch can choose a path with or without the
 * texture at compile time, as the standard material does with its maps. A
 * keyword is an engine keyword's define (@c USE_ALBEDO_MAP,
 * @c HAS_TANGENTS, ...) or one of the template's own, in upper snake case
 * (@ref material_graph_valid_keyword), at most
 * @ref material_graph_max_keywords of them. A @c normal_map node
 * returns the unit interpolated normal where the variant has no tangents
 * (@c HAS_TANGENTS).
 *
 * The outputs, each optional, with its default:
 *
 * | output | value | default |
 * |--------|-------|---------|
 * | @c base_color | @c float3 | 1 |
 * | @c opacity | @c float | 1 |
 * | @c metalness | @c float | 0 |
 * | @c roughness | @c float, perceptual | 1 |
 * | @c normal | a unit world normal, @c float3 | the unit interpolated normal |
 * | @c emissive | @c float3 | 0 |
 * | @c occlusion | @c float, of the ambient light | 1 |
 * | @c alpha_cutoff | @c float, the @c opacity an alpha-tested variant cuts out below | 0.5 |
 * | @c iris_color | @c float3, an eye's iris | the look's |
 * | @c pupil_size | @c float, an eye's pupil, a share of the iris's radius | the look's |
 *
 * **Light functions.** A graph whose @c domain is @c "light_function"
 * (the default being @c "surface") shapes a light rather than a surface:
 * its one output, @c light (@c float3, 1 by default), multiplies the
 * colour of every light that names it (rendering_engine/lighting/
 * light_functions.hpp). It is evaluated over the light's own space, which
 * its @c uv node reads: a spot light's projection, the cone's square
 * across @c [0, 1]; a point light's directions in the octahedral layout;
 * a directional light's plane, @c [0, 1] across one tile of the light's
 * size, repeated, which a graph scrolls with its @c time node. Its
 * @c light_direction node is the direction from the light in the light's
 * frame (x its forward axis, y its tangent, z the third axis), which a
 * cube texture may be sampled along. A light function has no surface,
 * so the @c world_position, @c world_normal, @c view_direction,
 * @c camera_position, @c instance_tint and @c normal_map nodes and every
 * surface output are errors in it, as @c light_direction and @c light are
 * in a surface graph, and it is never alpha-tested; it declares no
 * environment. Its generated shader draws a layer of the light-function
 * atlas (shaders/include/light_function.hlsli).
 *
 * **Eyes.** A surface graph whose @c shading_model is @c "eye" (the
 * default being @c "standard") is shaded as the eye material shades its
 * eyeball (rendering_engine/materials/eye_material.hpp): the view ray bent
 * by the cornea onto the iris plane, the iris lit through its concave
 * normal, the sclera through its scattering profile and the tear film over
 * both, with the eye's geometry and look in parameters the generator adds
 * (@ref material_graph_eye), which the instance writes. The graph colours
 * it: its @c base_color and @c roughness are the sclera's (by default the
 * look's), @c emissive and @c occlusion apply as for any surface, and two
 * outputs of its own, @c iris_color (@c float3) and @c pupil_size
 * (@c float, a share of the iris's radius), are the iris's, by default the
 * look's; the iris darkens to black inside the pupil and toward its rim by
 * the limbal ring, whatever drives them. Its @c iris_uv node (@c float2)
 * is the point of the iris the bent view ray meets, @c [0, 1] across the
 * iris with its centre at @c 0.5, at which an iris texture is sampled
 * (the look's iris map pupil is not rescaled there). An eye has no
 * @c opacity, @c metalness, @c normal or @c alpha_cutoff output and is
 * never alpha-tested, and @c iris_uv, @c iris_color and @c pupil_size are
 * errors in any other graph. Its generated shader is built on
 * shaders/include/eye_graph.hlsli.
 *
 * An output takes a scalar for a vector (widened) and a wider vector than
 * it holds (its leading components). Back faces, which a double-sided
 * material draws, shade with the normal reversed.
 *
 * The generated shader (@ref generate_material_graph) evaluates the nodes
 * the outputs reach in the fragment stage and lights the surface as the
 * standard material lights its own (shaders/include/material_graph.hlsli):
 * the lights and their shadows, the image-based ambient of the scene's
 * environment with the local reflection probes and the screen-space
 * reflections, the decals, the ambient occlusion and the fog. Compiled
 * with @c AE_SHADOW_CASTER, the same source is the graph's shadow caster
 * (shaders/include/material_graph_caster.hlsli), which the shadow passes
 * cast an alpha-tested instance with: it evaluates what the @c opacity and
 * the @c alpha_cutoff read and discards below the cutoff, with the
 * @c time, @c camera_position and @c view_direction nodes reading the
 * frame's clock and camera as in the image. The
 * environment's maps and its switch are declarations the generator adds
 * to the graph's own (@ref material_graph_environment), which the
 * material library binds on every instance, so a graph has six texture
 * slots of its own. The shader library serves the generated source of
 * the graph @c <path>.matgraph.json as the shader @c <path>.matgraph.hlsl
 * (@ref material_graph_shader_path), which the material library's
 * @c register_graph registers a template over; a game's manifest of
 * shader variants lists its variants under that path, so they are
 * precompiled like any other.
 */

#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace assets
{
    /** @brief The @c format a material graph names. */
    inline constexpr std::string_view material_graph_format = "alphaengine.material_graph";

    /** @brief The version of the material graph this engine reads. */
    inline constexpr unsigned int material_graph_version = 1;

    /** @brief The @c domain of a graph that describes a surface, the default. */
    inline constexpr std::string_view material_graph_domain_surface = "surface";

    /** @brief The @c domain of a graph that describes a light function. */
    inline constexpr std::string_view material_graph_domain_light_function = "light_function";

    /** @brief The @c shading_model of a surface lit as the standard material lights its own, the default. */
    inline constexpr std::string_view material_graph_shading_model_standard = "standard";

    /** @brief The @c shading_model of a surface shaded as an eye (rendering_engine/materials/eye_material.hpp). */
    inline constexpr std::string_view material_graph_shading_model_eye = "eye";

    /** @brief The end of a material graph's file name. */
    inline constexpr std::string_view material_graph_extension = ".matgraph.json";

    /** @brief The end of the shader library path a material graph's generated source is served at. */
    inline constexpr std::string_view material_graph_shader_extension = ".matgraph.hlsl";

    /** @brief The most texture slots a graph may declare of its own, beside the environment's. */
    inline constexpr std::size_t material_graph_max_textures = 6;

    /** @brief The most keywords a graph may switch on of its own, beside the engine keywords. */
    inline constexpr std::size_t material_graph_max_keywords = 16;

    /**
     * @brief The engine keywords' defines, the variant keywords the renderer
     *        sets (rendering_engine/materials/pipeline_variant.hpp), which a
     *        graph may switch on beside its own.
     */
    inline constexpr std::array<std::string_view, 33> material_graph_engine_keywords = {
        "USE_ALBEDO_MAP",
        "USE_NORMAL_MAP",
        "USE_METALLIC_MAP",
        "USE_ROUGHNESS_MAP",
        "USE_EMISSIVE_MAP",
        "USE_OCCLUSION_MAP",
        "USE_ORM_MAP",
        "HAS_TANGENTS",
        "WIREFRAME",
        "SKINNED",
        "NO_FOG",
        "ALPHA_TEST",
        "INSTANCED",
        "USE_SPECULAR_MAP",
        "USE_SPECULAR_COLOR_MAP",
        "USE_CLEARCOAT",
        "USE_CLEARCOAT_MAP",
        "USE_CLEARCOAT_ROUGHNESS_MAP",
        "USE_CLEARCOAT_NORMAL_MAP",
        "USE_SHEEN",
        "USE_SHEEN_COLOR_MAP",
        "USE_SHEEN_ROUGHNESS_MAP",
        "USE_ANISOTROPY",
        "USE_ANISOTROPY_MAP",
        "USE_SUBSURFACE",
        "USE_TRANSMISSION",
        "USE_TRANSMISSION_MAP",
        "USE_VOLUME",
        "USE_THICKNESS_MAP",
        "USE_DIFFUSE_TRANSMISSION",
        "USE_DIFFUSE_TRANSMISSION_MAP",
        "USE_DIFFUSE_TRANSMISSION_COLOR_MAP",
        "ORDER_INDEPENDENT",
    };

    /**
     * @brief The names of the declarations the generator adds to every graph's
     *        own for the scene's environment, which a graph may not use for
     *        its own: a @c float4 parameter (@c x 1 while an environment is
     *        bound, @c y the intensity of its ambient, 1 by default) and the
     *        environment's diffuse irradiance and prefiltered specular cubes
     *        and its split-sum BRDF table.
     */
    namespace material_graph_environment
    {
        inline constexpr std::string_view parameter = "environment";
        inline constexpr std::string_view irradiance = "environment_irradiance";
        inline constexpr std::string_view prefiltered = "environment_prefiltered";
        inline constexpr std::string_view brdf_table = "environment_brdf";
    } // namespace material_graph_environment

    /**
     * @brief The names of the parameters the generator adds to an eye's
     *        declarations, after the environment's, which a graph may not
     *        use for its own: the eye's geometry and look, each a @c float4,
     *        laid out as rendering_engine::eye_parameter_values packs them and
     *        written by its instances (rendering_engine::eye_material).
     */
    namespace material_graph_eye
    {
        inline constexpr std::string_view shape = "eye_shape";
        inline constexpr std::string_view iris = "iris";
        inline constexpr std::string_view iris_detail = "iris_detail";
        inline constexpr std::string_view sclera = "sclera";
        inline constexpr std::string_view scatter = "scatter";
        inline constexpr std::string_view cornea = "cornea";

        /** @brief Every one of them, in the order they are declared. */
        inline constexpr std::array<std::string_view, 6> parameters = {
            shape, iris, iris_detail, sclera, scatter, cornea};
    } // namespace material_graph_eye

    /** @brief One parameter a graph declares on its template. */
    struct material_graph_parameter
    {
        std::string name;
        /** @brief Its width: 1 for a @c float to 4 for a @c float4. */
        unsigned int components{4};
        /** @brief Its value on a new instance, in the leading components. */
        std::array<float, 4> default_value{};
    };

    /** @brief One texture slot a graph declares on its template. */
    struct material_graph_texture
    {
        std::string name;
        /** @brief Whether the slot is a cube, else a 2D texture. */
        bool cube{false};
        /** @brief The keyword binding a texture to the slot sets, or empty. */
        std::string keyword;
    };

    /** @brief What a material graph generates: its template's name, shader source and declarations. */
    struct material_graph_shader
    {
        /** @brief The template's name, the graph's @c name. */
        std::string name;
        /** @brief The HLSL of both stages, with @c vs_main and @c ps_main. */
        std::string source;
        /** @brief The parameters: the environment's, then the graph's, in the order of its nodes. */
        std::vector<material_graph_parameter> parameters;
        /** @brief The texture slots: the environment's three, then the graph's, in the order of its nodes. */
        std::vector<material_graph_texture> textures;
        /** @brief Every keyword the graph names, engine keywords among them, in the order of its nodes. */
        std::vector<std::string> keywords;
        /** @brief Whether the graph is alpha-tested: its @c alpha_test, which a new instance starts with. */
        bool alpha_test{false};
        /** @brief Whether the graph is a light function (its @c domain), whose declarations hold no environment. */
        bool light_function{false};
        /** @brief Whether the surface is shaded as an eye (its @c shading_model), whose declarations hold the eye's. */
        bool eye{false};
    };

    /**
     * @brief Whether @p name may name a graph's parameter or texture slot: an
     *        identifier of at most 64 characters, without a prefix the engine
     *        or the compilers keep (@c gl_, @c ae_, @c AE_, @c BINDING_) or a
     *        double underscore, that is no HLSL keyword, reserved word or
     *        type and no macro the generated shader is built on, an engine
     *        keyword among them.
     */
    ALPHA_API bool material_graph_valid_name(std::string_view name);

    /**
     * @brief Whether @p name may be a keyword a graph switches on: an engine
     *        keyword (@ref material_graph_engine_keywords), or a name
     *        @ref material_graph_valid_name allows in upper snake case
     *        (@c USE_RUST: capitals, digits and underscores, from a capital)
     *        that the code the generated shader is built on does not use,
     *        since a keyword is a macro in the variants that set it.
     */
    ALPHA_API bool material_graph_valid_keyword(std::string_view name);

    /**
     * @brief Reads the material graph @p text and generates its shader, or
     *        nothing, with the reason in @p error (naming the node or the
     *        output at fault): a document that is not a material graph, an
     *        unknown node type, field or input, a missing input, a reference
     *        to no node, a cycle, values of widths that do not agree, an
     *        invalid or reserved name (@ref material_graph_valid_name,
     *        @ref material_graph_valid_keyword), a keyword that is also a
     *        parameter's or a slot's name, more texture slots or keywords than
     *        a graph may have, or a shader too long to compile. @p label names
     *        the graph in the source's first line (its path), so the same
     *        graph and label give the same text. Each node the outputs reach
     *        is evaluated once, in the scope of the keyword branches that read
     *        it, so the text grows with the graph and not with the paths
     *        through its keyword switches.
     */
    ALPHA_API std::optional<material_graph_shader>
    generate_material_graph(std::string_view text, std::string_view label, std::string& error);

    /**
     * @brief The generated source of the material graph @p text at @p path,
     *        for the shader library (the generator it serves
     *        @c .matgraph.hlsl paths with).
     * @throws std::runtime_error naming @p path and the reason when the graph
     *         does not generate.
     */
    ALPHA_API std::string material_graph_shader_source(std::string_view path, std::string_view text);

    /**
     * @brief The shader library path the source of the graph at @p graph_path
     *        is served at: its @c .matgraph.json ending made
     *        @c .matgraph.hlsl; empty when it has no such ending.
     */
    ALPHA_API std::string material_graph_shader_path(std::string_view graph_path);
} // namespace assets
