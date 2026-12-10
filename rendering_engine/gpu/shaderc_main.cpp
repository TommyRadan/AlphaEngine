// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shaderc_main.cpp
 * @brief @c alpha_shaderc, the build's shader compiler: compiles every
 *        shader variant the manifests list into the table of precompiled
 *        variants (precompiled_shaders.hpp) a game built without runtime
 *        shader compilation links.
 *
 * @code
 * alpha_shaderc [--empty] [--content <dir>]... [--depfile <file>] [--jobs <n>] <variants.json>... <output.cpp>
 * alpha_shaderc --cache-out <dir> [--content <dir>]... [--jobs <n>] <variants.json>...
 * alpha_shaderc --worker <url> --ddc-shared <dir or url> [--token <token>] [--ddc-token <token>]
 * @endcode
 *
 * Either of the first two forms takes @c --coordinator @c <url> with
 * @c --ddc-shared (and @c --ddc, @c --token, @c --ddc-token), to hand its
 * units to the workers of a build coordinator
 * (assets/build_coordinator.hpp, @c alpha_build_coordinator): each unit a
 * worker can compile (all but WGSL) goes to the coordinator with the text
 * of the content files it reads, a worker run as the third form, by the
 * same engine version, build type and compiler, compiles it into the
 * shared derived data cache, and this run takes the units no worker has
 * taken to compile itself. It then compiles every unit as without a
 * coordinator, through that cache, which serves what the workers made, so
 * the output is the same whatever the workers did, and a unit a worker
 * failed or never finished compiles here. A worker compiles one unit at a
 * time until it is stopped; @c --exit-after @c <n> makes it exit on leasing
 * its @c n th unit without completing it, as a worker that dies does.
 *
 * A manifest is a JSON object whose @c variants array holds one object
 * per variant: the library @c path, the @c stage (@ref shader_stage_name)
 * and the @c defines, an array of [name, value] pairs, as
 * @c ALPHAENGINE_SHADER_VARIANTS_OUT records them. A game's table is
 * compiled from two (see @c alpha_add_game in
 * @c cmake/AlphaEngineGame.cmake): the engine's, @c shaders/variants.json,
 * with the variants of its built-in shaders, and the game's own
 * @c variants.json, with those of its content's shaders and any built-in
 * variant the engine's lacks; a variant both list is compiled once. Each
 * is compiled through @ref compile_library_shader, so a path resolves as
 * it does in the engine: an asset shader under a mounted content root's
 * @c shaders/ first (@c --content, which may repeat), a material graph's
 * generated source among them (assets/material_graph.hpp), then the copy
 * embedded at build time; and each is keyed by
 * @ref precompiled_shader_key, the key the engine looks it up by; a DXIL
 * variant's code is its container followed by DXC's reflection of it
 * (@c shader_dxil_reflection.hpp), which the Direct3D 12 backend reads so
 * that a build without runtime shader compilation never loads DXC. The
 * output is a C++ source holding the table, sorted by key, which hands it
 * to the engine through @ref detail::set_precompiled_shaders as the
 * executable starts, rewritten only when its text changes. @c --empty
 * writes a source with no table, which registers none, without reading
 * the manifests, for a build that compiles at run time.
 *
 * Each variant is compiled for each target as a unit of its own, @c --jobs
 * at once (the hardware's threads by default), and the table is sorted by
 * key, so it is the same bytes whatever the number of jobs.
 *
 * @c --depfile writes a Make-style dependency file for the output: the
 * manifests and every file under each content root's @c shaders/, the
 * files a change of which can change the table (the embedded shaders are
 * part of the tool itself).
 *
 * @c --cache-out compiles the variants instead into the entries a tools
 * build keeps them under, SPIR-V and, where the tool compiles it, DXIL, in
 * a derived data store at @c <dir> (assets/derived_data_cache.hpp) keyed
 * by @ref shader_binary_key: the binaries a tools build's shader compiler
 * would put into its binary store, which the engine's @c sdk package
 * ships for the engine's own variants and a tools build seeds its local
 * store from (runtime/shader_binary_cache.hpp). Only a tools build of the
 * tool compiles them as a tools build of the engine does (with debug
 * information), so another refuses the option.
 *
 * Exits 0 when the table was written, 1 when a variant failed to compile
 * or two different variants share a key, and 2 on bad arguments or an
 * unreadable manifest.
 */

#define LOG_CATEGORY "shaderc"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/build_coordinator.hpp>
#include <assets/ddc_http.hpp>
#include <assets/derived_data_cache.hpp>
#include <assets/material_graph.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/version.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shader_compiler_dxc.hpp>
#include <rendering_engine/gpu/shader_library.hpp>
#include <rendering_engine/gpu/shader_library_generators.hpp>
#include <rendering_engine/gpu/wgsl.hpp>
#if defined(ALPHAENGINE_SHADERC_DXIL)
#include <rendering_engine/gpu/shader_dxil_reflection.hpp>
#endif

namespace
{
    namespace gpu = rendering_engine::gpu;

    constexpr const char* k_usage =
        "usage: alpha_shaderc [--empty] [--content <dir>]... [--depfile <file>] [--jobs <n>] <variants.json>...\n"
        "                     <output.cpp>\n"
        "       alpha_shaderc --cache-out <dir> [--content <dir>]... [--jobs <n>] <variants.json>...\n"
        "Compiles every shader variant the manifests list into <output.cpp>, the table of\n"
        "precompiled variants a build without runtime shader compilation links; a variant several\n"
        "manifests list is compiled once. --content mounts a content root whose shaders/ holds\n"
        "asset shaders; --depfile writes the output's dependencies; --empty writes a source with no\n"
        "table. --cache-out writes the variants, compiled as a tools build compiles them, into the\n"
        "derived data store <dir> under the keys a tools build's binary store keeps them by.\n"
        "--jobs compiles <n> variants at once (by default the hardware's threads); the output is the\n"
        "same whatever <n>.\n"
        "       alpha_shaderc --worker <url> --ddc-shared <dir or url> [--token <token>] [--ddc-token <token>]\n"
        "Either form above takes --coordinator <url> with --ddc-shared <dir or url> to hand its units to\n"
        "the workers of alpha_build_coordinator at <url>, which compile them into that shared derived data\n"
        "cache; the output is the same as without one. --worker runs as such a worker until stopped.\n"
        "--token (else ALPHAENGINE_BUILD_COORDINATOR_TOKEN) is the coordinator's, --ddc-token (else\n"
        "ALPHAENGINE_DDC_TOKEN) the cache server's, --ddc <dir> the local store.\n";

    /**
     * @brief A shader binary store over a derived data cache, as a tools build's is: a local store and, where one is
     *        named, a shared folder or a server (assets/ddc_http.hpp).
     */
    class binary_store final : public gpu::shader_binary_store
    {
    public:
        binary_store(const std::filesystem::path& local, const std::string& shared, const std::string& token)
            : m_cache{local,
                      shared.empty() || shared.starts_with("http://") ? std::filesystem::path{}
                                                                      : core::os::utf8_path(shared)}
        {
            if (const std::optional<assets::http_url> url = assets::parse_http_url(shared); url.has_value())
            {
                m_remote = std::make_unique<assets::http_ddc_remote>(*url, token);
                m_cache.set_remote(m_remote.get());
            }
        }

        std::optional<found> get(std::string_view key) override
        {
            std::optional<std::vector<std::byte>> bytes = m_cache.get(key);
            if (!bytes.has_value())
            {
                return std::nullopt;
            }
            return found{std::move(*bytes), false};
        }

        void put(std::string_view key, std::span<const std::byte> bytes) override
        {
            if (!m_cache.put(key, bytes))
            {
                m_failed.store(true);
            }
        }

        /** @brief Whether a put could not be written. */
        bool failed() const noexcept
        {
            return m_failed.load();
        }

    private:
        assets::derived_data_cache m_cache;
        std::unique_ptr<assets::http_ddc_remote> m_remote;
        std::atomic<bool> m_failed{false};
    };

    /** @brief Where the derived data cache is, for a run that reaches one: --ddc, --ddc-shared and --ddc-token. */
    struct store_options
    {
        std::filesystem::path local;
        std::string shared;
        std::string token;
    };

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

    /** @brief A variant a manifest lists. */
    struct manifest_variant
    {
        std::string path;
        gpu::shader_stage stage{gpu::shader_stage::vertex};
        gpu::shader_defines defines;
    };

    // Appends the manifest's variants to @p variants; false when it cannot
    // be read or is malformed, which is reported.
    bool read_manifest(const std::filesystem::path& file, std::vector<manifest_variant>& variants)
    {
        std::ifstream in{file};
        if (!in)
        {
            LOG_ERR("cannot read the manifest %s", file.string().c_str());
            return false;
        }
        const nlohmann::json manifest = nlohmann::json::parse(in, nullptr, false);
        if (manifest.is_discarded() || !manifest.is_object() || !manifest.contains("variants") ||
            !manifest["variants"].is_array())
        {
            LOG_ERR("%s is not a manifest: a JSON object with a \"variants\" array", file.string().c_str());
            return false;
        }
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
                return false;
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
                        return false;
                    }
                    defines.emplace_back(pair[0].get<std::string>(), pair[1].get<std::string>());
                }
            }
            variants.push_back({entry["path"].get<std::string>(), *stage, std::move(defines)});
        }
        return true;
    }

    // A path in a Make-style dependency file, with the characters Make and
    // Ninja read specially escaped.
    std::string depfile_path(const std::filesystem::path& path)
    {
        std::string escaped;
        for (const char c : path.generic_string())
        {
            if (c == ' ' || c == '#')
            {
                escaped += '\\';
            }
            else if (c == '$')
            {
                escaped += '$';
            }
            escaped += c;
        }
        return escaped;
    }

    // The dependency file of @p output: the manifests and every file under
    // each content root's shaders/.
    std::string depfile_text(const std::filesystem::path& output,
                             const std::vector<std::filesystem::path>& manifests,
                             const std::vector<std::filesystem::path>& content_roots)
    {
        std::vector<std::filesystem::path> inputs = manifests;
        for (const std::filesystem::path& root : content_roots)
        {
            std::error_code error;
            const std::filesystem::path shaders = root / "shaders";
            if (!std::filesystem::is_directory(shaders, error))
            {
                continue;
            }
            for (auto it = std::filesystem::recursive_directory_iterator{shaders, error};
                 !error && it != std::filesystem::recursive_directory_iterator{};
                 it.increment(error))
            {
                if (it->is_regular_file(error))
                {
                    inputs.push_back(it->path());
                }
            }
        }
        std::sort(inputs.begin(), inputs.end());
        std::string text = depfile_path(std::filesystem::absolute(output)) + ":";
        for (const std::filesystem::path& input : inputs)
        {
            text += " \\\n  " + depfile_path(std::filesystem::absolute(input));
        }
        return text + "\n";
    }

#if defined(ALPHAENGINE_SHADERC_DXIL)
    // Appends DXC's reflection of a DXIL variant to its code, the record
    // the Direct3D 12 backend reads in place of reflecting it at run time
    // (shader_dxil_reflection.hpp).
    void append_reflection(std::vector<uint32_t>& code)
    {
        gpu::dxil_reflection reflection;
        if (!gpu::detail::reflect_dxil(code, reflection))
        {
            throw std::runtime_error{"DXC cannot reflect the DXIL it compiled"};
        }
        gpu::append_dxil_reflection(code, reflection);
    }
#endif

    std::string table_source(const std::vector<compiled_variant>& variants)
    {
        std::ostringstream out;
        out << "// Generated by alpha_shaderc from the shader variant manifests; do not edit.\n\n"
               "#include <cstdint>\n#include <iterator>\n\n"
               "#include <rendering_engine/gpu/precompiled_shaders.hpp>\n\n"
               "namespace rendering_engine::gpu::detail\n{\n";
        if (variants.empty())
        {
            out << "    // No variant: a build that compiles every shader at run time registers no table.\n";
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
            out << "        };\n\n"
                   "        // Hands the engine the table as the executable starts, before main.\n"
                   "        [[maybe_unused]] const bool registered = (set_precompiled_shaders(table, "
                   "std::size(table)), "
                   "true);\n"
                   "    } // namespace\n";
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

    /** @brief A unit of work: a variant a manifest lists, compiled for one target. */
    struct variant_unit
    {
        const manifest_variant* variant{nullptr};
        gpu::shader_target target{gpu::shader_target::spirv};
    };

    // The units of @p variants for @p targets: a variant listed by more than one manifest (the engine's and a
    // game's) once.
    std::vector<variant_unit> units_of(const std::vector<manifest_variant>& variants,
                                       const std::vector<gpu::shader_target>& targets)
    {
        std::vector<variant_unit> units;
        std::set<std::string> listed;
        for (const manifest_variant& variant : variants)
        {
            if (!listed.insert(describe(variant.path, variant.stage, variant.defines)).second)
            {
                continue;
            }
            for (const gpu::shader_target target : targets)
            {
                units.push_back(variant_unit{&variant, target});
            }
        }
        return units;
    }

    // Runs @p run for every index below @p count, @p jobs at once (the hardware's threads when 0), the calling
    // thread among them. A unit's exception is its own to catch: one that escapes is logged.
    void run_units(std::size_t count, unsigned int jobs, const std::function<void(std::size_t)>& run)
    {
        unsigned int threads = jobs != 0 ? jobs : std::max(1u, std::thread::hardware_concurrency());
        threads = static_cast<unsigned int>(std::min<std::size_t>(threads, count));
        std::atomic<std::size_t> next{0};
        const auto work = [&]
        {
            for (std::size_t at = next.fetch_add(1); at < count; at = next.fetch_add(1))
            {
                try
                {
                    run(at);
                }
                catch (const std::exception& error)
                {
                    LOG_ERR("a unit failed: %s", error.what());
                }
            }
        };
        std::vector<std::thread> workers;
        for (unsigned int i = 1; i < threads; ++i)
        {
            workers.emplace_back(work);
        }
        work();
        for (std::thread& worker : workers)
        {
            worker.join();
        }
    }

    // Mounts the content roots and readies the compiler to compile each variant as the engine resolves it.
    void prepare_compiler(const std::vector<std::filesystem::path>& content_roots)
    {
        for (const std::filesystem::path& root : content_roots)
        {
            core::default_vfs().mount_directory(root);
        }
        // The engine generates a material graph's source the same way, so the
        // variants' keys match the ones it looks them up by.
        gpu::shader_library::register_generator(assets::material_graph_shader_extension,
                                                assets::material_graph_extension,
                                                assets::material_graph_shader_source);
        gpu::set_runtime_shader_compilation(true);
    }

    // -- the build coordinator ---------------------------------------------

    /** @brief The tool a worker registers as and a job names (assets/build_coordinator.hpp). */
    constexpr std::string_view k_tool = "alpha_shaderc";

    // What a worker has to share with a sender to compile its units as it would: the engine's version, whether the
    // tool compiles as a tools build does (with debug information) and the compiler's version.
    std::string tool_version()
    {
#if defined(ALPHAENGINE_TOOLS)
        constexpr std::string_view build = "tools";
#else
        constexpr std::string_view build = "release";
#endif
        return core::version::get_version() + " " + std::string{build} + " " + gpu::detail::dxc_version();
    }

    std::optional<gpu::shader_target> target_from_name(std::string_view name)
    {
        for (const gpu::shader_target target :
             {gpu::shader_target::spirv, gpu::shader_target::dxil, gpu::shader_target::wgsl})
        {
            if (gpu::shader_target_name(target) == name)
            {
                return target;
            }
        }
        return std::nullopt;
    }

    // A unit as a worker reads it: the variant, its target, and the text of every content or override file it reads
    // (the shader and its includes; a generated shader's source), each by the library path it serves and the file
    // under shaders/ it comes from, which the worker lays out as asset shaders of its own. A file the worker's build
    // holds as this one does (an embedded shader) is not sent.
    std::string unit_payload(const variant_unit& unit)
    {
        namespace shader_library = gpu::shader_library;
        const auto& [path, stage, defines] = *unit.variant;
        nlohmann::json files = nlohmann::json::array();
        for (const std::string& file : gpu::shader_dependencies(path))
        {
            const shader_library::shader_origin origin = shader_library::origin(file);
            std::string source;
            std::string text;
            if (origin == shader_library::shader_origin::asset)
            {
                source = shader_library::asset_source_file(file);
                if (!core::default_vfs().read_text_file(std::string{shader_library::asset_directory} + source, text))
                {
                    continue;
                }
            }
            else if (origin == shader_library::shader_origin::override_file)
            {
                source = file;
                text = std::string{shader_library::source(file)};
            }
            else
            {
                continue;
            }
            files.push_back(nlohmann::json::array({file, source, text}));
        }
        nlohmann::json pairs = nlohmann::json::array();
        for (const auto& [name, value] : defines)
        {
            pairs.push_back(nlohmann::json::array({name, value}));
        }
        return nlohmann::json{{"path", path},
                              {"stage", gpu::shader_stage_name(stage)},
                              {"defines", std::move(pairs)},
                              {"target", gpu::shader_target_name(unit.target)},
                              {"files", std::move(files)}}
            .dump();
    }

    // Whether @p file is a relative path that stays below the directory it is joined to.
    bool stays_below(const std::filesystem::path& file)
    {
        if (file.empty() || file.is_absolute() || file.has_root_name())
        {
            return false;
        }
        return std::none_of(file.begin(), file.end(), [](const std::filesystem::path& part) { return part == ".."; });
    }

    // Compiles the unit @p payload describes, its files laid out under @p scratch's shaders/ in place of the files the
    // unit before laid out (@p laid_out: each library path and file), so the compile puts its binary into the store.
    // False, with @p error set, when it does not compile.
    bool run_unit(const std::string& payload,
                  const std::filesystem::path& scratch,
                  std::vector<std::pair<std::string, std::filesystem::path>>& laid_out,
                  std::string& error)
    {
        std::error_code ignored;
        for (const auto& [library_path, file] : laid_out)
        {
            std::filesystem::remove(file, ignored);
            gpu::shader_library::refresh(library_path);
        }
        laid_out.clear();
        try
        {
            const nlohmann::json unit = nlohmann::json::parse(payload);
            const std::optional<gpu::shader_stage> stage =
                gpu::shader_stage_from_name(unit.at("stage").get<std::string>());
            const std::optional<gpu::shader_target> target = target_from_name(unit.at("target").get<std::string>());
            if (!stage.has_value() || !target.has_value())
            {
                error = "the unit names no stage or target this tool knows";
                return false;
            }
            for (const nlohmann::json& entry : unit.at("files"))
            {
                const std::string library_path = entry.at(0).get<std::string>();
                const std::filesystem::path source = core::os::utf8_path(entry.at(1).get<std::string>());
                if (!stays_below(source))
                {
                    error = "the unit names a file outside its shaders: " + entry.at(1).get<std::string>();
                    return false;
                }
                const std::filesystem::path file = scratch / "shaders" / source;
                const std::string text = entry.at(2).get<std::string>();
                std::filesystem::create_directories(file.parent_path(), ignored);
                std::string write_error;
                if (!core::os::write_file(file, text.data(), text.size(), &write_error))
                {
                    error = "cannot lay out " + core::os::path_to_utf8(file) + ": " + write_error;
                    return false;
                }
                laid_out.emplace_back(library_path, file);
                gpu::shader_library::refresh(library_path);
            }
            gpu::shader_defines defines;
            for (const nlohmann::json& pair : unit.at("defines"))
            {
                defines.emplace_back(pair.at(0).get<std::string>(), pair.at(1).get<std::string>());
            }
            gpu::compile_library_shader(unit.at("path").get<std::string>(), *stage, defines, *target);
            return true;
        }
        catch (const std::exception& e)
        {
            error = e.what();
            return false;
        }
    }

    // --worker: compiles the units the coordinator at @p url leases this worker, one at a time, until it is stopped;
    // each binary goes into the shared store @p stores names, which the senders read. With @p exit_after, exits on
    // leasing that many units without completing the last, as a worker that dies part way through a unit would.
    [[noreturn]] void run_worker(const assets::http_url& url,
                                 const std::string& token,
                                 const store_options& stores,
                                 std::size_t exit_after)
    {
        prepare_compiler({});
        const std::filesystem::path scratch =
            std::filesystem::temp_directory_path() / ("alpha_shaderc_worker_" + core::guid::generate().to_string());
        std::error_code ignored;
        std::filesystem::create_directories(scratch / "shaders", ignored);
        core::default_vfs().mount_directory(scratch);
        // Every unit compiles into the shared store: the disk cache, which answers ahead of the store, is off, and the
        // local store is the worker's own, so a hit there is one this worker also put into the shared store.
        gpu::set_shader_cache_directory({});
        binary_store store{scratch / "ddc", stores.shared, stores.token};
        gpu::set_shader_binary_store(&store);

        assets::build_coordinator_client client{url, token};
        const std::string version = tool_version();
        std::optional<std::uint64_t> id;
        std::vector<std::pair<std::string, std::filesystem::path>> laid_out;
        std::size_t leased = 0;
        bool waiting = false;
        for (;;)
        {
            core::logging::flush();
            if (!id.has_value())
            {
                id = client.register_worker(k_tool, version);
                if (!id.has_value())
                {
                    if (!waiting)
                    {
                        LOG_WRN("worker: the coordinator %s cannot be reached; trying again",
                                client.describe().c_str());
                        waiting = true;
                    }
                    std::this_thread::sleep_for(std::chrono::seconds{1});
                    continue;
                }
                waiting = false;
                LOG_INF("worker: worker %llu of %s at %s (%s)",
                        static_cast<unsigned long long>(*id),
                        std::string{k_tool}.c_str(),
                        client.describe().c_str(),
                        version.c_str());
            }
            assets::build_lease lease;
            switch (client.lease(*id, lease))
            {
            case assets::build_coordinator_client::lease_answer::leased:
                break;
            case assets::build_coordinator_client::lease_answer::none:
                std::this_thread::sleep_for(std::chrono::milliseconds{200});
                continue;
            case assets::build_coordinator_client::lease_answer::unknown_worker:
                id.reset();
                continue;
            case assets::build_coordinator_client::lease_answer::unreachable:
                std::this_thread::sleep_for(std::chrono::seconds{1});
                continue;
            }
            if (exit_after != 0 && ++leased >= exit_after)
            {
                LOG_WRN("worker: leaving unit %zu of job %llu without completing it, as --exit-after asks",
                        lease.unit,
                        static_cast<unsigned long long>(lease.job));
                core::logging::flush();
                std::_Exit(3);
            }
            std::string error;
            const bool ok = run_unit(lease.payload, scratch, laid_out, error);
            if (!ok)
            {
                LOG_ERR("worker: unit %zu of job %llu: %s",
                        lease.unit,
                        static_cast<unsigned long long>(lease.job),
                        error.c_str());
            }
            client.complete(*id, lease.job, lease.unit, ok, error);
        }
    }

    // --coordinator: hands the units a worker can compile (all but WGSL, which no store keeps) to the coordinator's
    // workers, and takes the ones still pending to compile here on @p jobs threads, until every one is made or the
    // coordinator is out of reach. Each binary lands in the store the caller installed, so the caller's own pass over
    // the units reads the workers' from there and compiles only what none made.
    void distribute(const std::vector<variant_unit>& units, unsigned int jobs, assets::build_coordinator_client& client)
    {
        std::vector<std::size_t> remote;
        std::vector<std::string> payloads;
        for (std::size_t index = 0; index < units.size(); ++index)
        {
            if (units[index].target != gpu::shader_target::wgsl)
            {
                remote.push_back(index);
                payloads.push_back(unit_payload(units[index]));
            }
        }
        if (remote.empty())
        {
            return;
        }
        const std::optional<std::uint64_t> job = client.submit(k_tool, tool_version(), payloads);
        if (!job.has_value())
        {
            LOG_WRN("the coordinator %s cannot be reached; compiling every unit here", client.describe().c_str());
            return;
        }
        LOG_INF("job %llu: %zu units handed to the coordinator %s",
                static_cast<unsigned long long>(*job),
                remote.size(),
                client.describe().c_str());
        std::atomic<bool> finished{false};
        std::atomic<std::size_t> here{0};
        const unsigned int threads = jobs != 0 ? jobs : std::max(1u, std::thread::hardware_concurrency());
        run_units(
            threads,
            threads,
            [&](std::size_t)
            {
                while (!finished.load())
                {
                    std::size_t unit = 0;
                    bool reached = false;
                    if (client.take(*job, unit, reached) && unit < remote.size())
                    {
                        const variant_unit& taken = units[remote[unit]];
                        // A failure is reported by the caller's pass, which compiles it again; here it
                        // is only noted.
                        try
                        {
                            gpu::compile_library_shader(
                                taken.variant->path, taken.variant->stage, taken.variant->defines, taken.target);
                        }
                        catch (const std::exception& e)
                        {
                            LOG_DBG("%s: %s",
                                    describe(taken.variant->path, taken.variant->stage, taken.variant->defines).c_str(),
                                    e.what());
                        }
                        ++here;
                        continue;
                    }
                    const std::optional<std::vector<assets::build_unit_status>> states =
                        reached ? client.status(*job) : std::nullopt;
                    if (!states.has_value() || std::none_of(states->begin(),
                                                            states->end(),
                                                            [](const assets::build_unit_status& state) {
                                                                return state.state ==
                                                                           assets::build_unit_state::pending ||
                                                                       state.state == assets::build_unit_state::leased;
                                                            }))
                    {
                        finished = true;
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds{100});
                }
            });
        const std::optional<std::vector<assets::build_unit_status>> states = client.status(*job);
        std::size_t made = 0;
        std::size_t failed = 0;
        if (states.has_value())
        {
            for (const assets::build_unit_status& state : *states)
            {
                made += state.state == assets::build_unit_state::done ? 1 : 0;
                failed += state.state == assets::build_unit_state::failed ? 1 : 0;
            }
        }
        else
        {
            LOG_WRN("the coordinator %s went out of reach; compiling the rest here", client.describe().c_str());
        }
        LOG_INF("job %llu: %zu units made by workers, %zu here, %zu failed on a worker",
                static_cast<unsigned long long>(*job),
                made,
                here.load(),
                failed);
        client.finish(*job);
    }

#if defined(ALPHAENGINE_TOOLS)
    // --cache-out: every variant the manifests list compiled into the store at directory, for each target a tools
    // build compiles at run time. 0 when every one was written, 1 when one failed, 2 when a manifest does not read.
    int write_cache(const std::filesystem::path& directory,
                    const std::vector<std::filesystem::path>& manifest_files,
                    const std::vector<std::filesystem::path>& content_roots,
                    unsigned int jobs,
                    const store_options& stores,
                    assets::build_coordinator_client* coordinator)
    {
        std::vector<manifest_variant> variants;
        for (const std::filesystem::path& manifest_file : manifest_files)
        {
            if (!read_manifest(manifest_file, variants))
            {
                return 2;
            }
        }
        prepare_compiler(content_roots);
        // The disk cache answers ahead of the store, which would then be left without the variants it held.
        gpu::set_shader_cache_directory({});
        // The workers' binaries come through the shared store, which the store at directory takes them from.
        binary_store store{directory, coordinator != nullptr ? stores.shared : std::string{}, stores.token};
        gpu::set_shader_binary_store(&store);

        // WGSL is Tint's translation of the SPIR-V at run time, which the store does not keep.
        std::vector<gpu::shader_target> targets;
#if defined(ALPHAENGINE_SHADERC_SPIRV)
        targets.push_back(gpu::shader_target::spirv);
#endif
#if defined(ALPHAENGINE_SHADERC_DXIL)
        targets.push_back(gpu::shader_target::dxil);
#endif
        std::atomic<bool> failed{false};
        std::atomic<std::size_t> written{0};
        const std::vector<variant_unit> units = units_of(variants, targets);
        if (coordinator != nullptr)
        {
            distribute(units, jobs, *coordinator);
        }
        run_units(units.size(),
                  jobs,
                  [&](std::size_t index)
                  {
                      const auto& [path, stage, defines] = *units[index].variant;
                      const gpu::shader_target target = units[index].target;
                      try
                      {
                          gpu::compile_library_shader(path, stage, defines, target);
                          ++written;
                      }
                      catch (const std::exception& e)
                      {
                          LOG_ERR("%s %s: %s",
                                  describe(path, stage, defines).c_str(),
                                  std::string{gpu::shader_target_name(target)}.c_str(),
                                  e.what());
                          failed = true;
                      }
                  });
        gpu::set_shader_binary_store(nullptr);
        if (store.failed())
        {
            LOG_ERR("cannot write the shader cache %s", directory.string().c_str());
            return 1;
        }
        if (failed)
        {
            return 1;
        }
        LOG_INF("%zu shader binaries written into %s", written.load(), directory.string().c_str());
        return 0;
    }
#endif
} // namespace

int main(int argc, char** argv)
{
    bool empty = false;
    std::vector<std::filesystem::path> content_roots;
    std::optional<std::filesystem::path> depfile;
    std::optional<std::filesystem::path> cache_out;
    unsigned int jobs = 0;
    std::optional<std::string> worker_url;
    std::optional<std::string> coordinator_url;
    std::optional<std::string> coordinator_token;
    std::optional<std::string> ddc_token;
    std::size_t exit_after = 0;
    store_options stores;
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
        else if (argument == "--depfile" && i + 1 < argc)
        {
            depfile.emplace(argv[++i]);
        }
        else if (argument == "--cache-out" && i + 1 < argc)
        {
            cache_out.emplace(argv[++i]);
        }
        else if ((argument == "--jobs" || argument == "--exit-after") && i + 1 < argc)
        {
            const std::string_view value{argv[++i]};
            const bool parsed =
                argument == "--jobs"
                    ? std::from_chars(value.data(), value.data() + value.size(), jobs).ec == std::errc{}
                    : std::from_chars(value.data(), value.data() + value.size(), exit_after).ec == std::errc{};
            if (!parsed)
            {
                std::fputs(k_usage, stderr);
                return 2;
            }
        }
        else if (argument == "--worker" && i + 1 < argc)
        {
            worker_url = argv[++i];
        }
        else if (argument == "--coordinator" && i + 1 < argc)
        {
            coordinator_url = argv[++i];
        }
        else if (argument == "--token" && i + 1 < argc)
        {
            coordinator_token = argv[++i];
        }
        else if (argument == "--ddc" && i + 1 < argc)
        {
            stores.local = core::os::utf8_path(argv[++i]);
        }
        else if (argument == "--ddc-shared" && i + 1 < argc)
        {
            stores.shared = argv[++i];
        }
        else if (argument == "--ddc-token" && i + 1 < argc)
        {
            ddc_token = argv[++i];
        }
        else
        {
            positional.push_back(argument);
        }
    }
    // A worker reads no manifest; a sender and a worker reach the shared store the units' binaries travel through.
    const bool bad_worker = worker_url.has_value() && (!positional.empty() || coordinator_url.has_value());
    const bool needs_store = (worker_url.has_value() || coordinator_url.has_value()) && stores.shared.empty();
    if ((!worker_url.has_value() && positional.size() < (cache_out.has_value() ? 1u : 2u)) ||
        (cache_out.has_value() && (empty || depfile.has_value())) || bad_worker || needs_store)
    {
        std::fputs(k_usage, stderr);
        return 2;
    }
    core::logging::init(argc, argv);
    if (!coordinator_token.has_value())
    {
        coordinator_token =
            core::os::environment_variable("ALPHAENGINE_BUILD_COORDINATOR_TOKEN").value_or(std::string{});
    }
    stores.token = ddc_token.value_or(core::os::environment_variable("ALPHAENGINE_DDC_TOKEN").value_or(std::string{}));
    if (stores.shared.starts_with("http://") && !assets::parse_http_url(stores.shared).has_value())
    {
        LOG_ERR("--ddc-shared %s is no http://<host>:<port> URL", stores.shared.c_str());
        return 2;
    }
    if (stores.local.empty())
    {
        stores.local = assets::derived_data_cache::default_local_directory();
    }
    std::optional<assets::build_coordinator_client> coordinator;
    for (const std::optional<std::string>* url : {&worker_url, &coordinator_url})
    {
        if (!url->has_value())
        {
            continue;
        }
        const std::optional<assets::http_url> parsed = assets::parse_http_url(**url);
        if (!parsed.has_value())
        {
            LOG_ERR("%s is no http://<host>:<port> URL of a coordinator", (*url)->c_str());
            return 2;
        }
        if (url == &worker_url)
        {
            run_worker(*parsed, *coordinator_token, stores, exit_after);
        }
        coordinator.emplace(*parsed, *coordinator_token);
    }
    if (cache_out.has_value())
    {
#if defined(ALPHAENGINE_TOOLS)
        return write_cache(*cache_out,
                           {positional.begin(), positional.end()},
                           content_roots,
                           jobs,
                           stores,
                           coordinator.has_value() ? &*coordinator : nullptr);
#else
        LOG_ERR("--cache-out: this alpha_shaderc is not a tools build (Debug, Development), so it does not compile "
                "as a tools build does");
        return 2;
#endif
    }
    const std::vector<std::filesystem::path> manifest_files{positional.begin(), positional.end() - 1};
    const std::filesystem::path output_file{positional.back()};

    // The dependencies are the same whether or not the table is empty, and
    // a build tool reads the file after every run.
    if (depfile.has_value() && !write_if_changed(*depfile, depfile_text(output_file, manifest_files, content_roots)))
    {
        return 1;
    }
    if (empty)
    {
        return write_if_changed(output_file, table_source({})) ? 0 : 1;
    }

    std::vector<manifest_variant> variants;
    for (const std::filesystem::path& manifest_file : manifest_files)
    {
        if (!read_manifest(manifest_file, variants))
        {
            return 2;
        }
    }
    prepare_compiler(content_roots);

    // The code every variant is compiled to, each under its own key: SPIR-V
    // for the Vulkan and Metal backends, DXIL for the Direct3D 12 one and
    // WGSL, Tint's translation of the SPIR-V, for the WebGPU one, as the
    // build has them. A variant Tint cannot translate fails the build.
    std::vector<gpu::shader_target> targets;
#if defined(ALPHAENGINE_SHADERC_SPIRV)
    targets.push_back(gpu::shader_target::spirv);
#endif
#if defined(ALPHAENGINE_SHADERC_DXIL)
    targets.push_back(gpu::shader_target::dxil);
#endif
#if defined(ALPHAENGINE_SHADERC_WGSL)
    targets.push_back(gpu::shader_target::wgsl);
#endif
    // Each variant and target is a unit, compiled on jobs threads into a slot of its own; the table is sorted by key
    // after, so it is the same whatever the number of jobs.
    const std::vector<variant_unit> units = units_of(variants, targets);
    // Through a coordinator, the workers' binaries come through the shared store, which the pass below reads.
    std::optional<binary_store> store;
    if (coordinator.has_value())
    {
        store.emplace(stores.local, stores.shared, stores.token);
        gpu::set_shader_binary_store(&*store);
        distribute(units, jobs, *coordinator);
    }
    std::vector<std::optional<compiled_variant>> results(units.size());
    std::atomic<bool> failed{false};
    run_units(
        units.size(),
        jobs,
        [&](std::size_t index)
        {
            const auto& [path, stage, defines] = *units[index].variant;
            const gpu::shader_target target = units[index].target;
            compiled_variant variant;
            variant.description = describe(path, stage, defines) + " " + std::string{gpu::shader_target_name(target)};
            try
            {
#if defined(ALPHAENGINE_SHADERC_WGSL)
                // A variant that needs what WebGPU lacks (a bindless
                // material, a mesh stage, ray queries) is one the WebGPU
                // device never asks for, so the table holds no WGSL for it.
                if (target == gpu::shader_target::wgsl)
                {
                    const std::string unsupported = gpu::wgsl_unsupported_feature(
                        gpu::compile_library_shader(path, stage, defines, gpu::shader_target::spirv));
                    if (!unsupported.empty())
                    {
                        LOG_DBG("%s: left out, WebGPU has no %s", variant.description.c_str(), unsupported.c_str());
                        return;
                    }
                }
#endif
                variant.key = gpu::precompiled_shader_key(path, stage, defines, target);
                variant.words = gpu::compile_library_shader(path, stage, defines, target);
#if defined(ALPHAENGINE_SHADERC_DXIL)
                if (target == gpu::shader_target::dxil)
                {
                    append_reflection(variant.words);
                }
#endif
            }
            catch (const std::exception& e)
            {
                LOG_ERR("%s: %s", variant.description.c_str(), e.what());
                failed = true;
                return;
            }
            results[index] = std::move(variant);
        });
    gpu::set_shader_binary_store(nullptr);
    std::vector<compiled_variant> compiled;
    compiled.reserve(results.size());
    for (std::optional<compiled_variant>& result : results)
    {
        if (result.has_value())
        {
            compiled.push_back(std::move(*result));
        }
    }

    std::sort(compiled.begin(),
              compiled.end(),
              [](const compiled_variant& a, const compiled_variant& b) { return a.key < b.key; });
    for (std::size_t i = 1; i < compiled.size(); ++i)
    {
        if (compiled[i].key == compiled[i - 1].key)
        {
            LOG_ERR("%s and %s share a key", compiled[i - 1].description.c_str(), compiled[i].description.c_str());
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
