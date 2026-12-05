// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "cook"

#include <assets/cook.hpp>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>

#include <nlohmann/json.hpp>

#include <alpha/config.hpp>
#include <assets/asset_database.hpp>
#include <assets/color.hpp>
#include <assets/cooked_model.hpp>
#include <assets/engine_content.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/image.hpp>
#include <assets/ktx2_writer.hpp>
#include <assets/lightmap.hpp>
#include <assets/lightmap_uv.hpp>
#include <assets/mesh_optimize.hpp>
#include <assets/reflection_capture.hpp>
#include <assets/string_table.hpp>
#include <assets/texture_decode.hpp>
#if ALPHA_WITH_PHYSICS
#include <assets/navmesh_data.hpp>
#include <assets/physics_material.hpp>
#endif
#if ALPHA_WITH_AUDIO
#include <assets/audio_encode.hpp>
#endif
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/archive.hpp>

namespace assets
{
    namespace
    {
        constexpr std::string_view k_cooked_directory = cooked_content_directory;

        bool write_bytes(const std::filesystem::path& path, const void* data, std::size_t size)
        {
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
            std::string error;
            if (!core::os::write_file(path, data, size, &error))
            {
                LOG_ERR("cook: could not write %s: %s", core::os::path_to_utf8(path).c_str(), error.c_str());
                return false;
            }
            return true;
        }

        bool copy_asset(const std::filesystem::path& from, const std::filesystem::path& to)
        {
            std::vector<std::byte> bytes;
            std::string error;
            if (!core::os::read_file(from, bytes, &error))
            {
                LOG_ERR("cook: could not read %s: %s", core::os::path_to_utf8(from).c_str(), error.c_str());
                return false;
            }
            return write_bytes(to, bytes.data(), bytes.size());
        }

        // The texture at @p source cooked to KTX2 bytes, per @p settings; empty on failure.
        std::vector<std::byte>
        cook_texture(const std::filesystem::path& source, const std::string& label, const nlohmann::json& settings)
        {
            if (is_ktx2_path(source))
            {
                std::vector<std::byte> bytes;
                std::string error;
                if (!core::os::read_file(source, bytes, &error))
                {
                    LOG_ERR("cook: could not read %s: %s", label.c_str(), error.c_str());
                }
                return bytes;
            }
            const std::string space = settings.value("color_space", std::string{"srgb"});
            if (space != "srgb" && space != "linear")
            {
                LOG_WRN("cook: %s: color_space '%s' is neither \"srgb\" nor \"linear\"; cooked as srgb",
                        label.c_str(),
                        space.c_str());
            }
            const std::string compression = settings.value("compression", std::string{"none"});
            if (compression != "none")
            {
                LOG_WRN("cook: %s: compression '%s' is not one this cook writes yet; cooked uncompressed",
                        label.c_str(),
                        compression.c_str());
            }
            const image pixels{core::os::path_to_utf8(source)};
            return encode_ktx2_rgba8(
                pixels, space == "linear" ? color_space::linear : color_space::srgb, settings.value("mipmaps", true));
        }

        // The model at @p source cooked to a cooked model, its image files
        // named relative to @p source_root behind @p path_prefix; throws on
        // failure.
        std::vector<std::byte> cook_model(const std::filesystem::path& source,
                                          const std::filesystem::path& source_root,
                                          std::string_view path_prefix,
                                          const std::string& label,
                                          const nlohmann::json& settings,
                                          std::size_t& lightmapped)
        {
            const nlohmann::json scale = settings.value("scale", nlohmann::json(1.0));
            if (!scale.is_number() || scale.get<double>() != 1.0)
            {
                LOG_WRN("cook: %s: a model scale other than 1 is not applied yet; cooked at its own scale",
                        label.c_str());
            }
            // A model whose meta asks for lightmap UVs takes them from the
            // file's TEXCOORD_1, else has them generated, before anything
            // reorders its vertices or builds levels that share them.
            const nlohmann::json lightmap = settings.value("lightmap", nlohmann::json(false));
            const nlohmann::json resolution = settings.value("lightmap_resolution", nlohmann::json(64));
            if (!lightmap.is_boolean() || !resolution.is_number_integer() || resolution.get<int64_t>() <= 0 ||
                resolution.get<int64_t>() > 16384)
            {
                throw std::runtime_error{"\"lightmap\" is not true or false, or \"lightmap_resolution\" is not a "
                                         "whole number of texels from 1 to 16384"};
            }
            gltf_import_options import_options;
            import_options.lightmap_uvs = lightmap.get<bool>();
            gltf_document document = import_gltf(source, import_options);
            // Every primitive is reordered for the GPU and given its levels of
            // detail, unless the meta turns either off.
            const bool optimize = settings.value("optimize", true);
            const bool lods = settings.value("lods", true);
            lightmap_uv_options unwrap;
            unwrap.resolution = resolution.get<uint32_t>();
            for (gltf_primitive& primitive : document.primitives)
            {
                if (import_options.lightmap_uvs && primitive.geometry.lightmap_uvs.empty())
                {
                    if (!generate_lightmap_uvs(primitive.geometry, unwrap))
                    {
                        throw std::runtime_error{"could not generate the lightmap UVs of " + primitive.key};
                    }
                    ++lightmapped;
                }
                if (optimize)
                {
                    optimize_mesh(primitive.geometry);
                }
                if (lods)
                {
                    generate_lods(primitive.geometry);
                }
            }
            return write_cooked_model(document, source_root, path_prefix);
        }

        /** @brief An audio asset encoded to the format its meta names, and that format's extension. */
        struct cooked_audio
        {
            std::vector<std::byte> bytes;
            std::string_view extension;
        };

        // The audio asset @p source encoded to the format its meta's
        // @c format names (@c "vorbis", at @c quality, or @c "opus", at
        // @c bitrate kbit/s, resampled as a loop with @c loop), or nullopt to copy it as it is (@c "source",
        // the default, or a build without the engine's audio). Throws when
        // it cannot be decoded or encoded.
        std::optional<cooked_audio>
        cook_audio(const std::filesystem::path& source, const std::string& label, const nlohmann::json& settings)
        {
            const nlohmann::json format_setting = settings.value("format", nlohmann::json("source"));
            const std::string format = format_setting.is_string() ? format_setting.get<std::string>() : std::string{};
            if (format == "source")
            {
                return std::nullopt;
            }
            if (format != "vorbis" && format != "opus")
            {
                LOG_WRN("cook: %s: unknown audio format '%s'; copied as it is", label.c_str(), format.c_str());
                return std::nullopt;
            }
#if ALPHA_WITH_AUDIO
            std::vector<std::byte> bytes;
            std::string error;
            if (!core::os::read_file(source, bytes, &error))
            {
                throw std::runtime_error{"could not be read: " + error};
            }
            const std::optional<pcm_audio> audio = decode_audio(bytes, error);
            if (!audio.has_value())
            {
                throw std::runtime_error{"could not be decoded: " + error};
            }
            cooked_audio cooked;
            if (format == "vorbis")
            {
                const nlohmann::json quality = settings.value("quality", nlohmann::json(0.4));
                cooked.bytes = encode_ogg_vorbis(*audio, quality.is_number() ? quality.get<float>() : 0.4f, error);
                cooked.extension = ".ogg";
            }
            else
            {
                const nlohmann::json bitrate = settings.value("bitrate", nlohmann::json(96));
                const std::uint32_t kbps =
                    bitrate.is_number() ? static_cast<std::uint32_t>(std::max(bitrate.get<double>(), 6.0)) : 96;
                // A clip that plays as a loop is resampled as one.
                const nlohmann::json loop_setting = settings.value("loop", nlohmann::json(false));
                const bool loop = loop_setting.is_boolean() && loop_setting.get<bool>();
                cooked.bytes = encode_ogg_opus(*audio, kbps * 1000, loop, error);
                cooked.extension = ".opus";
            }
            if (cooked.bytes.empty())
            {
                throw std::runtime_error{"could not be encoded: " + error};
            }
            LOG_INF("cook: %s: %zu bytes of %s from %zu (%u Hz, %u channels)",
                    label.c_str(),
                    cooked.bytes.size(),
                    format.c_str(),
                    bytes.size(),
                    audio->sample_rate,
                    audio->channels);
            return cooked;
#else
            (void)source;
            LOG_WRN("cook: %s: the engine is built without audio, so it is not encoded as %s; copied as it is",
                    label.c_str(),
                    format.c_str());
            return std::nullopt;
#endif
        }

        // The string table at @p source in its cooked form; empty on failure.
        std::vector<std::byte> cook_string_table(const std::filesystem::path& source, const std::string& label)
        {
            std::vector<std::byte> bytes;
            std::string error;
            if (!core::os::read_file(source, bytes, &error))
            {
                LOG_ERR("cook: could not read %s: %s", label.c_str(), error.c_str());
                return {};
            }
            const std::optional<string_table> table = read_string_table(bytes, error);
            if (!table)
            {
                LOG_ERR("cook: %s is not a string table: %s", label.c_str(), error.c_str());
                return {};
            }
            return write_cooked_string_table(*table);
        }

        // Whether @p file, an asset of @p importer copied as it is, reads as
        // one; logs the reason when it does not. A physics material is
        // parsed (with the engine's physics); every other asset passes.
        bool check_asset(const std::filesystem::path& file, const std::string& label, const std::string& importer)
        {
#if ALPHA_WITH_PHYSICS
            if (importer == "physics_material")
            {
                std::string text;
                std::string error;
                if (!core::os::read_text_file(file, text))
                {
                    LOG_ERR("cook: %s cannot be read", label.c_str());
                    return false;
                }
                if (!parse_physics_material(text, label, &error).has_value())
                {
                    LOG_ERR("cook: %s is not a physics material: %s", label.c_str(), error.c_str());
                    return false;
                }
            }
#else
            (void)file;
            (void)label;
            (void)importer;
#endif
            return true;
        }

#if ALPHA_WITH_PHYSICS
        // The baked navigation mesh at @p source, checked as it is read and
        // shipped as it is; empty on failure. A mesh baked from a scene that
        // is not among @p scenes is warned about.
        std::vector<std::byte>
        cook_navmesh(const std::filesystem::path& source, const std::string& label, const std::set<std::string>& scenes)
        {
            std::vector<std::byte> bytes;
            std::string error;
            if (!core::os::read_file(source, bytes, &error))
            {
                LOG_ERR("cook: could not read %s: %s", label.c_str(), error.c_str());
                return {};
            }
            const std::optional<navmesh::baked_mesh> baked = navmesh::read_baked_mesh(bytes, error);
            if (!baked)
            {
                LOG_ERR("cook: %s is not a baked navigation mesh: %s", label.c_str(), error.c_str());
                return {};
            }
            if (!scenes.contains(baked->scene))
            {
                LOG_WRN("cook: %s was baked from the scene '%s', which the content does not have",
                        label.c_str(),
                        baked->scene.c_str());
            }
            return bytes;
        }
#endif

        // The baked reflection probe capture at @p source, checked as it is
        // read and shipped as it is; empty on failure.
        std::vector<std::byte> cook_reflection_capture(const std::filesystem::path& source, const std::string& label)
        {
            std::vector<std::byte> bytes;
            std::string error;
            if (!core::os::read_file(source, bytes, &error))
            {
                LOG_ERR("cook: could not read %s: %s", label.c_str(), error.c_str());
                return {};
            }
            if (!decode_reflection_capture(bytes, error).has_value())
            {
                LOG_ERR("cook: %s is not a reflection probe capture: %s", label.c_str(), error.c_str());
                return {};
            }
            return bytes;
        }

        // The baked lightmap at @p source, checked as it is read and shipped
        // as it is; empty on failure.
        std::vector<std::byte> cook_lightmap(const std::filesystem::path& source, const std::string& label)
        {
            std::vector<std::byte> bytes;
            std::string error;
            if (!core::os::read_file(source, bytes, &error))
            {
                LOG_ERR("cook: could not read %s: %s", label.c_str(), error.c_str());
                return {};
            }
            if (!decode_half_float_texture(bytes, error).has_value())
            {
                LOG_ERR("cook: %s is not a lightmap: %s", label.c_str(), error.c_str());
                return {};
            }
            return bytes;
        }

        // Whether assets of @p importer can name other assets in their bytes.
        bool can_reference(const std::string& importer)
        {
            return importer == "scene" || importer == "prefab" || importer == "ui" || importer == "script" ||
                   importer == "shader" || importer == "model";
        }

        // Engine assets the engine loads on a game asset's behalf when its
        // bytes hold the marker, though they do not name the asset.
        struct implied_reference
        {
            std::string_view marker;
            std::string_view asset;
        };
        constexpr implied_reference k_implied_references[] = {
            // A script that makes a UI label draws with the default font
            // when the label names none.
            {"add_label", default_font_path},
        };

        // The engine assets (paths that start with @p lead) the game's
        // assets in @p records use: named by path or by GUID in a game asset
        // that can name others, implied by one (k_implied_references), asked
        // for in @p requested, or used in turn by one of those. Unknown
        // requests are added to @p unknown.
        std::set<std::string> used_engine_assets(const asset_database& database,
                                                 const std::string& lead,
                                                 const std::vector<std::string>& requested,
                                                 std::vector<std::string>& unknown)
        {
            std::vector<const asset_record*> engine_records;
            for (const asset_record& record : database.records())
            {
                if (record.path.starts_with(lead))
                {
                    engine_records.push_back(&record);
                }
            }
            std::set<std::string> used;
            std::vector<const asset_record*> pending;
            const auto use = [&](const asset_record& record)
            {
                if (used.insert(record.path).second)
                {
                    pending.push_back(&record);
                }
            };
            const auto scan = [&](const asset_record& record)
            {
                if (!can_reference(record.importer))
                {
                    return;
                }
                const std::optional<std::filesystem::path> file = database.source_path(record.path);
                std::string text;
                if (!file.has_value() || !core::os::read_text_file(*file, text))
                {
                    return;
                }
                for (const asset_record* engine : engine_records)
                {
                    if (text.find(engine->path) != std::string::npos ||
                        text.find(engine->guid.to_string()) != std::string::npos)
                    {
                        use(*engine);
                    }
                }
                for (const implied_reference& implied : k_implied_references)
                {
                    if (text.find(implied.marker) != std::string::npos)
                    {
                        if (const asset_record* engine = database.find(implied.asset))
                        {
                            use(*engine);
                        }
                    }
                }
            };
            for (const std::string& path : requested)
            {
                if (const asset_record* engine = path.starts_with(lead) ? database.find(path) : nullptr)
                {
                    use(*engine);
                }
                else
                {
                    LOG_ERR("cook: %s is not an asset of the engine's content", path.c_str());
                    unknown.push_back(path);
                }
            }
            for (const asset_record& record : database.records())
            {
                if (!record.path.starts_with(lead))
                {
                    scan(record);
                }
            }
            while (!pending.empty())
            {
                const asset_record* record = pending.back();
                pending.pop_back();
                scan(*record);
            }
            return used;
        }
    } // namespace

    cook_report cook_content(const std::filesystem::path& source,
                             const std::filesystem::path& output_root,
                             const cook_options& options)
    {
        cook_report report;
        // Absolute, so a model's image files, which import as paths beside
        // the model, are written relative to it.
        std::error_code absolute_ec;
        const std::filesystem::path source_root = std::filesystem::absolute(source, absolute_ec).lexically_normal();
        std::filesystem::path engine_root;
        if (!options.engine_root.empty())
        {
            engine_root = std::filesystem::absolute(options.engine_root, absolute_ec).lexically_normal();
        }
        // The roots added beside the game's: the engine's content, of which
        // the cook keeps what the game uses, and the plugins', kept whole.
        struct added_root
        {
            std::string prefix;
            std::filesystem::path root;
            std::string lead;
            bool engine{false};
        };
        std::vector<added_root> added_roots;
        asset_database database{source_root};
        if (!engine_root.empty())
        {
            database.add_root(std::string{engine_content_prefix}, engine_root, true);
            added_roots.push_back(added_root{
                std::string{engine_content_prefix}, engine_root, std::string{engine_content_prefix} + ":/", true});
        }
        for (const cook_plugin_root& plugin : options.plugin_roots)
        {
            const std::filesystem::path root = std::filesystem::absolute(plugin.root, absolute_ec).lexically_normal();
            database.add_root(plugin.name, root, false);
            added_roots.push_back(added_root{plugin.name, root, plugin.name + ":/", false});
        }
        database.scan();
        if (database.cooked())
        {
            LOG_WRN("cook: %s is cooked content already; its assets are copied as they are",
                    core::os::path_to_utf8(source_root).c_str());
        }

        const std::string lead = std::string{engine_content_prefix} + ":/";
        std::set<std::string> engine_used;
        if (!database.cooked())
        {
            engine_used = used_engine_assets(database, lead, options.engine_assets, report.failed);
        }
        else if (!options.engine_assets.empty())
        {
            LOG_WRN("cook: engine assets asked for by name are not added to content that is cooked already");
        }

        // The added root @p path is under, or null for the game's own (and
        // for every asset of content cooked already).
        const auto added_of = [&](const std::string& path) -> const added_root*
        {
            if (database.cooked())
            {
                return nullptr;
            }
            for (const added_root& added : added_roots)
            {
                if (path.starts_with(added.lead))
                {
                    return &added;
                }
            }
            return nullptr;
        };

        std::vector<asset_record> records;
        for (const asset_record& record : database.records())
        {
            const added_root* from = added_of(record.path);
            if (from != nullptr && from->engine && !engine_used.contains(record.path))
            {
                continue;
            }
            records.push_back(record);
        }
        [[maybe_unused]] std::set<std::string> scenes;
        for (const asset_record& record : records)
        {
            if (record.importer == "scene")
            {
                scenes.insert(record.path);
            }
        }
        // An engine or plugin asset the game overrides with its own
        // <prefix>/<path> is not cooked: the manifest gives it the
        // override's cooked file, and the VFS reads the override's source
        // by its <prefix>:/<path>.
        const auto override_of = [&](const asset_record& record) -> std::string
        {
            const added_root* from = added_of(record.path);
            if (from == nullptr)
            {
                return {};
            }
            std::string path = from->prefix + "/" + record.path.substr(from->lead.size());
            return database.find(path) != nullptr ? path : std::string{};
        };
        // An engine or plugin asset the game overrides, by its index in
        // records and the path of the game's override.
        struct overridden_asset
        {
            std::size_t index;
            std::string game_path;
        };
        std::vector<overridden_asset> overridden;
        for (std::size_t index = 0; index < records.size(); ++index)
        {
            asset_record& record = records[index];
            const added_root* from = added_of(record.path);
            const bool engine = from != nullptr && from->engine;
            std::vector<std::string>& kept = engine ? report.engine_assets : report.plugin_assets;
            if (std::string game_path = override_of(record); !game_path.empty())
            {
                LOG_INF("cook: %s is overridden by the game's %s", record.path.c_str(), game_path.c_str());
                overridden.push_back(overridden_asset{index, std::move(game_path)});
                kept.push_back(record.path);
                continue;
            }
            const std::optional<std::filesystem::path> source_file = database.source_path(record.path);
            const std::filesystem::path file = source_file.value_or(source_root / core::os::utf8_path(record.path));
            const std::string& label = record.path;
            try
            {
                if (record.importer == "texture" || record.importer == "model" || record.importer == "strings" ||
                    record.importer == "reflection_capture" || record.importer == "lightmap" ||
                    (alpha::config::physics && record.importer == "navmesh"))
                {
                    std::vector<std::byte> bytes;
                    std::string_view extension;
                    std::size_t* count = nullptr;
                    if (record.importer == "texture")
                    {
                        bytes = cook_texture(file, label, record.settings);
                        extension = ".ktx2";
                        count = &report.textures;
                    }
                    else if (record.importer == "model")
                    {
                        bytes = cook_model(file,
                                           from != nullptr ? from->root : source_root,
                                           from != nullptr ? std::string_view{from->prefix} : std::string_view{},
                                           label,
                                           record.settings,
                                           report.lightmapped_meshes);
                        extension = ".amodel";
                        count = &report.models;
                    }
                    else if (record.importer == "strings")
                    {
                        bytes = cook_string_table(file, label);
                        extension = ".astr";
                        count = &report.string_tables;
                    }
                    else if (record.importer == "reflection_capture")
                    {
                        bytes = cook_reflection_capture(file, label);
                        extension = ".probe.ktx2";
                        count = &report.reflection_captures;
                    }
                    else if (record.importer == "lightmap")
                    {
                        bytes = cook_lightmap(file, label);
                        extension = ".lightmap.ktx2";
                        count = &report.lightmaps;
                    }
                    else
                    {
#if ALPHA_WITH_PHYSICS
                        bytes = cook_navmesh(file, label, scenes);
#endif
                        extension = ".anav";
                        count = &report.navmeshes;
                    }
                    if (bytes.empty())
                    {
                        report.failed.push_back(record.path);
                        continue;
                    }
                    const std::string cooked =
                        std::string{k_cooked_directory} + "/" + record.guid.to_string() + std::string{extension};
                    if (!write_bytes(output_root / core::os::utf8_path(cooked), bytes.data(), bytes.size()))
                    {
                        report.failed.push_back(record.path);
                        continue;
                    }
                    record.cooked = cooked;
                    ++*count;
                }
                else if (std::optional<cooked_audio> audio =
                             record.importer == "audio" ? cook_audio(file, label, record.settings) : std::nullopt;
                         audio.has_value())
                {
                    const std::string cooked =
                        std::string{k_cooked_directory} + "/" + record.guid.to_string() + std::string{audio->extension};
                    if (!write_bytes(
                            output_root / core::os::utf8_path(cooked), audio->bytes.data(), audio->bytes.size()))
                    {
                        report.failed.push_back(record.path);
                        continue;
                    }
                    record.cooked = cooked;
                    ++report.audio;
                }
                else
                {
                    if (!check_asset(file, label, record.importer))
                    {
                        report.failed.push_back(record.path);
                        continue;
                    }
                    // An engine or plugin asset is copied to
                    // <prefix>/<path>, where the VFS reads <prefix>:/<path>
                    // from the game's content root.
                    const std::string copied =
                        from != nullptr ? from->prefix + "/" + record.path.substr(from->lead.size()) : record.path;
                    if (!copy_asset(file, output_root / core::os::utf8_path(copied)))
                    {
                        report.failed.push_back(record.path);
                        continue;
                    }
                    ++report.copied;
                }
                if (from != nullptr)
                {
                    kept.push_back(record.path);
                }
            }
            catch (const std::exception& error)
            {
                LOG_ERR("cook: %s could not be cooked: %s", label.c_str(), error.what());
                report.failed.push_back(record.path);
            }
        }

        std::unordered_map<std::string, std::string> cooked_by_path;
        for (const asset_record& record : records)
        {
            cooked_by_path.emplace(record.path, record.cooked);
        }
        for (const overridden_asset& entry : overridden)
        {
            if (const auto game = cooked_by_path.find(entry.game_path); game != cooked_by_path.end())
            {
                records[entry.index].cooked = game->second;
            }
        }

        if (!write_asset_manifest(output_root / std::filesystem::path{asset_manifest_name}, records))
        {
            report.failed.emplace_back(asset_manifest_name);
        }
        LOG_INF("cook: %zu textures, %zu models, %zu encoded audio clips, %zu string tables, %zu navigation meshes, "
                "%zu reflection probe captures, %zu lightmaps and %zu other assets "
                "(%zu of them the engine's, %zu the plugins') from %s into %s%s",
                report.textures,
                report.models,
                report.audio,
                report.string_tables,
                report.navmeshes,
                report.reflection_captures,
                report.lightmaps,
                report.copied,
                report.engine_assets.size(),
                report.plugin_assets.size(),
                core::os::path_to_utf8(source_root).c_str(),
                core::os::path_to_utf8(output_root).c_str(),
                report.ok() ? "" : " (some failed)");
        if (report.lightmapped_meshes > 0)
        {
            LOG_INF("cook: %zu meshes given generated lightmap UVs", report.lightmapped_meshes);
        }
        return report;
    }

    bool cook_project(const std::filesystem::path& project,
                      const std::filesystem::path& output_directory,
                      cook_report* report,
                      const cook_options& options)
    {
        std::error_code ec;
        const std::filesystem::path file =
            std::filesystem::is_directory(project, ec) ? project / "project.json" : project;
        const std::string label = core::os::path_to_utf8(file);
        std::string text;
        if (!core::os::read_text_file(file, text))
        {
            LOG_ERR("cook: could not read the project %s", label.c_str());
            return false;
        }
        nlohmann::ordered_json document = nlohmann::ordered_json::parse(text, nullptr, false);
        if (!document.is_object())
        {
            LOG_ERR("cook: %s is not a JSON object", label.c_str());
            return false;
        }
        std::string content = "content";
        if (const auto root = document.find("content_root"); root != document.end())
        {
            if (!root->is_string())
            {
                LOG_ERR("cook: %s: \"content_root\" is not a string", label.c_str());
                return false;
            }
            content = root->get<std::string>();
        }
        const std::filesystem::path source_root = file.parent_path() / core::os::utf8_path(content);

        // The plugins' content the project names, cooked with the game's;
        // the cooked project names none, its plugins' files being in its
        // content root.
        cook_options project_options = options;
        if (const auto plugins = document.find("plugin_content"); plugins != document.end())
        {
            if (!plugins->is_object())
            {
                LOG_ERR("cook: %s: \"plugin_content\" is not an object", label.c_str());
                return false;
            }
            for (const auto& [name, directory] : plugins->items())
            {
                if (!directory.is_string())
                {
                    LOG_ERR(
                        "cook: %s: \"plugin_content\" gives the plugin %s no directory", label.c_str(), name.c_str());
                    return false;
                }
                std::filesystem::path root = core::os::utf8_path(directory.get<std::string>());
                if (root.is_relative())
                {
                    root = file.parent_path() / root;
                }
                project_options.plugin_roots.push_back(cook_plugin_root{name, root});
            }
            document.erase("plugin_content");
        }

        const cook_report cooked = cook_content(source_root, output_directory / "content", project_options);
        if (report != nullptr)
        {
            *report = cooked;
        }
        bool packed = true;
        document["content_root"] = "content";
        if (project_options.archive)
        {
            const std::filesystem::path directory = output_directory / "content";
            const std::filesystem::path archive = output_directory / "content.apak";
            std::string error;
            packed = core::write_archive_from_directory(directory, archive, error);
            if (packed)
            {
                std::filesystem::remove_all(directory, ec);
                document["content_root"] = "content.apak";
                LOG_INF("cook: packed the content into %s", core::os::path_to_utf8(archive).c_str());
            }
            else
            {
                LOG_ERR("cook: could not pack the content into an archive: %s", error.c_str());
            }
        }
        const std::string written = document.dump(4) + "\n";
        const bool project_written = write_bytes(output_directory / "project.json", written.data(), written.size());
        return project_written && packed && cooked.ok();
    }
} // namespace assets
