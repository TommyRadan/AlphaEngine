// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/shader_compiler.hpp>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#include <nlohmann/json.hpp>

#include <core/hash.hpp>
#include <core/log.hpp>
#include <core/sha256.hpp>
#include <rendering_engine/gpu/precompiled_shaders.hpp>
#include <rendering_engine/gpu/shader_compiler_dxc.hpp>
#include <rendering_engine/gpu/shader_library.hpp>
#include <rendering_engine/gpu/wgsl.hpp>

namespace rendering_engine::gpu
{
    namespace detail
    {
        namespace
        {
            // Constant-initialised, so a table registered while another
            // translation unit's statics are initialised is never reset.
            // Registration runs before main, before the log is up, so how
            // many tables were registered is kept for the first lookup to
            // report.
            constinit const precompiled_shader* registered_table = nullptr;
            constinit std::size_t registered_count = 0;
            constinit std::size_t registrations = 0;
        } // namespace

        void set_precompiled_shaders(const precompiled_shader* table, std::size_t count) noexcept
        {
            registered_table = table;
            registered_count = table != nullptr ? count : 0;
            ++registrations;
        }

        const precompiled_shader* precompiled_shaders(std::size_t& count) noexcept
        {
            count = registered_count;
            return registered_table;
        }
    } // namespace detail

    namespace
    {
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
            case shader_stage::task:
                return "task";
            case shader_stage::mesh:
                return "mesh";
            }
            return "unknown";
        }

        // Bumped whenever the cache blob format or the key inputs change
        // shape, so stale entries from an older engine are never read.
        constexpr std::string_view cache_format_tag = "alphaengine-spirv-cache-3";

        constexpr uint32_t spirv_magic = 0x07230203u;
        // "DXBC", the first word of a DXIL container.
        constexpr uint32_t dxil_magic = 0x43425844u;

        uint32_t magic_of(shader_target target)
        {
            return target == shader_target::dxil ? dxil_magic : spirv_magic;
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

        // Calls visit(name, included_text) for every library file text, the
        // source of the library file includer (empty for a source outside
        // the library), (transitively) includes, each once, in first-seen
        // order: a file is visited before the files it includes itself.
        // seen collects the names visited.
        template<typename Visit>
        void
        visit_includes(std::string_view includer, std::string_view text, std::vector<std::string>& seen, Visit&& visit)
        {
            std::size_t pos = 0;
            while (pos < text.size())
            {
                std::size_t end = text.find('\n', pos);
                if (end == std::string_view::npos)
                {
                    end = text.size();
                }
                const std::string_view written = include_name(text.substr(pos, end - pos));
                pos = end + 1;
                if (written.empty())
                {
                    continue;
                }
                const std::string name = resolve_shader_include(includer, written);
                if (name.empty() || std::find(seen.begin(), seen.end(), name) != seen.end())
                {
                    continue;
                }
                seen.push_back(name);
                const std::string_view included = shader_library::source(name);
                visit(name, included);
                visit_includes(name, included, seen, visit);
            }
        }

        // Folds every library file text (transitively) includes into the
        // hasher, each once, in first-seen order.
        void mix_includes(std::string_view includer,
                          std::string_view text,
                          std::vector<std::string>& seen,
                          core::fnv1a_64_hasher& hasher)
        {
            visit_includes(includer,
                           text,
                           seen,
                           [&hasher](std::string_view name, std::string_view included)
                           {
                               hasher.mix(name);
                               hasher.mix("\0", 1);
                               hasher.mix(included);
                               hasher.mix("\0", 1);
                           });
        }

        // The compile a key stands for: the compiler with its version and
        // fixed arguments, the stage, the entry point and definitions it is
        // driven with (configuration), and the source with every file it
        // includes.
        uint64_t cache_key(std::string_view source, shader_stage stage, std::string_view configuration)
        {
            core::fnv1a_64_hasher hasher;
            hasher.mix(cache_format_tag);
            hasher.mix(detail::dxc_version());
            hasher.mix("\0", 1);
            hasher.mix_value(static_cast<int>(stage));
            hasher.mix(configuration);
            hasher.mix("\0", 1);
            hasher.mix(source);
            hasher.mix("\0", 1);
            std::vector<std::string> seen;
            mix_includes({}, source, seen, hasher);
            return hasher.value();
        }

        // -- disk cache --------------------------------------------------

        // What the compiles share. The mutex guards every member: compiles run on several threads at once (a build
        // tool's), each reading the directory and the store and counting into the statistics under it.
        struct cache_state
        {
            std::mutex mutex;
            bool resolved{false};
            std::filesystem::path directory;
            // Where the cache goes when the environment names no directory.
            std::filesystem::path default_directory;
            shader_cache_stats stats;
            // The store asked past the disk cache (set_shader_binary_store).
            shader_binary_store* store{nullptr};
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
            const std::lock_guard lock{state.mutex};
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

        std::filesystem::path cache_file(const std::filesystem::path& directory, uint64_t key, shader_target target)
        {
            char name[32];
            std::snprintf(name,
                          sizeof(name),
                          target == shader_target::dxil ? "%016llx.dxil" : "%016llx.spv",
                          static_cast<unsigned long long>(key));
            return directory / name;
        }

        // A cached blob for key, or empty. Anything that does not start
        // with the target's magic word is treated as a miss and overwritten.
        std::vector<uint32_t> load_cached(const std::filesystem::path& directory, uint64_t key, shader_target target)
        {
            const std::filesystem::path file = cache_file(directory, key, target);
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
            if (!in.read(reinterpret_cast<char*>(words.data()), size) || words.front() != magic_of(target))
            {
                return {};
            }
            return words;
        }

        // Writes the blob next to its siblings through a temporary so a
        // crash mid-write never leaves a truncated .spv behind. Failure
        // only costs a recompile next launch, so it is logged, not thrown.
        void store_cached(const std::filesystem::path& directory,
                          uint64_t key,
                          shader_target target,
                          const std::vector<uint32_t>& words)
        {
            const std::filesystem::path file = cache_file(directory, key, target);
            // A temporary of the writing thread's own, since two threads may compile the same variant at once.
            std::filesystem::path temp = file;
            temp += ".tmp" + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()));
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

        [[noreturn]] void fail(const std::string& name, shader_stage stage, const char* what, const char* log)
        {
            std::string message = "shader '" + name + "' (" + stage_name(stage) + ") " + what;
            if (log != nullptr && log[0] != '\0')
            {
                message += ":\n";
                message += log;
            }
            LOG_ERR("%s", message.c_str());
            throw std::runtime_error{message};
        }

        // Serves a compile from the disk cache, or runs it and stores the
        // result. configuration is the text the compile is driven with
        // besides the source (see cache_key).
        // The words of a binary the store returned, or empty when they are no binary of @p target.
        std::vector<uint32_t> words_of(const std::vector<std::byte>& bytes, shader_target target)
        {
            if (bytes.size() < 5 * sizeof(uint32_t) || bytes.size() % sizeof(uint32_t) != 0)
            {
                return {};
            }
            std::vector<uint32_t> words(bytes.size() / sizeof(uint32_t));
            std::memcpy(words.data(), bytes.data(), bytes.size());
            if (words.front() != magic_of(target))
            {
                return {};
            }
            return words;
        }

        // Serves a compile from the disk cache, then the binary store, or runs it and stores the result in both.
        // configuration is the text the compile is driven with besides the source (see cache_key).
        template<typename Compile>
        std::vector<uint32_t> compile_cached(std::string_view source,
                                             shader_stage stage,
                                             std::string_view configuration,
                                             shader_target target,
                                             Compile&& compile)
        {
            resolve_cache_directory();
            cache_state& state = cache();
            std::filesystem::path directory;
            shader_binary_store* store = nullptr;
            {
                const std::lock_guard lock{state.mutex};
                directory = state.directory;
                store = state.store;
            }
            const auto count = [&state](const auto& bump)
            {
                const std::lock_guard lock{state.mutex};
                bump(state.stats);
            };
            const bool cache_enabled = !directory.empty();
            const uint64_t key = cache_enabled ? cache_key(source, stage, configuration) : 0;

            if (cache_enabled)
            {
                std::vector<uint32_t> cached = load_cached(directory, key, target);
                if (!cached.empty())
                {
                    count([](shader_cache_stats& stats) { ++stats.hits; });
                    return cached;
                }
            }
            const std::string store_key =
                store != nullptr ? shader_binary_key(source, stage, configuration, target) : std::string{};
            if (store != nullptr)
            {
                if (std::optional<shader_binary_store::found> found = store->get(store_key); found.has_value())
                {
                    std::vector<uint32_t> stored = words_of(found->bytes, target);
                    if (!stored.empty())
                    {
                        count(
                            [shared = found->shared](shader_cache_stats& stats)
                            {
                                ++stats.hits;
                                ++stats.store_hits;
                                if (shared)
                                {
                                    ++stats.shared_hits;
                                }
                            });
                        if (cache_enabled)
                        {
                            store_cached(directory, key, target, stored);
                        }
                        return stored;
                    }
                }
            }
            count([](shader_cache_stats& stats) { ++stats.misses; });

            std::vector<uint32_t> spirv = std::forward<Compile>(compile)();
            if (cache_enabled)
            {
                store_cached(directory, key, target, spirv);
            }
            if (store != nullptr)
            {
                store->put(store_key, std::as_bytes(std::span{spirv}));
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

        std::vector<uint32_t> precompiled_variant(std::string_view path,
                                                  shader_stage stage,
                                                  const shader_defines& defines,
                                                  shader_target target)
        {
            const uint64_t key = precompiled_shader_key(path, stage, defines, target);
            std::size_t count = 0;
            const detail::precompiled_shader* table = detail::precompiled_shaders(count);
            // Once, at the first lookup: which table serves the build. The
            // executable alpha_add_game() builds registers exactly one; none
            // fails every lookup below, and a second replaces the first.
            static std::once_flag reported;
            std::call_once(reported,
                           [count]
                           {
                               if (detail::registrations == 0)
                               {
                                   LOG_ERR("Shader variants: the executable registered no table of precompiled "
                                           "variants, and this build compiles no shader at run time");
                               }
                               else if (detail::registrations > 1)
                               {
                                   LOG_WRN("Shader variants: %zu tables were registered; the last, of %zu "
                                           "variants, serves",
                                           detail::registrations,
                                           count);
                               }
                               else
                               {
                                   LOG_INF("Shader variants: %zu precompiled variants", count);
                               }
                           });
            const detail::precompiled_shader* end = table + count;
            const detail::precompiled_shader* found = std::lower_bound(
                table,
                end,
                key,
                [](const detail::precompiled_shader& entry, uint64_t value) { return entry.key < value; });
            if (found == end || found->key != key)
            {
                const std::string message =
                    "shader variant " + describe_variant(path, stage, defines) + " (" +
                    std::string{shader_target_name(target)} + ")" +
                    " was not compiled into this build, which compiles no shader at run time; list it in "
                    "the game's variants.json (scripts/record_shader_variants.py --game records them), or match its "
                    "source to the one the build compiled";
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
                                         shader_stage::compute,
                                         shader_stage::task,
                                         shader_stage::mesh})
        {
            if (name == stage_name(stage))
            {
                return stage;
            }
        }
        return std::nullopt;
    }

    std::string_view shader_target_name(shader_target target)
    {
        switch (target)
        {
        case shader_target::dxil:
            return "dxil";
        case shader_target::wgsl:
            return "wgsl";
        case shader_target::none:
            return "none";
        case shader_target::spirv:
            break;
        }
        return "spirv";
    }

    uint64_t precompiled_shader_key(std::string_view path,
                                    shader_stage stage,
                                    const shader_defines& defines,
                                    shader_target target)
    {
        core::fnv1a_64_hasher hasher;
        hasher.mix(precompiled_format_tag);
        if (target == shader_target::dxil || target == shader_target::wgsl)
        {
            hasher.mix(shader_target_name(target));
            hasher.mix("\0", 1);
        }
        hasher.mix(path);
        hasher.mix("\0", 1);
        hasher.mix_value(static_cast<int>(stage));
        hasher.mix(defines_text(defines));
        hasher.mix("\0", 1);
        const std::string_view source = shader_library::source(path);
        hasher.mix(source);
        hasher.mix("\0", 1);
        std::vector<std::string> seen;
        mix_includes(path, source, seen, hasher);
        return hasher.value();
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
        case shader_stage::task:
            return "as_main";
        case shader_stage::mesh:
            return "ms_main";
        }
        return "main";
    }

    std::vector<uint32_t>
    compile_hlsl_to_spirv(std::string_view source, shader_stage stage, const shader_compile_options& options)
    {
        return compile_hlsl(source, stage, options, shader_target::spirv);
    }

    std::vector<uint32_t> compile_hlsl(std::string_view source,
                                       shader_stage stage,
                                       const shader_compile_options& options,
                                       shader_target target)
    {
        const std::string name = options.name.empty() ? std::string{"<inline>"} : std::string{options.name};
        const std::string entry_point =
            std::string{options.entry_point.empty() ? default_entry_point(stage) : options.entry_point};

        // The configuration the key hashes: the target, the entry point,
        // then each definition as DXC is handed it.
        std::string configuration = std::string{shader_target_name(target)} + "\n" + entry_point + "\n";
        for (const auto& [define, value] : options.defines)
        {
            configuration += define;
            configuration += '=';
            configuration += value;
            configuration += '\n';
        }

        return compile_cached(
            source,
            stage,
            configuration,
            target,
            [&]
            {
                detail::dxc_output output =
                    detail::compile_with_dxc(source, stage, options.defines, name, entry_point, target);
                if (output.code.empty())
                {
                    fail(name, stage, "failed to compile", output.diagnostics.c_str());
                }
                if (!output.diagnostics.empty())
                {
                    LOG_WRN("shader '%s' (%s): %s", name.c_str(), stage_name(stage), output.diagnostics.c_str());
                }
                return std::move(output.code);
            });
    }

    std::vector<uint32_t> compile_library_shader(std::string_view path,
                                                 shader_stage stage,
                                                 const shader_defines& defines,
                                                 shader_target target)
    {
        if (target == shader_target::none)
        {
            return {};
        }
        record_variant(path, stage, defines);
        if (!runtime_shader_compilation())
        {
            return precompiled_variant(path, stage, defines, target);
        }
        if (target == shader_target::wgsl)
        {
            // WGSL is Tint's translation of the variant's SPIR-V, which the
            // shader cache keeps.
            const std::vector<uint32_t> spirv = compile_library_shader(path, stage, defines, shader_target::spirv);
            const std::string unsupported = wgsl_unsupported_feature(spirv);
            if (!unsupported.empty())
            {
                fail(std::string{path}, stage, ("has no WGSL form: WebGPU has no " + unsupported).c_str(), nullptr);
            }
            std::string error;
            std::optional<std::string> wgsl = wgsl_from_spirv(spirv, error);
            if (!wgsl.has_value())
            {
                fail(std::string{path}, stage, "does not translate to WGSL", error.c_str());
            }
            return wgsl_words(*wgsl);
        }
        const auto ends_with = [path](std::string_view suffix)
        { return path.size() >= suffix.size() && path.substr(path.size() - suffix.size()) == suffix; };
        if (!ends_with(".hlsl"))
        {
            fail(std::string{path}, stage, "is not an HLSL shader (a library path ending in .hlsl)", nullptr);
        }
        shader_compile_options options{};
        options.defines = defines;
        options.name = path;
        return compile_hlsl(shader_library::source(path), stage, options, target);
    }

    std::vector<uint32_t>
    compile_library_shader(const shader_variant& variant, shader_stage stage, shader_target target)
    {
        return compile_library_shader(variant.path, stage, variant.defines, target);
    }

    std::string resolve_shader_include(std::string_view includer, std::string_view name)
    {
        const auto held = [](const std::string& path) { return !path.empty() && shader_library::contains(path); };
        const std::size_t slash = includer.rfind('/');
        if (slash != std::string_view::npos)
        {
            std::string beside{includer.substr(0, slash + 1)};
            beside += name;
            if (held(beside))
            {
                return beside;
            }
        }
        std::string from_root{name};
        if (held(from_root))
        {
            return from_root;
        }
        for (const std::string_view root : shader_include_roots)
        {
            std::string under{root};
            under += '/';
            under += name;
            if (held(under))
            {
                return under;
            }
        }
        return {};
    }

    std::vector<std::string> shader_dependencies(std::string_view path)
    {
        std::vector<std::string> files{std::string{path}};
        // A generated source that does not generate (a material graph saved
        // broken) throws when read; its compile reports why, and until it
        // generates the shader depends on its own path alone.
        try
        {
            if (!shader_library::contains(path))
            {
                return files;
            }
            std::vector<std::string> includes;
            visit_includes(path, shader_library::source(path), includes, [](std::string_view, std::string_view) {});
            files.insert(files.end(), includes.begin(), includes.end());
        }
        catch (const std::exception&)
        {
            return {std::string{path}};
        }
        return files;
    }

    void set_default_shader_cache_directory(const std::filesystem::path& directory)
    {
        cache_state& state = cache();
        const std::lock_guard lock{state.mutex};
        state.default_directory = directory;
    }

    void set_shader_cache_directory(const std::filesystem::path& directory)
    {
        cache_state& state = cache();
        const std::lock_guard lock{state.mutex};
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
        cache_state& state = cache();
        const std::lock_guard lock{state.mutex};
        return state.stats;
    }

    void set_shader_binary_store(shader_binary_store* store)
    {
        cache_state& state = cache();
        const std::lock_guard lock{state.mutex};
        state.store = store;
    }

    shader_binary_store* shader_binary_store_in_use() noexcept
    {
        return cache().store;
    }

    std::string
    shader_binary_key(std::string_view source, shader_stage stage, std::string_view configuration, shader_target target)
    {
        core::sha256 hasher;
        const auto mix = [&hasher](std::string_view text)
        {
            hasher.update(text);
            hasher.update(std::string_view{"\0", 1});
        };
        mix("alphaengine-shader-binary");
        mix(cache_format_tag);
        mix(detail::dxc_version());
        mix(std::to_string(static_cast<int>(stage)));
        mix(configuration);
        mix(shader_target_name(target));
        mix(source);
        std::vector<std::string> seen;
        visit_includes({},
                       source,
                       seen,
                       [&mix](std::string_view name, std::string_view included)
                       {
                           mix(name);
                           mix(included);
                       });
        return core::sha256::to_hex(hasher.finish());
    }
} // namespace rendering_engine::gpu
