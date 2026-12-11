// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/asset_database.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <system_error>
#include <utility>

#include <assets/material_graph.hpp>
#include <assets/sequence.hpp>
#include <assets/visual_script.hpp>
#include <core/hash.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/archive.hpp>

namespace assets
{
    namespace
    {
        constexpr std::string_view k_format = "alphaengine.meta";
        constexpr int k_version = 1;
        constexpr std::string_view k_meta_extension = ".meta";
        constexpr std::string_view k_manifest_format = "alphaengine.asset_manifest";
        constexpr int k_manifest_version = 1;

        std::string lowercase(std::string_view text)
        {
            std::string result{text};
            std::transform(result.begin(),
                           result.end(),
                           result.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return result;
        }

        // A meta file as read from disk: its document (kept whole so unknown
        // keys survive a rewrite) and the fields the database uses.
        struct meta_file
        {
            nlohmann::json document;
            core::guid guid;
            std::string importer;
            std::string source_hash;
        };

        std::optional<meta_file> read_meta(const std::filesystem::path& path)
        {
            std::string text;
            if (!core::os::read_text_file(path, text))
            {
                return std::nullopt;
            }
            nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
            if (!document.is_object() || document.value("format", std::string{}) != k_format ||
                !document.contains("version") || !document["version"].is_number_integer() ||
                document["version"].get<int>() > k_version || !document.contains("guid") ||
                !document["guid"].is_string())
            {
                return std::nullopt;
            }
            const std::optional<core::guid> id = core::guid::parse(document["guid"].get<std::string>());
            if (!id.has_value() || id->is_nil())
            {
                return std::nullopt;
            }
            meta_file meta;
            meta.guid = *id;
            if (const auto importer = document.find("importer"); importer != document.end() && importer->is_string())
            {
                meta.importer = importer->get<std::string>();
            }
            if (const auto hash = document.find("source_hash"); hash != document.end() && hash->is_string())
            {
                meta.source_hash = hash->get<std::string>();
            }
            if (!document.contains("settings") || !document["settings"].is_object())
            {
                document["settings"] = nlohmann::json::object();
            }
            meta.document = std::move(document);
            return meta;
        }

        // The document a meta file holds, with the format's keys first in the
        // order the format lists them and any other key after them.
        std::string meta_text(const nlohmann::json& document)
        {
            nlohmann::ordered_json ordered = nlohmann::ordered_json::object();
            static constexpr std::array<const char*, 6> keys = {
                "format", "version", "guid", "importer", "settings", "source_hash"};
            for (const char* key : keys)
            {
                if (const auto found = document.find(key); found != document.end())
                {
                    ordered[key] = *found;
                }
            }
            for (const auto& [key, value] : document.items())
            {
                if (std::find_if(keys.begin(), keys.end(), [&key](const char* k) { return key == k; }) == keys.end())
                {
                    ordered[key] = value;
                }
            }
            return ordered.dump(4) + "\n";
        }

        bool write_meta(const std::filesystem::path& path, const nlohmann::json& document)
        {
            const std::string text = meta_text(document);
            std::string error;
            if (!core::os::write_file(path, text.data(), text.size(), &error))
            {
                LOG_ERR("asset database: could not write %s: %s", core::os::path_to_utf8(path).c_str(), error.c_str());
                return false;
            }
            return true;
        }

        nlohmann::json new_meta(const core::guid& id, const std::string& importer, const std::string& source_hash)
        {
            nlohmann::json document = nlohmann::json::object();
            document["format"] = k_format;
            document["version"] = k_version;
            document["guid"] = id.to_string();
            document["importer"] = importer;
            document["settings"] = default_import_settings(importer);
            document["source_hash"] = source_hash;
            return document;
        }

        bool is_hidden(const std::filesystem::path& relative)
        {
            return std::any_of(relative.begin(),
                               relative.end(),
                               [](const std::filesystem::path& part)
                               {
                                   const std::string name = core::os::path_to_utf8(part);
                                   return !name.empty() && name.front() == '.' && name != "." && name != "..";
                               });
        }

        // What a scan finds on disk before it decides anything.
        struct found_asset
        {
            std::string path;
            std::string importer;
            std::optional<meta_file> meta;
            // A meta file sits beside the asset but does not read as one.
            bool invalid_meta{false};
        };

        struct found_orphan
        {
            std::string meta_path;
            meta_file meta;
            bool claimed{false};
        };

        std::optional<std::string> hash_file(const std::filesystem::path& path)
        {
            std::string bytes;
            if (!core::os::read_text_file(path, bytes))
            {
                return std::nullopt;
            }
            return source_hash_of(bytes);
        }
    } // namespace

    std::string importer_for(std::string_view file_name)
    {
        const std::string name = lowercase(file_name);
        const auto ends_with = [&name](std::string_view suffix) { return name.ends_with(suffix); };
        if (ends_with(k_meta_extension))
        {
            return {};
        }
        struct claim
        {
            std::string_view extension;
            std::string_view importer;
        };
        // The importers claiming a file by an ending of their own, tried in
        // order before the plain extensions below, which several of these
        // end in.
        static constexpr claim compound_claims[] = {
            {".scene.json", "scene"},
            {".prefab.json", "prefab"},
            {".ui.json", "ui"},
            {".strings.json", "strings"},
            {".physmat.json", "physics_material"},
            {".ragdoll.json", "ragdoll"},
            {".particles.json", "particle_effect"},
            // A groom: how strands grow over a scalp (assets/strands.hpp),
            // which the cook checks and copies.
            {".groom.json", "groom"},
            {".fracture.json", "fracture"},
            {".btree.json", "behavior_tree"},
            {".utility.json", "behavior_tree"},
            {".envquery.json", "env_query"},
            {".motiondb.json", "motion_database"},
            {".animtex.json", "animation_texture"},
            {".sound.json", "sound"},
            {".music.json", "music"},
            {".dialogue.json", "dialogue"},
            {".audiograph.json", "audio_graph"},
            {".face.json", "face"},
            {".visemes.json", "visemes"},
            {".statetree.json", "state_tree"},
            {".probe.ktx2", "reflection_capture"},
            {".lightmap.ktx2", "lightmap"},
            {".irradiance.ktx2", "irradiance_volume"},
            {".navmesh", "navmesh"},
            {".navvolume", "navvolume"},
            {".heightmap.png", "heightmap"},
            {".r16", "heightmap"},
            {".splatmap.png", "splatmap"},
            {".mask.png", "scatter_mask"},
            {".scatter", "scatter"},
            {".animgraph.json", "animation_graph"},
            {".rig.json", "rig_graph"},
            {".world.json", "world"},
            {".foliage.json", "foliage_layer"},
            {".foliage", "foliage"},
            {".icons.json", "icon_atlas"},
            {".uianim.json", "ui_animation"},
        };
        for (const claim& entry : compound_claims)
        {
            if (ends_with(entry.extension))
            {
                return std::string{entry.importer};
            }
        }
        // A graph is named by its exact ending, as the path of the shader
        // generated from it is (material_graph_shader_path), so the
        // importer matches it the same way.
        if (file_name.ends_with(material_graph_extension))
        {
            return "material_graph";
        }
        if (is_visual_script_path(file_name))
        {
            return "visual_script";
        }
        if (is_sequence_path(file_name))
        {
            return "sequence";
        }
        static constexpr claim claims[] = {
            {".png", "texture"},
            {".jpg", "texture"},
            {".jpeg", "texture"},
            {".tga", "texture"},
            {".bmp", "texture"},
            {".ktx2", "texture"},
            {".gltf", "model"},
            {".glb", "model"},
            {".lua", "script"},
            {".wav", "audio"},
            {".ogg", "audio"},
            {".opus", "audio"},
            {".mp3", "audio"},
            {".flac", "audio"},
            // An audio middleware's banks and streamed media (FMOD's .bank,
            // Wwise's .bnk and .wem), which the cook ships as they are and the
            // middleware reads through the VFS (runtime/audio_middleware.hpp).
            {".bank", "audio_bank"},
            {".bnk", "audio_bank"},
            {".wem", "audio_bank"},
            {".uistyle", "ui_style"},
            // An IESNA LM-63 photometric profile (assets/ies_profile.hpp),
            // which the cook bakes into its table.
            {".ies", "ies_profile"},
            // A NanoVDB file of sparse volume grids (assets/volume_grid.hpp),
            // which the cook checks and ships as it is.
            {".nvdb", "volume"},
            {".ttf", "font"},
            {".otf", "font"},
            {".hlsl", "shader"},
            {".hlsli", "shader"},
        };
        for (const claim& entry : claims)
        {
            if (ends_with(entry.extension))
            {
                return std::string{entry.importer};
            }
        }
        return {};
    }

    nlohmann::json default_import_settings(std::string_view importer)
    {
        nlohmann::json settings = nlohmann::json::object();
        if (importer == "texture")
        {
            settings["color_space"] = "srgb";
            settings["mipmaps"] = true;
            settings["compression"] = "none";
        }
        else if (importer == "model")
        {
            settings["scale"] = 1.0;
            // Whether the model's meshes get lightmap UVs, from the cook and a
            // tools build's loose import alike.
            settings["lightmap"] = false;
        }
        else if (importer == "audio")
        {
            // Copied as it is; "vorbis" or "opus" has the cook encode it.
            settings["format"] = "source";
        }
        return settings;
    }

    std::filesystem::path meta_path_for(const std::filesystem::path& asset_path)
    {
        std::filesystem::path meta = asset_path;
        meta += k_meta_extension;
        return meta;
    }

    std::string source_hash_of(std::string_view bytes)
    {
        core::fnv1a_64_hasher hasher;
        std::size_t start = 0;
        for (std::size_t i = 0; i + 1 < bytes.size(); ++i)
        {
            if (bytes[i] == '\r' && bytes[i + 1] == '\n')
            {
                hasher.mix(bytes.substr(start, i - start));
                start = i + 1;
            }
        }
        hasher.mix(bytes.substr(start));
        const uint64_t hash = hasher.value();
        static constexpr char digits[] = "0123456789abcdef";
        std::string text(16, '0');
        for (std::size_t i = 0; i < 16; ++i)
        {
            text[15 - i] = digits[(hash >> (4 * i)) & 0xF];
        }
        return text;
    }

    asset_database::asset_database(std::filesystem::path root, bool writable)
        : m_root{std::move(root)}, m_writable{writable}
    {
    }

    bool write_asset_manifest(const std::filesystem::path& path, const std::vector<asset_record>& records)
    {
        nlohmann::ordered_json entries = nlohmann::ordered_json::array();
        for (const asset_record& record : records)
        {
            nlohmann::ordered_json entry = nlohmann::ordered_json::object();
            entry["guid"] = record.guid.to_string();
            entry["path"] = record.path;
            entry["importer"] = record.importer;
            entry["settings"] = record.settings;
            if (!record.cooked.empty())
            {
                entry["cooked"] = record.cooked;
            }
            entries.push_back(std::move(entry));
        }
        nlohmann::ordered_json document = nlohmann::ordered_json::object();
        document["format"] = k_manifest_format;
        document["version"] = k_manifest_version;
        document["assets"] = std::move(entries);
        const std::string text = document.dump(4) + "\n";
        // The directory may not exist yet: a cook of content that holds no
        // asset writes nothing else into it.
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        std::string error;
        if (!core::os::write_file(path, text.data(), text.size(), &error))
        {
            LOG_ERR("asset manifest: could not write %s: %s", core::os::path_to_utf8(path).c_str(), error.c_str());
            return false;
        }
        return true;
    }

    bool asset_database::read_manifest(const std::filesystem::path& path)
    {
        const std::string label = core::os::path_to_utf8(path);
        std::string text;
        if (!core::os::read_text_file(path, text))
        {
            LOG_ERR("asset database: could not read the asset manifest %s", label.c_str());
            return false;
        }
        return parse_manifest(text, label);
    }

    void asset_database::set_manifest_source(const std::filesystem::path& root, const std::filesystem::path& patch)
    {
        m_manifest_source[root] = patch;
    }

    bool asset_database::read_cooked_root(const std::filesystem::path& root)
    {
        if (const auto source = m_manifest_source.find(root); source != m_manifest_source.end())
        {
            return read_archived_manifest(source->second);
        }
        std::error_code ec;
        if (std::filesystem::is_regular_file(root, ec))
        {
            return read_archived_manifest(root);
        }
        const std::filesystem::path manifest = root / std::filesystem::path{asset_manifest_name};
        if (!std::filesystem::is_regular_file(manifest, ec))
        {
            LOG_ERR("asset database: %s holds no asset manifest", core::os::path_to_utf8(root).c_str());
            return false;
        }
        return read_manifest(manifest);
    }

    void asset_database::read_merged()
    {
        for (const std::filesystem::path& root : m_merged)
        {
            read_cooked_root(root);
        }
    }

    bool asset_database::merge_cooked(const std::filesystem::path& root)
    {
        if (!m_cooked)
        {
            LOG_ERR("asset database: %s is cooked content, which a database of sources does not merge",
                    core::os::path_to_utf8(root).c_str());
            return false;
        }
        if (!read_cooked_root(root))
        {
            return false;
        }
        m_merged.push_back(root);
        return true;
    }

    bool asset_database::read_archived_manifest(const std::filesystem::path& archive)
    {
        const std::string label = core::os::path_to_utf8(archive) + ":" + std::string{asset_manifest_name};
        const core::archive_mount mount{archive};
        std::vector<std::byte> bytes;
        std::string error;
        if (!mount.read(std::string{asset_manifest_name}, bytes, error))
        {
            LOG_ERR("asset database: could not read the asset manifest %s: %s", label.c_str(), error.c_str());
            return false;
        }
        return parse_manifest(std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()}, label);
    }

    bool asset_database::read_mounted_manifest()
    {
        const std::string label = m_root_mount->describe() + ":" + std::string{asset_manifest_name};
        std::vector<std::byte> bytes;
        std::string error;
        if (!m_root_mount->read(std::string{asset_manifest_name}, bytes, error))
        {
            LOG_ERR("asset database: could not read the asset manifest %s: %s", label.c_str(), error.c_str());
            return false;
        }
        return parse_manifest(std::string{reinterpret_cast<const char*>(bytes.data()), bytes.size()}, label);
    }

    bool asset_database::parse_manifest(const std::string& text, const std::string& label)
    {
        const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
        if (!document.is_object() || document.value("format", std::string{}) != k_manifest_format ||
            !document.contains("version") || !document["version"].is_number_integer() ||
            document["version"].get<int>() > k_manifest_version || !document.contains("assets") ||
            !document["assets"].is_array())
        {
            LOG_ERR("asset database: %s is not an asset manifest this build reads", label.c_str());
            return false;
        }
        for (const nlohmann::json& entry : document["assets"])
        {
            const std::optional<core::guid> id =
                entry.is_object() && entry.contains("guid") && entry["guid"].is_string()
                    ? core::guid::parse(entry["guid"].get<std::string>())
                    : std::nullopt;
            if (!id.has_value() || !entry.contains("path") || !entry["path"].is_string() || m_by_guid.contains(*id) ||
                m_by_path.contains(entry["path"].get<std::string>()))
            {
                LOG_WRN("asset database: %s has an entry without a valid, unique GUID and path; skipped",
                        label.c_str());
                continue;
            }
            asset_record record;
            record.guid = *id;
            record.path = entry["path"].get<std::string>();
            record.importer = entry.value("importer", std::string{});
            record.settings = entry.value("settings", nlohmann::json::object());
            record.cooked = entry.value("cooked", std::string{});
            m_by_guid[record.guid] = m_records.size();
            m_by_path[record.path] = m_records.size();
            m_records.push_back(std::move(record));
        }
        LOG_INF("asset database: %zu cooked assets from %s", m_records.size(), label.c_str());
        return true;
    }

    void asset_database::add_root(std::string prefix, std::filesystem::path root, bool writable)
    {
        m_extra_roots.push_back(content_root{std::move(prefix), std::move(root), writable});
    }

    std::optional<std::filesystem::path> asset_database::source_path(std::string_view path) const
    {
        for (const content_root& root : m_extra_roots)
        {
            const std::string lead = root.prefix + ":/";
            if (path.starts_with(lead))
            {
                return root.root / core::os::utf8_path(std::string{path.substr(lead.size())});
            }
        }
        if (path.find(":/") != std::string_view::npos)
        {
            return std::nullopt;
        }
        return m_root / core::os::utf8_path(std::string{path});
    }

    namespace
    {
        // One root a scan walks, and what it found there.
        struct scanned_root
        {
            std::filesystem::path root;
            std::string prefix;
            bool writable{false};
            std::vector<found_asset> assets;
            std::vector<found_orphan> orphans;

            std::filesystem::path native(const std::string& relative) const
            {
                return root / core::os::utf8_path(relative);
            }

            // The path the database lists @p relative under: with the
            // root's prefix (engine:/fonts/a.ttf), or as it is.
            std::string listed(const std::string& relative) const
            {
                return prefix.empty() ? relative : prefix + ":/" + relative;
            }
        };

        // Every asset and meta file under @p scan.root, by relative path; a
        // std::map keeps them in path order, so what the scan decides (which
        // of two copies keeps a GUID) does not depend on the order the
        // directory lists its entries in.
        void gather(scanned_root& scan, scan_report& report)
        {
            std::map<std::string, std::string> asset_importers;
            std::map<std::string, bool> metas;
            std::error_code ec;
            if (std::filesystem::is_directory(scan.root, ec))
            {
                for (auto it =
                         std::filesystem::recursive_directory_iterator{
                             scan.root, std::filesystem::directory_options::skip_permission_denied, ec};
                     !ec && it != std::filesystem::recursive_directory_iterator{};
                     it.increment(ec))
                {
                    const std::filesystem::path relative = it->path().lexically_relative(scan.root);
                    if (is_hidden(relative))
                    {
                        if (it->is_directory(ec))
                        {
                            it.disable_recursion_pending();
                        }
                        continue;
                    }
                    if (!it->is_regular_file(ec))
                    {
                        continue;
                    }
                    const std::string path = core::os::generic_path_to_utf8(relative);
                    const std::string file_name = core::os::path_to_utf8(relative.filename());
                    if (lowercase(file_name).ends_with(k_meta_extension))
                    {
                        metas[path] = true;
                    }
                    else if (std::string importer = importer_for(file_name); !importer.empty())
                    {
                        asset_importers[path] = std::move(importer);
                    }
                }
                if (ec)
                {
                    LOG_WRN("asset database: scanning %s stopped early: %s",
                            core::os::path_to_utf8(scan.root).c_str(),
                            ec.message().c_str());
                }
            }

            for (const auto& [path, importer] : asset_importers)
            {
                found_asset asset{path, importer, std::nullopt};
                const std::string meta_path = path + std::string{k_meta_extension};
                if (const auto meta = metas.find(meta_path); meta != metas.end())
                {
                    meta->second = false;
                    asset.meta = read_meta(scan.native(meta_path));
                    if (!asset.meta.has_value())
                    {
                        LOG_WRN("asset database: %s is not a valid meta file; %s stays out of the database until it "
                                "is fixed or removed",
                                scan.listed(meta_path).c_str(),
                                scan.listed(path).c_str());
                        asset.invalid_meta = true;
                        report.invalid.push_back(scan.listed(meta_path));
                    }
                }
                scan.assets.push_back(std::move(asset));
            }

            for (const auto& [meta_path, unclaimed] : metas)
            {
                if (!unclaimed)
                {
                    continue;
                }
                if (std::optional<meta_file> meta = read_meta(scan.native(meta_path)))
                {
                    scan.orphans.push_back(found_orphan{meta_path, std::move(*meta)});
                }
                else
                {
                    report.invalid.push_back(scan.listed(meta_path));
                }
            }
        }
    } // namespace

    scan_report asset_database::scan()
    {
        scan_report report;
        std::unordered_map<core::guid, std::string> previous_paths;
        for (const asset_record& record : m_records)
        {
            previous_paths[record.guid] = record.path;
        }
        m_records.clear();
        m_by_guid.clear();
        m_by_path.clear();
        m_cooked = false;

        if (m_root_mount != nullptr && !m_manifest_source.contains(m_root) &&
            m_root_mount->exists(std::string{asset_manifest_name}))
        {
            // Cooked content, its manifest read where the root is mounted
            // (unless a content patch's manifest replaces it).
            m_cooked = true;
            read_mounted_manifest();
            read_merged();
            return report;
        }
        std::error_code manifest_ec;
        if (std::filesystem::is_regular_file(m_root, manifest_ec) || m_manifest_source.contains(m_root))
        {
            // Cooked content packed into an archive, its manifest inside, or patched, the top patch's manifest.
            m_cooked = true;
            read_cooked_root(m_root);
            read_merged();
            return report;
        }
        if (const std::filesystem::path manifest = m_root / std::filesystem::path{asset_manifest_name};
            std::filesystem::is_regular_file(manifest, manifest_ec))
        {
            m_cooked = true;
            read_manifest(manifest);
            read_merged();
            return report;
        }

        // The added roots first, the content root last, so the GUIDs the
        // added roots' metas hold win over a copy of one under the content
        // root.
        std::vector<scanned_root> roots;
        roots.reserve(m_extra_roots.size() + 1);
        for (const content_root& root : m_extra_roots)
        {
            roots.push_back(scanned_root{root.root, root.prefix, root.writable && !m_frozen, {}, {}});
        }
        roots.push_back(scanned_root{m_root, std::string{}, m_writable && !m_frozen, {}, {}});
        for (scanned_root& root : roots)
        {
            gather(root, report);
        }

        const auto add_record = [this](const core::guid& id, const std::string& path, const meta_file& meta)
        {
            asset_record record;
            record.guid = id;
            record.path = path;
            record.importer = meta.importer;
            record.settings = meta.document.value("settings", nlohmann::json::object());
            if (const auto labels = meta.document.find("labels"); labels != meta.document.end() && labels->is_array())
            {
                for (const nlohmann::json& label : *labels)
                {
                    if (label.is_string())
                    {
                        record.labels.push_back(label.get<std::string>());
                    }
                }
            }
            m_records.push_back(std::move(record));
        };

        // The GUIDs every meta of every root claims, the orphans' included,
        // so a new GUID or a reassigned copy never takes one an orphan still
        // holds.
        std::unordered_map<core::guid, bool> taken;
        for (const scanned_root& root : roots)
        {
            for (const found_asset& asset : root.assets)
            {
                if (asset.meta.has_value())
                {
                    taken[asset.meta->guid] = false;
                }
            }
            for (const found_orphan& orphan : root.orphans)
            {
                taken[orphan.meta.guid] = false;
            }
        }
        const auto fresh_guid = [&taken]
        {
            core::guid id = core::guid::generate();
            while (taken.contains(id))
            {
                id = core::guid::generate();
            }
            taken[id] = true;
            return id;
        };

        // Pass 1: the assets whose meta sits beside them.
        std::vector<std::pair<scanned_root*, found_asset*>> without_meta;
        for (scanned_root& root : roots)
        {
            for (found_asset& asset : root.assets)
            {
                if (asset.invalid_meta)
                {
                    continue;
                }
                if (!asset.meta.has_value())
                {
                    without_meta.emplace_back(&root, &asset);
                    continue;
                }
                meta_file& meta = *asset.meta;
                bool rewrite = false;
                // Why a writable scan would rewrite the meta, for a frozen one's report.
                std::string why;
                if (bool& used = taken[meta.guid]; used)
                {
                    why = "its meta holds the GUID of another asset";
                    // A copy of an asset that came with its meta: the first
                    // (the added roots before the content root, then path
                    // order) keeps the GUID, this one gets a new one.
                    meta.guid = fresh_guid();
                    meta.document["guid"] = meta.guid.to_string();
                    rewrite = true;
                    report.reassigned.push_back(root.listed(asset.path));
                }
                else
                {
                    used = true;
                }
                if (meta.importer.empty())
                {
                    meta.importer = asset.importer;
                    meta.document["importer"] = meta.importer;
                    rewrite = true;
                    why = "its meta names no importer";
                }
                if (m_frozen)
                {
                    if (const std::optional<std::string> hash = hash_file(root.native(asset.path));
                        why.empty() && hash.has_value() && *hash != meta.source_hash)
                    {
                        why = "its meta's source_hash is not the file's";
                    }
                    if (!why.empty())
                    {
                        report.stale.push_back(root.listed(asset.path) + ": " + why);
                    }
                }
                if (root.writable)
                {
                    if (const std::optional<std::string> hash = hash_file(root.native(asset.path));
                        hash.has_value() && *hash != meta.source_hash)
                    {
                        meta.source_hash = *hash;
                        meta.document["source_hash"] = *hash;
                        rewrite = true;
                    }
                    if (rewrite && !write_meta(root.native(asset.path + std::string{k_meta_extension}), meta.document))
                    {
                        continue;
                    }
                }
                add_record(meta.guid, root.listed(asset.path), meta);
            }
        }

        // Pass 2: the assets without a meta, matched by content against the
        // orphaned metas of their own root, or given a new one.
        for (auto [root, asset] : without_meta)
        {
            const std::optional<std::string> hash = hash_file(root->native(asset->path));
            found_orphan* match = nullptr;
            int matches = 0;
            if (hash.has_value())
            {
                for (found_orphan& orphan : root->orphans)
                {
                    // An orphan whose GUID an asset already holds (its copy,
                    // left behind) cannot give that GUID to a second asset.
                    if (!orphan.claimed && !taken[orphan.meta.guid] && orphan.meta.source_hash == *hash &&
                        orphan.meta.importer == asset->importer)
                    {
                        match = &orphan;
                        ++matches;
                    }
                }
            }
            const std::filesystem::path meta_path = root->native(asset->path + std::string{k_meta_extension});
            if (m_frozen)
            {
                report.stale.push_back(root->listed(asset->path) +
                                       (matches == 1 ? ": it has no meta (an orphaned meta of the same content would "
                                                       "move beside it)"
                                                     : ": it has no meta"));
                if (matches != 1)
                {
                    continue;
                }
            }
            if (matches == 1)
            {
                match->claimed = true;
                if (root->writable)
                {
                    if (!write_meta(meta_path, match->meta.document))
                    {
                        continue;
                    }
                    std::error_code removed;
                    std::filesystem::remove(root->native(match->meta_path), removed);
                }
                LOG_INF(
                    "asset database: %s moved to %s; it keeps GUID %s",
                    root->listed(match->meta_path.substr(0, match->meta_path.size() - k_meta_extension.size())).c_str(),
                    root->listed(asset->path).c_str(),
                    match->meta.guid.to_string().c_str());
                report.moved.push_back(root->listed(asset->path));
                taken[match->meta.guid] = true;
                add_record(match->meta.guid, root->listed(asset->path), match->meta);
                continue;
            }
            if (!root->writable || !hash.has_value())
            {
                LOG_DBG("asset database: %s has no meta file, so no GUID", root->listed(asset->path).c_str());
                continue;
            }
            const core::guid id = fresh_guid();
            meta_file meta;
            meta.guid = id;
            meta.importer = asset->importer;
            meta.source_hash = *hash;
            meta.document = new_meta(id, asset->importer, *hash);
            if (!write_meta(meta_path, meta.document))
            {
                continue;
            }
            report.created.push_back(root->listed(asset->path));
            add_record(id, root->listed(asset->path), meta);
        }

        for (const scanned_root& root : roots)
        {
            for (const found_orphan& orphan : root.orphans)
            {
                if (!orphan.claimed)
                {
                    LOG_WRN("asset database: %s has no asset beside it; left in place",
                            root.listed(orphan.meta_path).c_str());
                    report.orphaned.push_back(root.listed(orphan.meta_path));
                }
            }
        }

        // Keep the records in path order, whichever pass added them.
        std::sort(m_records.begin(),
                  m_records.end(),
                  [](const asset_record& a, const asset_record& b) { return a.path < b.path; });
        m_by_guid.clear();
        m_by_path.clear();
        for (std::size_t i = 0; i < m_records.size(); ++i)
        {
            m_by_guid[m_records[i].guid] = i;
            m_by_path[m_records[i].path] = i;
            const auto previous = previous_paths.find(m_records[i].guid);
            if (previous != previous_paths.end() && previous->second != m_records[i].path)
            {
                m_former_paths[previous->second] = m_records[i].guid;
            }
        }

        LOG_INF("asset database: %zu assets under %s%s (%zu new, %zu moved, %zu reassigned, %zu orphaned metas)",
                m_records.size(),
                core::os::path_to_utf8(m_root).c_str(),
                m_extra_roots.empty() ? "" : " and the roots added to it",
                report.created.size(),
                report.moved.size(),
                report.reassigned.size(),
                report.orphaned.size());
        return report;
    }

    const asset_record* asset_database::find(const core::guid& id) const
    {
        const auto found = m_by_guid.find(id);
        return found != m_by_guid.end() ? &m_records[found->second] : nullptr;
    }

    const asset_record* asset_database::find(std::string_view path) const
    {
        const auto found = m_by_path.find(std::string{path});
        return found != m_by_path.end() ? &m_records[found->second] : nullptr;
    }

    std::optional<std::string> asset_database::path_of(const core::guid& id) const
    {
        const asset_record* record = find(id);
        return record != nullptr ? std::optional<std::string>{record->path} : std::nullopt;
    }

    std::optional<std::string> asset_database::cooked_path_of(std::string_view path) const
    {
        const asset_record* record = find(path);
        return record != nullptr && !record->cooked.empty() ? std::optional<std::string>{record->cooked} : std::nullopt;
    }

    std::optional<core::guid> asset_database::guid_of(std::string_view path) const
    {
        if (const asset_record* record = find(path); record != nullptr)
        {
            return record->guid;
        }
        const auto former = m_former_paths.find(std::string{path});
        if (former != m_former_paths.end() && find(former->second) != nullptr)
        {
            return former->second;
        }
        return std::nullopt;
    }

    bool asset_database::set_import_settings(std::string_view path, const nlohmann::json& settings, std::string& error)
    {
        const auto found = m_by_path.find(std::string{path});
        if (!m_writable || m_cooked)
        {
            error = "the asset database is read-only";
            return false;
        }
        if (found == m_by_path.end())
        {
            error = "'" + std::string{path} + "' is not an asset";
            return false;
        }
        if (!settings.is_object())
        {
            error = "import settings must be an object";
            return false;
        }
        // An added root's asset is written only when that root is writable.
        for (const content_root& root : m_extra_roots)
        {
            if (!root.writable && path.starts_with(root.prefix + ":/"))
            {
                error = "'" + std::string{path} + "' is in a read-only root";
                return false;
            }
        }
        const std::optional<std::filesystem::path> source = source_path(path);
        if (!source.has_value())
        {
            error = "'" + std::string{path} + "' is in no root of the database";
            return false;
        }
        const std::filesystem::path meta_path = meta_path_for(*source);
        std::string text;
        if (!core::os::read_text_file(meta_path, text))
        {
            error = "cannot read the meta of '" + std::string{path} + "'";
            return false;
        }
        nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
        if (!document.is_object())
        {
            error = "the meta of '" + std::string{path} + "' is not a JSON object";
            return false;
        }
        document["settings"] = settings;
        if (!write_meta(meta_path, document))
        {
            error = "cannot write the meta of '" + std::string{path} + "'";
            return false;
        }
        m_records[found->second].settings = settings;
        return true;
    }
} // namespace assets
