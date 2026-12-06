// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file material_graph_template.hpp
 * @brief The material template a material graph's generated shader
 *        (assets/material_graph.hpp) is drawn through.
 *
 * A device-free description, which @c material_library::register_graph
 * registers and a tool can inspect before it does: the standard material's
 * vertex input, draw layout and render state, since the generated shader
 * runs the standard material's vertex stage
 * (shaders/include/lit_vertex.hlsli) and lighting, with the graph's
 * shaders and declarations in place of the standard material's own
 * per-material layout.
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>

#include <assets/material_graph.hpp>
#include <core/export.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/materials/material_template.hpp>

namespace rendering_engine
{
    /**
     * @brief The template descriptor of the material graph whose generated
     *        shader is @p shader, served by the shader library at
     *        @p shader_path, drawn in the pass whose per-frame layout is
     *        @p frame_layout.
     *
     * It declares the graph's parameters, texture slots and the keywords of
     * its own (an engine keyword the graph names, such as a slot's
     * @c USE_ALBEDO_MAP, is the engine's); its instances are plain
     * @ref material s that start with the @c HAS_TANGENTS keyword set and,
     * for an alpha-tested graph (@c alpha_test), @c ALPHA_TEST, the set its
     * pre-warm list compiles. Its shadow caster
     * (@ref material_template_descriptor::shadow_caster) is the same source
     * compiled with @c AE_SHADOW_CASTER.
     */
    ALPHA_API material_template_descriptor material_graph_template(const assets::material_graph_shader& shader,
                                                                   std::string_view shader_path,
                                                                   gpu::bind_group_layout frame_layout);

    /**
     * @brief The path of the material graph @p graph_path names under the
     *        content's @c shaders/, as the shader library names it and the
     *        material library registers it: forward slashes, with no @c . or
     *        @c .. step and no repeated separator, so every spelling of one
     *        graph names it once (@c game/./x/../rust.matgraph.json is
     *        @c game/rust.matgraph.json). Empty for a path that leaves
     *        @c shaders/ or has a root.
     */
    ALPHA_API std::string material_graph_path(std::string_view graph_path);

    /**
     * @brief Whether the graphs that generated @p a and @p b give their
     *        templates the same declarations (@ref material_graph_template):
     *        the parameters, with their types and defaults, the texture
     *        slots, with their dimensions and keywords, and the keywords of
     *        their own. A template registered from one draws the other's
     *        shader only when they do: else the shader would not compile
     *        against the template's per-material layout, or would read its
     *        record wrongly.
     */
    ALPHA_API bool same_material_graph_declarations(const assets::material_graph_shader& a,
                                                    const assets::material_graph_shader& b);

    /**
     * @brief The source to serve for the material graph at @p graph_path,
     *        edited to @p text, whose template registered from @p registered:
     *        the edit's source when it declares the same
     *        (@ref same_material_graph_declarations), which @p registered then
     *        holds, with @p pending emptied; else the source @p registered
     *        holds, which the template's shaders still compile against, with
     *        the edit in @p pending, for the material library to redeclare the
     *        template with (@c material_template::redeclare) before the next
     *        frame records. The material library's generator of a registered
     *        graph's shader, which a hot reload compiles.
     * @throws std::runtime_error naming @p graph_path and the reason when the
     *         edit does not generate; @p registered and @p pending are left as
     *         they were.
     */
    ALPHA_API std::string reload_material_graph_source(std::string_view graph_path,
                                                       std::string_view text,
                                                       assets::material_graph_shader& registered,
                                                       std::optional<assets::material_graph_shader>& pending);
} // namespace rendering_engine
