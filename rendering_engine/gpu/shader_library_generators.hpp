// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shader_library_generators.hpp
 * @brief The shader library's generated asset shaders: how the engine serves
 *        a shader whose text it writes from another asset.
 *
 * A **generated** asset shader is one whose text a generator writes from
 * another asset (@ref register_generator): a path that ends in the
 * generator's shader ending is served by generating from the asset
 * @c shaders/<path> with the source ending in its place, the shader's
 * origin is @c asset, and an edit of that source reloads it as an edit of
 * the shader would. A material graph's source is served this way
 * (assets/material_graph.hpp), by the generator the material library
 * registers and alpha_shaderc registers for its precompile. A source that
 * does not generate makes @ref source throw, naming it and the reason;
 * @ref contains and @ref origin only look for the source, and generate
 * nothing.
 *
 * Internal to the engine and its build tools: the public API
 * (<alpha/rendering.hpp>) reaches shader_library.hpp but not this file, so
 * no game registers a generator. Main-thread only, like the rest of the
 * shader library: a generator is registered, replaced and removed on the
 * thread that compiles shaders, and runs on it, inside @ref source.
 */

#pragma once

#include <functional>
#include <string>
#include <string_view>

#include <rendering_engine/gpu/shader_library.hpp>

namespace rendering_engine::gpu::shader_library
{
    /**
     * @brief A generator of shader text: given the library path of its source
     *        asset and the source's text, the shader's text.
     * @throws std::runtime_error naming the source and the reason when the
     *         source does not generate.
     */
    using shader_generator = std::function<std::string(std::string_view source_path, std::string_view source_text)>;

    /**
     * @brief Serve every path that ends in @p shader_ending by generating its
     *        text with @p generate from the asset at the path with
     *        @p source_ending in place of @p shader_ending (see the file
     *        comment), replacing a generator registered for the same ending,
     *        and forget the text read so far for such paths. An empty
     *        @p generate removes the generator. Endings match case and all.
     *
     * The library keeps @p generate until it is replaced or removed and calls
     * it from any lookup of such a path, a compile's among them, so whatever
     * it refers to has to outlive the registration: its owner removes it
     * before going away. Main-thread only.
     */
    void register_generator(std::string_view shader_ending, std::string_view source_ending, shader_generator generate);

    /**
     * @brief The path, under @ref asset_directory, of the asset file an asset
     *        shader's text comes from: @p path's own, or, for a path a
     *        generator serves, the source it generates from. What a build
     *        tool hands another machine for it to compile @p path as here.
     */
    std::string asset_source_file(std::string_view path);
} // namespace rendering_engine::gpu::shader_library
