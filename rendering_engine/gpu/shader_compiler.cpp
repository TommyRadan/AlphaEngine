// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/shader_compiler.hpp>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <utility>

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <SPIRV/GlslangToSpv.h>

#include <nlohmann/json.hpp>

#include <core/hash.hpp>
#include <core/log.hpp>
#include <rendering_engine/gpu/precompiled_shaders.hpp>
#include <rendering_engine/gpu/shader_compiler_dxc.hpp>
#include <rendering_engine/gpu/shader_library.hpp>

namespace rendering_engine::gpu
{
    namespace
    {
        // glslang requires a single process-wide init/finalize bracket.
        // The first compile triggers initialisation; the static dtor
        // tears it down at process exit. Cheaper than wiring this into
        // engine init/quit and avoids a module-ordering dependency.
        struct glslang_process_guard
        {
            glslang_process_guard()
            {
                glslang::InitializeProcess();
            }
            ~glslang_process_guard()
            {
                glslang::FinalizeProcess();
            }
        };

        void ensure_glslang_initialized()
        {
            static glslang_process_guard guard;
            (void)guard;
        }

        EShLanguage to_glslang_stage(shader_stage stage)
        {
            switch (stage)
            {
            case shader_stage::vertex:
                return EShLangVertex;
            case shader_stage::fragment:
                return EShLangFragment;
            case shader_stage::geometry:
                return EShLangGeometry;
            case shader_stage::tessellation_control:
                return EShLangTessControl;
            case shader_stage::tessellation_evaluation:
                return EShLangTessEvaluation;
            case shader_stage::compute:
                return EShLangCompute;
            }
            return EShLangVertex;
        }

        const char* stage_name(shader_stage stage)
        {
            switch (stage)
            {
            case shader_stage::vertex:
                return "vertex";
            case shader_stage::fragment:
                return "fragment";
            case shader_stage::geometry:
                return "geometry";
            case shader_stage::tessellation_control:
                return "tessellation control";
            case shader_stage::tessellation_evaluation:
                return "tessellation evaluation";
            case shader_stage::compute:
                return "compute";
            }
            return "unknown";
        }

        // The target environment every compile uses: Vulkan 1.0 client
        // semantics and SPIR-V 1.0. The input version (100) is the
        // glslang convention for GLSL.
        constexpr int glsl_input_version = 100;
        constexpr glslang::EShTargetClientVersion client_version = glslang::EShTargetVulkan_1_0;
        constexpr glslang::EShTargetLanguageVersion target_version = glslang::EShTargetSpv_1_0;
        constexpr auto messages = static_cast<EShMessages>(EShMsgSpvRules | EShMsgVulkanRules);

        // Bumped whenever the cache blob format or the key inputs change
        // shape, so stale entries from an older engine are never read.
        constexpr std::string_view cache_format_tag = "alphaengine-spirv-cache-2";

        constexpr uint32_t spirv_magic = 0x07230203u;

        // -- #include resolution ---------------------------------------

        // Resolves #include "name" / <name> against the shader library,
        // so a shader includes "include/fog.glsl" by its library path
        // wherever it lives. Both quote forms end up here: glslang tries
        // includeLocal first for the quoted form, which is left at its
        // default (nothing), and then falls through to includeSystem.
        class library_includer final : public glslang::TShader::Includer
        {
        public:
            IncludeResult*
            includeSystem(const char* header_name, const char* /*includer_name*/, size_t /*depth*/) override
            {
                if (!shader_library::contains(header_name))
                {
                    return nullptr;
                }
                const std::string_view text = shader_library::source(header_name);
                return new IncludeResult{header_name, text.data(), text.size(), nullptr};
            }

            void releaseInclude(IncludeResult* result) override
            {
                delete result;
            }
        };

        // Text injected ahead of the source: the include extension the
        // includer needs, then one #define per option. glslang inserts
        // the preamble before the shader's own #version, which it allows
        // for exactly this purpose.
        std::string build_preamble(const shader_defines& defines)
        {
            std::string preamble = "#extension GL_GOOGLE_include_directive : enable\n";
            for (const auto& [name, value] : defines)
            {
                preamble += "#define " + name;
                if (!value.empty())
                {
                    preamble += " " + value;
                }
                preamble += "\n";
            }
            return preamble;
        }

        // -- cache key ---------------------------------------------------

        std::string_view trim_left(std::string_view text)
        {
            const std::size_t start = text.find_first_not_of(" \t");
            return start == std::string_view::npos ? std::string_view{} : text.substr(start);
        }

        // The include name on a "#include" line, or empty. A textual
        // scan rather than the preprocessor: it may over-approximate
        // (a commented-out or #if'd-out include still counts) but never
        // misses a file the real preprocessor would pull in, which is
        // what a conservative cache key needs.
        std::string_view include_name(std::string_view line)
        {
            line = trim_left(line);
            if (line.empty() || line.front() != '#')
            {
                return {};
            }
            line = trim_left(line.substr(1));
            constexpr std::string_view keyword = "include";
            if (line.substr(0, keyword.size()) != keyword)
            {
                return {};
            }
            line = trim_left(line.substr(keyword.size()));
            if (line.empty() || (line.front() != '"' && line.front() != '<'))
            {
                return {};
            }
            const char close = line.front() == '"' ? '"' : '>';
            const std::size_t end = line.find(close, 1);
            if (end == std::string_view::npos)
            {
                return {};
            }
            return line.substr(1, end - 1);
        }

        // Calls visit(name, included_text) for every library file text
        // (transitively) includes, each once, in first-seen order: a file
        // is visited before the files it includes itself. seen collects
        // the names visited.
        template<typename Visit>
        void visit_includes(std::string_view text, std::vector<std::string>& seen, Visit&& visit)
        {
            std::size_t pos = 0;
            while (pos < text.size())
            {
                std::size_t end = text.find('\n', pos);
                if (end == std::string_view::npos)
                {
                    end = text.size();
                }
                const std::string_view name = include_name(text.substr(pos, end - pos));
                pos = end + 1;
                if (name.empty() || std::find(seen.begin(), seen.end(), name) != seen.end() ||
                    !shader_library::contains(name))
                {
                    continue;
                }
                seen.emplace_back(name);
                const std::string_view included = shader_library::source(name);
                visit(name, included);
                visit_includes(included, seen, visit);
            }
        }

        // Folds every library file text (transitively) includes into the
        // hasher, each once, in first-seen order.
        void mix_includes(std::string_view text, std::vector<std::string>& seen, core::fnv1a_64_hasher& hasher)
        {
            visit_includes(text,
                           seen,
                           [&hasher](std::string_view name, std::string_view included)
                           {
                               hasher.mix(name);
                               hasher.mix("\0", 1);
                               hasher.mix(included);
                               hasher.mix("\0", 1);
                           });
        }

        // What tells one compiler configuration from another in the key:
        // the compiler, its version and the settings it is driven with.
        std::string compiler_identity(shader_language language)
        {
            if (language == shader_language::hlsl)
            {
                return detail::dxc_version();
            }
            std::string identity = "glslang ";
            identity += glslang::GetGlslVersionString();
            identity += " " + std::to_string(static_cast<int>(client_version)) + " " +
                        std::to_string(static_cast<int>(target_version)) + " " +
                        std::to_string(static_cast<int>(messages));
            return identity;
        }

        // The defines and options a compile is driven with, as text: the
        // GLSL preamble, or the HLSL entry point and definitions.
        uint64_t
        cache_key(shader_language language, std::string_view source, shader_stage stage, std::string_view configuration)
        {
            core::fnv1a_64_hasher hasher;
            hasher.mix(cache_format_tag);
            hasher.mix_value(static_cast<int>(language));
            hasher.mix(compiler_identity(language));
            hasher.mix("\0", 1);
            hasher.mix_value(static_cast<int>(stage));
            hasher.mix(configuration);
            hasher.mix("\0", 1);
            hasher.mix(source);
            hasher.mix("\0", 1);
            std::vector<std::string> seen;
            mix_includes(source, seen, hasher);
            return hasher.value();
        }

        // -- disk cache --------------------------------------------------

        struct cache_state
        {
            bool resolved{false};
            std::filesystem::path directory;
            // Where the cache goes when the environment names no directory.
            std::filesystem::path default_directory;
            shader_cache_stats stats;
        };

        cache_state& cache()
        {
            static cache_state state;
            return state;
        }

        bool disables_cache(const char* value)
        {
            return value[0] == '\0' || std::strcmp(value, "0") == 0 || std::strcmp(value, "off") == 0 ||
                   std::strcmp(value, "false") == 0;
        }

        // Makes sure the directory exists; on failure logs once and
        // disables the cache for the process.
        void prepare_cache_directory()
        {
            cache_state& state = cache();
            if (state.directory.empty())
            {
                return;
            }
            std::error_code error;
            std::filesystem::create_directories(state.directory, error);
            if (error || !std::filesystem::is_directory(state.directory, error))
            {
                LOG_WRN("Shader cache: cannot create %s (%s); caching disabled",
                        state.directory.string().c_str(),
                        error.message().c_str());
                state.directory.clear();
            }
        }

        void resolve_cache_directory()
        {
            cache_state& state = cache();
            if (state.resolved)
            {
                return;
            }
            state.resolved = true;

            if (const char* value = std::getenv("ALPHAENGINE_SHADER_CACHE"); value != nullptr)
            {
                if (disables_cache(value))
                {
                    LOG_INF("Shader cache: disabled by ALPHAENGINE_SHADER_CACHE");
                    return;
                }
                state.directory = std::filesystem::path{value};
            }
            else if (!state.default_directory.empty())
            {
                state.directory = state.default_directory;
            }
            else
            {
                LOG_WRN("Shader cache: no default cache directory; caching disabled");
                return;
            }

            prepare_cache_directory();
            if (!state.directory.empty())
            {
                LOG_INF("Shader cache: %s", state.directory.string().c_str());
            }
        }

        std::filesystem::path cache_file(uint64_t key)
        {
            char name[32];
            std::snprintf(name, sizeof(name), "%016llx.spv", static_cast<unsigned long long>(key));
            return cache().directory / name;
        }

        // A cached blob for key, or empty. Anything that is not a
        // well-formed SPIR-V module is treated as a miss and overwritten.
        std::vector<uint32_t> load_cached(uint64_t key)
        {
            const std::filesystem::path file = cache_file(key);
            std::ifstream in{file, std::ios::binary | std::ios::ate};
            if (!in)
            {
                return {};
            }
            const std::streamoff size = in.tellg();
            if (size < 5 * static_cast<std::streamoff>(sizeof(uint32_t)) || size % sizeof(uint32_t) != 0)
            {
                return {};
            }
            std::vector<uint32_t> words(static_cast<std::size_t>(size) / sizeof(uint32_t));
            in.seekg(0);
            if (!in.read(reinterpret_cast<char*>(words.data()), size) || words.front() != spirv_magic)
            {
                return {};
            }
            return words;
        }

        // Writes the blob next to its siblings through a temporary so a
        // crash mid-write never leaves a truncated .spv behind. Failure
        // only costs a recompile next launch, so it is logged, not thrown.
        void store_cached(uint64_t key, const std::vector<uint32_t>& words)
        {
            const std::filesystem::path file = cache_file(key);
            std::filesystem::path temp = file;
            temp += ".tmp";
            {
                std::ofstream out{temp, std::ios::binary | std::ios::trunc};
                if (!out.write(reinterpret_cast<const char*>(words.data()),
                               static_cast<std::streamsize>(words.size() * sizeof(uint32_t))))
                {
                    LOG_WRN("Shader cache: cannot write %s", temp.string().c_str());
                    return;
                }
            }
            std::error_code error;
            std::filesystem::rename(temp, file, error);
            if (error)
            {
                LOG_WRN("Shader cache: cannot move %s into place (%s)", temp.string().c_str(), error.message().c_str());
                std::filesystem::remove(temp, error);
            }
        }

        // -- compile -----------------------------------------------------

        [[noreturn]] void
        fail(const std::string& name, shader_stage stage, const char* what, const char* log, const char* debug_log)
        {
            std::string message = "shader '" + name + "' (" + stage_name(stage) + ") " + what;
            if (log != nullptr && log[0] != '\0')
            {
                message += ":\n";
                message += log;
            }
            if (debug_log != nullptr && debug_log[0] != '\0')
            {
                message += "\n";
                message += debug_log;
            }
            LOG_ERR("%s", message.c_str());
            throw std::runtime_error{message};
        }

        std::vector<uint32_t>
        run_glslang(std::string_view source, shader_stage stage, const std::string& preamble, const std::string& name)
        {
            const EShLanguage glslang_stage = to_glslang_stage(stage);

            glslang::TShader shader{glslang_stage};
            const char* source_data = source.data();
            const int source_length = static_cast<int>(source.size());
            const char* source_name = name.c_str();
            shader.setStringsWithLengthsAndNames(&source_data, &source_length, &source_name, 1);
            shader.setPreamble(preamble.c_str());

            shader.setEnvInput(glslang::EShSourceGlsl, glslang_stage, glslang::EShClientVulkan, glsl_input_version);
            shader.setEnvClient(glslang::EShClientVulkan, client_version);
            shader.setEnvTarget(glslang::EShTargetSpv, target_version);

            library_includer includer;
            if (!shader.parse(GetDefaultResources(), glsl_input_version, false, messages, includer))
            {
                fail(name, stage, "failed to parse", shader.getInfoLog(), shader.getInfoDebugLog());
            }

            glslang::TProgram program;
            program.addShader(&shader);
            if (!program.link(messages))
            {
                fail(name, stage, "failed to link", program.getInfoLog(), program.getInfoDebugLog());
            }

            std::vector<uint32_t> spirv;
            glslang::SpvOptions options{};
            options.disableOptimizer = true;
            glslang::GlslangToSpv(*program.getIntermediate(glslang_stage), spirv, &options);

            if (spirv.empty())
            {
                fail(name, stage, "produced no SPIR-V", nullptr, nullptr);
            }
            return spirv;
        }
        // Serves a compile from the disk cache, or runs it and stores the
        // result. configuration is the text the compile is driven with
        // besides the source (see cache_key).
        template<typename Compile>
        std::vector<uint32_t> compile_cached(shader_language language,
                                             std::string_view source,
                                             shader_stage stage,
                                             std::string_view configuration,
                                             Compile&& compile)
        {
            resolve_cache_directory();
            cache_state& state = cache();
            const bool cache_enabled = !state.directory.empty();
            const uint64_t key = cache_enabled ? cache_key(language, source, stage, configuration) : 0;

            if (cache_enabled)
            {
                std::vector<uint32_t> cached = load_cached(key);
                if (!cached.empty())
                {
                    ++state.stats.hits;
                    return cached;
                }
            }
            ++state.stats.misses;

            std::vector<uint32_t> spirv = std::forward<Compile>(compile)();
            if (cache_enabled)
            {
                store_cached(key, spirv);
            }
            return spirv;
        }
        // -- variants -------------------------------------------------------

        constexpr std::string_view precompiled_format_tag = "alphaengine-precompiled-shader-1";

#if defined(ALPHAENGINE_TOOLS)
        constexpr bool runtime_compilation_by_default = true;
#else
        constexpr bool runtime_compilation_by_default = false;
#endif

        std::atomic<bool>& runtime_compilation_flag()
        {
            static std::atomic<bool> flag{runtime_compilation_by_default};
            return flag;
        }

        std::string defines_text(const shader_defines& defines)
        {
            std::string text;
            for (const auto& [name, value] : defines)
            {
                text += name;
                text += '=';
                text += value;
                text += '\n';
            }
            return text;
        }

        // Appends the variant to the file ALPHAENGINE_SHADER_VARIANTS_OUT
        // names, as one line of JSON, when it names one.
        void record_variant(std::string_view path, shader_stage stage, const shader_defines& defines)
        {
            static const char* const out = std::getenv("ALPHAENGINE_SHADER_VARIANTS_OUT");
            if (out == nullptr || out[0] == '\0')
            {
                return;
            }
            nlohmann::json line;
            line["path"] = std::string{path};
            line["stage"] = stage_name(stage);
            nlohmann::json pairs = nlohmann::json::array();
            for (const auto& [name, value] : defines)
            {
                pairs.push_back(nlohmann::json::array({name, value}));
            }
            line["defines"] = std::move(pairs);
            static std::mutex mutex;
            const std::lock_guard lock{mutex};
            std::ofstream file{out, std::ios::app};
            file << line.dump() << '\n';
        }

        std::string describe_variant(std::string_view path, shader_stage stage, const shader_defines& defines)
        {
            std::string text = "'" + std::string{path} + "' (" + stage_name(stage);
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

        std::vector<uint32_t>
        precompiled_variant(std::string_view path, shader_stage stage, const shader_defines& defines)
        {
            const uint64_t key = precompiled_shader_key(path, stage, defines);
            std::size_t count = 0;
            const detail::precompiled_shader* table = detail::precompiled_shaders(count);
            const detail::precompiled_shader* end = table + count;
            const detail::precompiled_shader* found = std::lower_bound(
                table,
                end,
                key,
                [](const detail::precompiled_shader& entry, uint64_t value) { return entry.key < value; });
            if (found == end || found->key != key)
            {
                const std::string message =
                    "shader variant " + describe_variant(path, stage, defines) +
                    " was not compiled into this build, which compiles no shader at run time; list it in "
                    "shaders/variants.json (scripts/record_shader_variants.py records them), or match its source "
                    "to the one the build compiled";
                LOG_FTL("%s", message.c_str());
                throw std::runtime_error{message};
            }
            return std::vector<uint32_t>(found->words, found->words + found->word_count);
        }
    } // namespace

    void set_runtime_shader_compilation(bool enabled)
    {
        runtime_compilation_flag().store(enabled);
    }

    bool runtime_shader_compilation()
    {
        return runtime_compilation_flag().load();
    }

    std::string_view shader_stage_name(shader_stage stage)
    {
        return stage_name(stage);
    }

    std::optional<shader_stage> shader_stage_from_name(std::string_view name)
    {
        for (const shader_stage stage : {shader_stage::vertex,
                                         shader_stage::fragment,
                                         shader_stage::geometry,
                                         shader_stage::tessellation_control,
                                         shader_stage::tessellation_evaluation,
                                         shader_stage::compute})
        {
            if (name == stage_name(stage))
            {
                return stage;
            }
        }
        return std::nullopt;
    }

    uint64_t precompiled_shader_key(std::string_view path, shader_stage stage, const shader_defines& defines)
    {
        core::fnv1a_64_hasher hasher;
        hasher.mix(precompiled_format_tag);
        hasher.mix(path);
        hasher.mix("\0", 1);
        hasher.mix_value(static_cast<int>(stage));
        hasher.mix(defines_text(defines));
        hasher.mix("\0", 1);
        const std::string_view source = shader_library::source(path);
        hasher.mix(source);
        hasher.mix("\0", 1);
        std::vector<std::string> seen;
        mix_includes(source, seen, hasher);
        return hasher.value();
    }

    shader_language shader_language_of(std::string_view path)
    {
        const auto ends_with = [path](std::string_view suffix)
        { return path.size() >= suffix.size() && path.substr(path.size() - suffix.size()) == suffix; };
        return ends_with(".hlsl") || ends_with(".hlsli") ? shader_language::hlsl : shader_language::glsl;
    }

    std::string_view default_entry_point(shader_stage stage)
    {
        switch (stage)
        {
        case shader_stage::vertex:
            return "vs_main";
        case shader_stage::fragment:
            return "ps_main";
        case shader_stage::geometry:
            return "gs_main";
        case shader_stage::tessellation_control:
            return "hs_main";
        case shader_stage::tessellation_evaluation:
            return "ds_main";
        case shader_stage::compute:
            return "cs_main";
        }
        return "main";
    }

    std::vector<uint32_t>
    compile_glsl_to_spirv(std::string_view source, shader_stage stage, const shader_compile_options& options)
    {
        ensure_glslang_initialized();
        const std::string name = options.name.empty() ? std::string{"<inline>"} : std::string{options.name};
        const std::string preamble = build_preamble(options.defines);
        return compile_cached(
            shader_language::glsl, source, stage, preamble, [&] { return run_glslang(source, stage, preamble, name); });
    }

    std::vector<uint32_t>
    compile_hlsl_to_spirv(std::string_view source, shader_stage stage, const shader_compile_options& options)
    {
        const std::string name = options.name.empty() ? std::string{"<inline>"} : std::string{options.name};
        const std::string entry_point =
            std::string{options.entry_point.empty() ? default_entry_point(stage) : options.entry_point};

        // The configuration the key hashes: the entry point, then each
        // definition as DXC is handed it.
        std::string configuration = entry_point + "\n";
        for (const auto& [define, value] : options.defines)
        {
            configuration += define;
            configuration += '=';
            configuration += value;
            configuration += '\n';
        }

        return compile_cached(
            shader_language::hlsl,
            source,
            stage,
            configuration,
            [&]
            {
                detail::dxc_output output = detail::compile_with_dxc(source, stage, options.defines, name, entry_point);
                if (output.spirv.empty())
                {
                    fail(name, stage, "failed to compile", output.diagnostics.c_str(), nullptr);
                }
                if (!output.diagnostics.empty())
                {
                    LOG_WRN("shader '%s' (%s): %s", name.c_str(), stage_name(stage), output.diagnostics.c_str());
                }
                return std::move(output.spirv);
            });
    }

    std::vector<uint32_t> compile_glsl_to_spirv(std::string_view source, shader_stage stage)
    {
        return compile_glsl_to_spirv(source, stage, shader_compile_options{});
    }

    std::vector<uint32_t>
    compile_library_shader(std::string_view path, shader_stage stage, const shader_defines& defines)
    {
        record_variant(path, stage, defines);
        if (!runtime_shader_compilation())
        {
            return precompiled_variant(path, stage, defines);
        }
        shader_compile_options options{};
        options.defines = defines;
        options.name = path;
        if (shader_language_of(path) == shader_language::hlsl)
        {
            return compile_hlsl_to_spirv(shader_library::source(path), stage, options);
        }
        return compile_glsl_to_spirv(shader_library::source(path), stage, options);
    }

    std::vector<uint32_t> compile_library_shader(const shader_variant& variant, shader_stage stage)
    {
        return compile_library_shader(variant.path, stage, variant.defines);
    }

    std::vector<std::string> shader_dependencies(std::string_view path)
    {
        std::vector<std::string> files{std::string{path}};
        if (!shader_library::contains(path))
        {
            return files;
        }
        std::vector<std::string> includes;
        visit_includes(shader_library::source(path), includes, [](std::string_view, std::string_view) {});
        files.insert(files.end(), includes.begin(), includes.end());
        return files;
    }

    void set_default_shader_cache_directory(const std::filesystem::path& directory)
    {
        cache().default_directory = directory;
    }

    void set_shader_cache_directory(const std::filesystem::path& directory)
    {
        cache_state& state = cache();
        state.resolved = true;
        state.directory = directory;
        prepare_cache_directory();
    }

    const std::filesystem::path& shader_cache_directory()
    {
        resolve_cache_directory();
        return cache().directory;
    }

    shader_cache_stats shader_cache_statistics()
    {
        return cache().stats;
    }
} // namespace rendering_engine::gpu
