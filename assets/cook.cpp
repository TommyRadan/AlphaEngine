// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "cook"

#include <assets/cook.hpp>

#include <cstddef>
#include <exception>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <assets/color.hpp>
#include <assets/cooked_model.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/image.hpp>
#include <assets/ktx2_writer.hpp>
#include <assets/mesh_optimize.hpp>
#include <assets/texture_decode.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/archive.hpp>

namespace assets
{
    namespace
    {
        constexpr std::string_view k_cooked_directory = "cooked";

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

        // The model at @p source cooked to a cooked model; throws on failure.
        std::vector<std::byte> cook_model(const std::filesystem::path& source,
                                          const std::filesystem::path& source_root,
                                          const std::string& label,
                                          const nlohmann::json& settings)
        {
            const nlohmann::json scale = settings.value("scale", nlohmann::json(1.0));
            if (!scale.is_number() || scale.get<double>() != 1.0)
            {
                LOG_WRN("cook: %s: a model scale other than 1 is not applied yet; cooked at its own scale",
                        label.c_str());
            }
            gltf_document document = import_gltf(source);
            // Every primitive is reordered for the GPU and given its levels of
            // detail, unless the meta turns either off.
            const bool optimize = settings.value("optimize", true);
            const bool lods = settings.value("lods", true);
            for (gltf_primitive& primitive : document.primitives)
            {
                if (optimize)
                {
                    optimize_mesh(primitive.geometry);
                }
                if (lods)
                {
                    generate_lods(primitive.geometry);
                }
            }
            return write_cooked_model(document, source_root);
        }
    } // namespace

    cook_report cook_content(const std::filesystem::path& source, const std::filesystem::path& output_root)
    {
        cook_report report;
        // Absolute, so a model's image files, which import as paths beside
        // the model, are written relative to it.
        std::error_code absolute_ec;
        const std::filesystem::path source_root = std::filesystem::absolute(source, absolute_ec).lexically_normal();
        asset_database database{source_root};
        database.scan();
        if (database.cooked())
        {
            LOG_WRN("cook: %s is cooked content already; its assets are copied as they are",
                    core::os::path_to_utf8(source_root).c_str());
        }

        std::vector<asset_record> records = database.records();
        for (asset_record& record : records)
        {
            const std::filesystem::path file = source_root / core::os::utf8_path(record.path);
            const std::string& label = record.path;
            try
            {
                if (record.importer == "texture" || record.importer == "model")
                {
                    const bool texture = record.importer == "texture";
                    const std::vector<std::byte> bytes = texture
                                                             ? cook_texture(file, label, record.settings)
                                                             : cook_model(file, source_root, label, record.settings);
                    if (bytes.empty())
                    {
                        report.failed.push_back(record.path);
                        continue;
                    }
                    const std::string cooked = std::string{k_cooked_directory} + "/" + record.guid.to_string() +
                                               (texture ? ".ktx2" : ".amodel");
                    if (!write_bytes(output_root / core::os::utf8_path(cooked), bytes.data(), bytes.size()))
                    {
                        report.failed.push_back(record.path);
                        continue;
                    }
                    record.cooked = cooked;
                    ++(texture ? report.textures : report.models);
                }
                else
                {
                    if (!copy_asset(file, output_root / core::os::utf8_path(record.path)))
                    {
                        report.failed.push_back(record.path);
                        continue;
                    }
                    ++report.copied;
                }
            }
            catch (const std::exception& error)
            {
                LOG_ERR("cook: %s could not be cooked: %s", label.c_str(), error.what());
                report.failed.push_back(record.path);
            }
        }

        if (!write_asset_manifest(output_root / std::filesystem::path{asset_manifest_name}, records))
        {
            report.failed.emplace_back(asset_manifest_name);
        }
        LOG_INF("cook: %zu textures, %zu models and %zu other assets from %s into %s%s",
                report.textures,
                report.models,
                report.copied,
                core::os::path_to_utf8(source_root).c_str(),
                core::os::path_to_utf8(output_root).c_str(),
                report.ok() ? "" : " (some failed)");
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

        const cook_report cooked = cook_content(source_root, output_directory / "content");
        if (report != nullptr)
        {
            *report = cooked;
        }
        bool packed = true;
        document["content_root"] = "content";
        if (options.archive)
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
