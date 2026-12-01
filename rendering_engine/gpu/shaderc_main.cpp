// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shaderc_main.cpp
 * @brief @c alpha_shaderc, the build's shader compiler: compiles every
 *        shader variant a manifest lists into the table of precompiled
 *        variants (precompiled_shaders.hpp) a build without runtime shader
 *        compilation links.
 *
 * @code
 * alpha_shaderc [--empty] [--content <dir>]... <variants.json> <output.cpp>
 * @endcode
 *
 * The manifest (@c shaders/variants.json) is a JSON object whose
 * @c variants array holds one object per variant: the library @c path,
 * the @c stage (@ref shader_stage_name) and the @c defines, an array of
 * [name, value] pairs, as @c ALPHAENGINE_SHADER_VARIANTS_OUT records them.
 * Each is compiled through @ref compile_library_shader, so a path
 * resolves as it does in the engine: an asset shader under a mounted
 * content root's @c shaders/ first (@c --content, which may repeat), then
 * the copy embedded at build time; and each is keyed by
 * @ref precompiled_shader_key, the key the engine looks it up by. The
 * output is a C++ source defining @ref detail::precompiled_shaders, sorted
 * by key, rewritten only when its text changes. @c --empty writes the
 * empty table without reading the manifest, for a build that compiles at
 * run time.
 *
 * Exits 0 when the table was written, 1 when a variant failed to compile
 * or two variants share a key, and 2 on bad arguments or an unreadable
 * manifest.
 */

#define LOG_CATEGORY "shaderc"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/log.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    constexpr const char* k_usage =
        "usage: alpha_shaderc [--empty] [--content <dir>]... <variants.json> <output.cpp>\n"
        "Compiles every shader variant <variants.json> lists into <output.cpp>, the table of\n"
        "precompiled variants a build without runtime shader compilation links. --content mounts\n"
        "a content root whose shaders/ holds asset shaders; --empty writes the empty table.\n";

    struct compiled_variant
    {
        uint64_t key{0};
        std::string description;
        std::vector<uint32_t> words;
    };

    std::string describe(const std::string& path, gpu::shader_stage stage, const gpu::shader_defines& defines)
    {
        std::string text = path + " (" + std::string{gpu::shader_stage_name(stage)};
        for (const auto& [name, value] : defines)
        {
            text += ", " + name;
            if (!value.empty())
            {
                text += "=" + value;
            }
        }
        return text + ")";
    }

    // Reads the manifest's variants; nothing when it cannot be read or is
    // malformed, which is reported.
    std::optional<std::vector<std::pair<std::string, std::pair<gpu::shader_stage, gpu::shader_defines>>>>
    read_manifest(const std::filesystem::path& file)
    {
        std::ifstream in{file};
        if (!in)
        {
            LOG_ERR("cannot read the manifest %s", file.string().c_str());
            return std::nullopt;
        }
        const nlohmann::json manifest = nlohmann::json::parse(in, nullptr, false);
        if (manifest.is_discarded() || !manifest.is_object() || !manifest.contains("variants") ||
            !manifest["variants"].is_array())
        {
            LOG_ERR("%s is not a manifest: a JSON object with a \"variants\" array", file.string().c_str());
            return std::nullopt;
        }
        std::vector<std::pair<std::string, std::pair<gpu::shader_stage, gpu::shader_defines>>> variants;
        for (const nlohmann::json& entry : manifest["variants"])
        {
            const std::optional<gpu::shader_stage> stage =
                entry.contains("stage") && entry["stage"].is_string()
                    ? gpu::shader_stage_from_name(entry["stage"].get<std::string>())
                    : std::nullopt;
            if (!entry.contains("path") || !entry["path"].is_string() || !stage.has_value())
            {
                LOG_ERR(
                    "%s: a variant needs a \"path\" and a \"stage\": %s", file.string().c_str(), entry.dump().c_str());
                return std::nullopt;
            }
            gpu::shader_defines defines;
            if (entry.contains("defines"))
            {
                for (const nlohmann::json& pair : entry["defines"])
                {
                    if (!pair.is_array() || pair.size() != 2 || !pair[0].is_string() || !pair[1].is_string())
                    {
                        LOG_ERR("%s: a definition is a [name, value] pair of strings: %s",
                                file.string().c_str(),
                                pair.dump().c_str());
                        return std::nullopt;
                    }
                    defines.emplace_back(pair[0].get<std::string>(), pair[1].get<std::string>());
                }
            }
            variants.emplace_back(entry["path"].get<std::string>(), std::make_pair(*stage, std::move(defines)));
        }
        return variants;
    }

    std::string table_source(const std::vector<compiled_variant>& variants)
    {
        std::ostringstream out;
        out << "// Generated by alpha_shaderc from shaders/variants.json; do not edit.\n\n"
               "#include <cstdint>\n#include <iterator>\n\n"
               "#include <rendering_engine/gpu/precompiled_shaders.hpp>\n\n"
               "namespace rendering_engine::gpu::detail\n{\n";
        if (variants.empty())
        {
            out << "    const precompiled_shader* precompiled_shaders(std::size_t& count)\n"
                   "    {\n"
                   "        count = 0;\n"
                   "        return nullptr;\n"
                   "    }\n";
        }
        else
        {
            out << "    namespace\n    {\n";
            for (std::size_t i = 0; i < variants.size(); ++i)
            {
                out << "        // " << variants[i].description << "\n";
                out << "        constexpr uint32_t words_" << i << "[] = {";
                for (std::size_t w = 0; w < variants[i].words.size(); ++w)
                {
                    out << (w % 8 == 0 ? "\n            " : " ") << variants[i].words[w] << "u,";
                }
                out << "\n        };\n";
            }
            out << "        constexpr precompiled_shader table[] = {\n";
            for (std::size_t i = 0; i < variants.size(); ++i)
            {
                out << "            {" << variants[i].key << "ull, words_" << i << ", std::size(words_" << i << ")},\n";
            }
            out << "        };\n    } // namespace\n\n"
                   "    const precompiled_shader* precompiled_shaders(std::size_t& count)\n"
                   "    {\n"
                   "        count = std::size(table);\n"
                   "        return table;\n"
                   "    }\n";
        }
        out << "} // namespace rendering_engine::gpu::detail\n";
        return out.str();
    }

    // Writes text to file unless it already holds exactly that, so an
    // unchanged table does not recompile what includes it.
    bool write_if_changed(const std::filesystem::path& file, const std::string& text)
    {
        {
            std::ifstream in{file, std::ios::binary};
            if (in)
            {
                const std::string current{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
                if (current == text)
                {
                    return true;
                }
            }
        }
        std::error_code error;
        if (file.has_parent_path())
        {
            std::filesystem::create_directories(file.parent_path(), error);
        }
        std::ofstream out{file, std::ios::binary | std::ios::trunc};
        out << text;
        if (!out)
        {
            LOG_ERR("cannot write %s", file.string().c_str());
            return false;
        }
        return true;
    }
} // namespace

int main(int argc, char** argv)
{
    bool empty = false;
    std::vector<std::filesystem::path> content_roots;
    std::vector<std::string_view> positional;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view argument{argv[i]};
        if (argument == "--help" || argument == "-h")
        {
            std::fputs(k_usage, stdout);
            return 0;
        }
        if (argument == "--empty")
        {
            empty = true;
        }
        else if (argument == "--content" && i + 1 < argc)
        {
            content_roots.emplace_back(argv[++i]);
        }
        else
        {
            positional.push_back(argument);
        }
    }
    if (positional.size() != 2)
    {
        std::fputs(k_usage, stderr);
        return 2;
    }
    core::logging::init(argc, argv);
    const std::filesystem::path manifest_file{positional[0]};
    const std::filesystem::path output_file{positional[1]};

    if (empty)
    {
        return write_if_changed(output_file, table_source({})) ? 0 : 1;
    }

    const auto variants = read_manifest(manifest_file);
    if (!variants.has_value())
    {
        return 2;
    }
    for (const std::filesystem::path& root : content_roots)
    {
        core::default_vfs().mount_directory(root);
    }
    gpu::set_runtime_shader_compilation(true);

    std::vector<compiled_variant> compiled;
    compiled.reserve(variants->size() * 2);
    bool failed = false;
    // The code every variant is compiled to: SPIR-V, and on Windows DXIL as
    // well, each under its own key.
    std::vector<gpu::shader_target> targets{gpu::shader_target::spirv};
#if defined(ALPHAENGINE_SHADERC_DXIL)
    targets.push_back(gpu::shader_target::dxil);
#endif
    for (const auto& [path, stage_and_defines] : *variants)
    {
        const auto& [stage, defines] = stage_and_defines;
        for (const gpu::shader_target target : targets)
        {
            compiled_variant variant;
            variant.description = describe(path, stage, defines) + " " + std::string{gpu::shader_target_name(target)};
            try
            {
                variant.key = gpu::precompiled_shader_key(path, stage, defines, target);
                variant.words = gpu::compile_library_shader(path, stage, defines, target);
            }
            catch (const std::exception& e)
            {
                LOG_ERR("%s: %s", variant.description.c_str(), e.what());
                failed = true;
                continue;
            }
            compiled.push_back(std::move(variant));
        }
    }

    std::sort(compiled.begin(),
              compiled.end(),
              [](const compiled_variant& a, const compiled_variant& b) { return a.key < b.key; });
    for (std::size_t i = 1; i < compiled.size(); ++i)
    {
        if (compiled[i].key == compiled[i - 1].key)
        {
            LOG_ERR("%s and %s share a key; list each variant once",
                    compiled[i - 1].description.c_str(),
                    compiled[i].description.c_str());
            failed = true;
        }
    }
    if (failed)
    {
        return 1;
    }
    if (!write_if_changed(output_file, table_source(compiled)))
    {
        return 1;
    }
    LOG_INF("%zu shader variants compiled into %s", compiled.size(), output_file.string().c_str());
    return 0;
}
