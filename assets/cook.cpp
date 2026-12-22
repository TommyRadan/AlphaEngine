// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "cook"

#include <assets/cook.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <alpha/config.hpp>
#include <assets/animation_compression.hpp>
#include <assets/animation_texture.hpp>
#include <assets/asset_database.hpp>
#include <assets/behavior_tree.hpp>
#include <assets/cluster_hierarchy.hpp>
#include <assets/cluster_pages.hpp>
#include <assets/color.hpp>
#include <assets/content_chunks.hpp>
#include <assets/cooked_model.hpp>
#include <assets/derived_data_cache.hpp>
#include <assets/dialogue.hpp>
#include <assets/engine_content.hpp>
#include <assets/env_query.hpp>
#include <assets/face_asset.hpp>
#include <assets/fracture.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/hlod_build.hpp>
#include <assets/ies_profile.hpp>
#include <assets/image.hpp>
#include <assets/irradiance_volume.hpp>
#include <assets/ktx2_writer.hpp>
#include <assets/lightmap.hpp>
#include <assets/lightmap_uv.hpp>
#include <assets/material_graph.hpp>
#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/mesh_optimize.hpp>
#include <assets/model_animation.hpp>
#include <assets/motion_database.hpp>
#include <assets/music.hpp>
#include <assets/particle_effect.hpp>
#include <assets/reflection_capture.hpp>
#include <assets/release_manifest.hpp>
#include <assets/scatter.hpp>
#include <assets/scene_objects.hpp>
#include <assets/sequence.hpp>
#include <assets/sound_container.hpp>
#include <assets/state_tree.hpp>
#include <assets/strands.hpp>
#include <assets/string_table.hpp>
#include <assets/terrain.hpp>
#include <assets/texture_decode.hpp>
#include <assets/utility_asset.hpp>
#include <assets/virtual_texture.hpp>
#include <assets/viseme_track.hpp>
#include <assets/visual_script.hpp>
#include <assets/volume_grid.hpp>
#include <assets/world_layout.hpp>
#include <assets/world_partition.hpp>
#if ALPHA_WITH_PHYSICS
#include <assets/nav_volume.hpp>
#include <assets/navmesh_data.hpp>
#include <assets/physics_material.hpp>
#include <assets/ragdoll.hpp>
#endif
#if ALPHA_WITH_AUDIO
#include <assets/audio_encode.hpp>
#include <assets/audio_graph.hpp>
#endif
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/math/vec4.hpp>
#include <core/os/os.hpp>
#include <core/sha256.hpp>
#include <core/version.hpp>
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

        // The texture at @p source cooked to a virtual texture file
        // (assets/virtual_texture.hpp), cut into the meta's page_size and
        // page_border; empty on failure.
        std::vector<std::byte> cook_virtual_texture(const std::filesystem::path& source,
                                                    const std::string& label,
                                                    const nlohmann::json& settings)
        {
            const std::string space = settings.value("color_space", std::string{"srgb"});
            const std::uint32_t page_size = settings.value("page_size", default_virtual_page_size);
            const std::uint32_t border = settings.value("page_border", default_virtual_page_border);
            const image pixels{core::os::path_to_utf8(source)};
            std::vector<std::byte> bytes = encode_virtual_texture(
                pixels, space == "linear" ? color_space::linear : color_space::srgb, page_size, border);
            if (bytes.empty())
            {
                LOG_ERR("cook: %s: cannot be cut into virtual texture pages of %u texels with a border of %u",
                        label.c_str(),
                        page_size,
                        border);
            }
            return bytes;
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
            std::string error;
            const std::optional<model_lightmap_settings> lightmap = read_model_lightmap_settings(settings, error);
            if (!lightmap.has_value())
            {
                throw std::runtime_error{error};
            }
            const std::optional<model_animation_settings> animation = read_model_animation_settings(settings, error);
            if (!animation.has_value())
            {
                throw std::runtime_error{error};
            }
            gltf_import_options import_options;
            import_options.lightmap_uvs = lightmap->enabled;
            gltf_document document = import_gltf(source, import_options);
            // The meta's animation events, humanoid rig and face rig go into the cooked
            // model, which a cooked build reads them from.
            for (const std::string& clip : apply_animation_events(document, *animation))
            {
                LOG_WRN("cook: %s: no animation is named '%s'; its events are dropped", label.c_str(), clip.c_str());
            }
            for (const std::string& node : apply_humanoid_rig(document, *animation))
            {
                LOG_WRN("cook: %s: no node is named '%s'; its humanoid bone is left out", label.c_str(), node.c_str());
            }
            for (const std::string& node : apply_face_rig(document, *animation))
            {
                LOG_WRN("cook: %s: no node is named '%s'; its face joint is left out", label.c_str(), node.c_str());
            }
            if (lightmap->enabled)
            {
                const std::optional<std::size_t> generated =
                    complete_lightmap_uvs(document.primitives, lightmap->unwrap, error);
                if (!generated.has_value())
                {
                    throw std::runtime_error{error};
                }
                lightmapped += *generated;
            }
            // Every primitive is reordered for the GPU and given its levels of
            // detail and its clusters, unless the meta turns any off.
            const bool optimize = settings.value("optimize", true);
            const bool lods = settings.value("lods", true);
            const bool clusters = settings.value("clusters", true);
            const bool cluster_lods = settings.value("cluster_lods", true);
            const bool cluster_pages = settings.value("cluster_pages", true);
            const bool distance_field = settings.value("distance_field", true);
            distance_field_options field_options;
            field_options.voxels_per_unit = settings.value("distance_field_density", field_options.voxels_per_unit);
            const bool surface_cards = settings.value("surface_cards", true);
            surface_card_options card_options;
            card_options.texels_per_unit = settings.value("surface_card_density", card_options.texels_per_unit);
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
                if (clusters)
                {
                    build_clusters(primitive.geometry);
                    if (cluster_lods)
                    {
                        build_cluster_hierarchy(primitive.geometry);
                        if (cluster_pages)
                        {
                            build_cluster_pages(primitive.geometry);
                        }
                    }
                }
                if (distance_field)
                {
                    primitive.geometry.distance_field = build_mesh_distance_field(primitive.geometry, field_options);
                }
                if (surface_cards)
                {
                    primitive.geometry.surface_cards = build_mesh_surface_cards(primitive.geometry, card_options);
                }
            }
            // The strands' roots name the triangles of the scalp as the cook
            // reordered them.
            for (gltf_strands& strands : document.strands)
            {
                if (strands.scalp != gltf_npos && strands.scalp < document.primitives.size())
                {
                    bind_strand_roots(strands.strands, document.primitives[strands.scalp].geometry);
                }
            }
            // Each animation is compressed within the meta's error bound (or
            // the default one), unless the meta turns compression off.
            std::vector<std::optional<compressed_animation>> compressed;
            compressed.reserve(document.animations.size());
            for (const gltf_animation& clip : document.animations)
            {
                compressed.push_back(compress_animation(document, clip, animation->compression));
                if (!animation->compression.enabled)
                {
                    continue;
                }
                if (const std::optional<compressed_animation>& packed = compressed.back())
                {
                    LOG_DBG("cook: %s: animation '%s' compressed to %zu of %zu keys and %zu of %zu bytes, within "
                            "%.3g m (bound %.3g m)",
                            label.c_str(),
                            clip.name.c_str(),
                            packed->kept_keys,
                            packed->source_keys,
                            packed->kept_bytes,
                            packed->source_bytes,
                            static_cast<double>(packed->error),
                            static_cast<double>(animation->compression.max_error));
                }
                else
                {
                    LOG_DBG("cook: %s: animation '%s' stored as its curves: compression would not hold it within %.3g "
                            "m or would not make it smaller",
                            label.c_str(),
                            clip.name.c_str(),
                            static_cast<double>(animation->compression.max_error));
                }
            }
            return write_cooked_model(document, source_root, path_prefix, compressed);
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

        // The model a motion database's source names: its record, by GUID or
        // by path under the content root, and where its file is; null when
        // the database lacks it or it is no model.
        struct motion_model
        {
            const asset_record* record{nullptr};
            std::filesystem::path file;
        };

        motion_model find_motion_model(const std::string& reference,
                                       const asset_database& database,
                                       const std::filesystem::path& source_root)
        {
            motion_model found;
            if (const std::optional<core::guid> id = core::guid::parse(reference); id.has_value())
            {
                found.record = database.find(*id);
            }
            else
            {
                found.record = database.find(std::string_view{reference});
            }
            if (found.record == nullptr || found.record->importer != "model")
            {
                found.record = nullptr;
                return found;
            }
            found.file = database.source_path(found.record->path)
                             .value_or(source_root / core::os::utf8_path(found.record->path));
            return found;
        }

        // The motion database whose source is @p file, built from the model it
        // names, in its binary form; empty on failure.
        std::vector<std::byte> cook_motion_database(const std::filesystem::path& file,
                                                    const std::string& label,
                                                    const asset_database& database,
                                                    const std::filesystem::path& source_root)
        {
            std::string text;
            if (!core::os::read_text_file(file, text))
            {
                LOG_ERR("cook: could not read %s", label.c_str());
                return {};
            }
            std::string error;
            const std::optional<motion_database_source> source = parse_motion_database_source(text, label, &error);
            if (!source)
            {
                LOG_ERR("cook: %s is not a motion database: %s", label.c_str(), error.c_str());
                return {};
            }
            const motion_model model = find_motion_model(source->model, database, source_root);
            if (model.record == nullptr)
            {
                LOG_ERR("cook: %s names the model '%s', which is not a model of the content",
                        label.c_str(),
                        source->model.c_str());
                return {};
            }
            gltf_document document = import_gltf(model.file);
            const std::optional<model_animation_settings> settings =
                read_model_animation_settings(model.record->settings, error);
            if (!settings)
            {
                LOG_ERR("cook: %s: the animation settings of %s are malformed: %s",
                        label.c_str(),
                        model.record->path.c_str(),
                        error.c_str());
                return {};
            }
            apply_humanoid_rig(document, *settings);
            const std::optional<motion_database> built = build_motion_database(*source, document, &error);
            if (!built)
            {
                LOG_ERR("cook: %s could not be built: %s", label.c_str(), error.c_str());
                return {};
            }
            return write_motion_database(*built);
        }

        // The animation texture whose source is @p file, baked from the model it
        // names, in its binary form; empty on failure.
        std::vector<std::byte> cook_animation_texture(const std::filesystem::path& file,
                                                      const std::string& label,
                                                      const asset_database& database,
                                                      const std::filesystem::path& source_root)
        {
            std::string text;
            if (!core::os::read_text_file(file, text))
            {
                LOG_ERR("cook: could not read %s", label.c_str());
                return {};
            }
            std::string error;
            const std::optional<animation_texture_source> source = parse_animation_texture_source(text, label, &error);
            if (!source)
            {
                LOG_ERR("cook: %s is not an animation texture: %s", label.c_str(), error.c_str());
                return {};
            }
            const motion_model model = find_motion_model(source->model, database, source_root);
            if (model.record == nullptr)
            {
                LOG_ERR("cook: %s names the model '%s', which is not a model of the content",
                        label.c_str(),
                        source->model.c_str());
                return {};
            }
            gltf_document document = import_gltf(model.file);
            if (source->kind == animation_texture_kind::vertices && model.record->settings.value("optimize", true))
            {
                // A vertex texture holds its mesh's vertices in the order the
                // cooked model draws them, which the cook reorders for the
                // GPU (skinned geometry gets no lightmap UVs or clusters).
                for (gltf_primitive& primitive : document.primitives)
                {
                    optimize_mesh(primitive.geometry);
                }
            }
            const std::optional<animation_texture> baked = bake_animation_texture(*source, document, &error);
            if (!baked)
            {
                LOG_ERR("cook: %s could not be baked: %s", label.c_str(), error.c_str());
                return {};
            }
            return write_animation_texture(*baked);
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
        // one; logs the reason when it does not. A behaviour tree, a state
        // tree, an environment query, a world
        // (an engine's or a plugin's, which is copied rather than given
        // HLODs), a particle effect and a physics material (with the
        // engine's physics) are parsed, as are a sequence, a sound
        // container, music, dialogue, an audio graph (compiled), a face and a viseme track, a material graph
        // has to generate its shader and a visual script its Lua; every
        // other asset passes.
        bool check_asset(const std::filesystem::path& file, const std::string& label, const std::string& importer)
        {
            if (importer == "behavior_tree" || importer == "env_query" || importer == "state_tree" ||
                importer == "world" || importer == "material_graph" || importer == "visual_script" ||
                importer == "sequence" || importer == "particle_effect" || importer == "sound" || importer == "music" ||
                importer == "dialogue" || importer == "audio_graph" || importer == "face" || importer == "visemes" ||
                importer == "groom")
            {
                std::string text;
                std::string error;
                if (!core::os::read_text_file(file, text))
                {
                    LOG_ERR("cook: %s cannot be read", label.c_str());
                    return false;
                }
                if (importer == "behavior_tree" && is_utility_asset_path(file.generic_string()) &&
                    !parse_utility_asset(text, label, &error).has_value())
                {
                    LOG_ERR("cook: %s is not a utility asset: %s", label.c_str(), error.c_str());
                    return false;
                }
                if (importer == "behavior_tree" && !is_utility_asset_path(file.generic_string()) &&
                    !parse_behavior_tree(text, label, &error).has_value())
                {
                    LOG_ERR("cook: %s is not a behaviour tree: %s", label.c_str(), error.c_str());
                    return false;
                }
                if (importer == "env_query" && !parse_env_query(text, label, &error).has_value())
                {
                    LOG_ERR("cook: %s is not an environment query: %s", label.c_str(), error.c_str());
                    return false;
                }
                if (importer == "state_tree" && !parse_state_tree(text, label, &error).has_value())
                {
                    LOG_ERR("cook: %s is not a state tree: %s", label.c_str(), error.c_str());
                    return false;
                }
                if (importer == "music" && !parse_music(text, label, error).has_value())
                {
                    LOG_ERR("cook: %s", error.c_str());
                    return false;
                }
#if ALPHA_WITH_AUDIO
                if (importer == "audio_graph" && !load_audio_graph_program(text, label, error).has_value())
                {
                    LOG_ERR("cook: %s", error.c_str());
                    return false;
                }
#endif
                if (importer == "dialogue" && !parse_dialogue(text, label, error).has_value())
                {
                    LOG_ERR("cook: %s", error.c_str());
                    return false;
                }
                if (importer == "face" && !parse_face_asset(text, label, error).has_value())
                {
                    LOG_ERR("cook: %s", error.c_str());
                    return false;
                }
                if (importer == "visemes" && !parse_viseme_track(text, label, error).has_value())
                {
                    LOG_ERR("cook: %s", error.c_str());
                    return false;
                }
                if (importer == "sound" && !parse_sound_container(text, label, error).has_value())
                {
                    LOG_ERR("cook: %s", error.c_str());
                    return false;
                }
                if (importer == "sequence" && !parse_sequence(text, label, error).has_value())
                {
                    LOG_ERR("cook: %s", error.c_str());
                    return false;
                }
                if (importer == "world" && !parse_world_layout(text, &error).has_value())
                {
                    LOG_ERR("cook: %s is not a world: %s", label.c_str(), error.c_str());
                    return false;
                }
                if (importer == "material_graph" && !generate_material_graph(text, label, error).has_value())
                {
                    LOG_ERR("cook: %s is not a material graph: %s", label.c_str(), error.c_str());
                    return false;
                }
                if (importer == "visual_script" && !generate_visual_script(text, label, error).has_value())
                {
                    LOG_ERR("cook: %s is not a visual script: %s", label.c_str(), error.c_str());
                    return false;
                }
                if (importer == "groom" && !parse_groom(text, error).has_value())
                {
                    LOG_ERR("cook: %s is not a groom: %s", label.c_str(), error.c_str());
                    return false;
                }
                if (importer == "particle_effect" && !parse_particle_effect(text, label, &error).has_value())
                {
                    LOG_ERR("cook: %s is not a particle effect: %s", label.c_str(), error.c_str());
                    return false;
                }
                return true;
            }
            if (importer == "heightmap" || importer == "splatmap" || importer == "scatter_mask" ||
                importer == "scatter" || importer == "volume")
            {
                // Shipped as they are: a terrain, and a volume, reads them
                // through the VFS at the same path, cooked or not.
                std::vector<std::byte> bytes;
                std::string error;
                if (!core::os::read_file(file, bytes, &error))
                {
                    LOG_ERR("cook: %s cannot be read: %s", label.c_str(), error.c_str());
                    return false;
                }
                if (importer == "heightmap" && !decode_heightmap(bytes, label, error).has_value())
                {
                    LOG_ERR("cook: %s is not a heightmap: %s", label.c_str(), error.c_str());
                    return false;
                }
                if (importer == "splatmap" || importer == "scatter_mask")
                {
                    try
                    {
                        (void)image{reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()};
                    }
                    catch (const std::exception&)
                    {
                        LOG_ERR("cook: %s is not a %s",
                                label.c_str(),
                                importer == "splatmap" ? "splat map" : "placement mask");
                        return false;
                    }
                }
                if (importer == "volume" && !read_volume(bytes, label, error).has_value())
                {
                    LOG_ERR("cook: %s", error.c_str());
                    return false;
                }
                if (importer == "scatter" && !decode_scatter_placements(bytes, error).has_value())
                {
                    LOG_ERR("cook: %s is not a set of baked placements: %s", label.c_str(), error.c_str());
                    return false;
                }
                return true;
            }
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
            if (importer == "ragdoll")
            {
                std::string text;
                std::string error;
                if (!core::os::read_text_file(file, text))
                {
                    LOG_ERR("cook: %s cannot be read", label.c_str());
                    return false;
                }
                if (!parse_ragdoll(text, label, &error).has_value())
                {
                    LOG_ERR("cook: %s is not a ragdoll: %s", label.c_str(), error.c_str());
                    return false;
                }
            }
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

        // The baked navigation volume at @p source, checked as it is read and
        // shipped as it is; empty on failure. A volume built from a scene that
        // is not among @p scenes is warned about.
        std::vector<std::byte> cook_nav_volume(const std::filesystem::path& source,
                                               const std::string& label,
                                               const std::set<std::string>& scenes)
        {
            std::vector<std::byte> bytes;
            std::string error;
            if (!core::os::read_file(source, bytes, &error))
            {
                LOG_ERR("cook: could not read %s: %s", label.c_str(), error.c_str());
                return {};
            }
            const std::optional<nav_volume::volume> volume = nav_volume::read_volume(bytes, error);
            if (!volume)
            {
                LOG_ERR("cook: %s is not a baked navigation volume: %s", label.c_str(), error.c_str());
                return {};
            }
            if (!volume->scene.empty() && !scenes.contains(volume->scene))
            {
                LOG_WRN("cook: %s was built from the scene '%s', which the content does not have",
                        label.c_str(),
                        volume->scene.c_str());
            }
            return bytes;
        }
#endif

        // The IES light profile at @p source baked into its table, in its
        // cooked form; empty on failure.
        std::vector<std::byte> cook_ies_profile(const std::filesystem::path& source, const std::string& label)
        {
            std::string text;
            if (!core::os::read_text_file(source, text))
            {
                LOG_ERR("cook: could not read %s", label.c_str());
                return {};
            }
            std::string error;
            const std::optional<ies_profile> profile = parse_ies_profile(text, label, &error);
            if (!profile.has_value())
            {
                LOG_ERR("cook: %s is not an IES profile: %s", label.c_str(), error.c_str());
                return {};
            }
            return write_cooked_ies_table(bake_ies_table(*profile));
        }

        // The fracture asset at @p source cut into its pieces, in their
        // cooked form; empty on failure.
        std::vector<std::byte> cook_fracture(const std::filesystem::path& source, const std::string& label)
        {
            std::string text;
            if (!core::os::read_text_file(source, text))
            {
                LOG_ERR("cook: could not read %s", label.c_str());
                return {};
            }
            std::string error;
            const std::optional<fracture_settings> settings = parse_fracture_settings(text, label, &error);
            std::optional<fractured_mesh> fracture =
                settings.has_value() ? build_fracture(*settings, &error) : std::nullopt;
            if (!fracture.has_value())
            {
                LOG_ERR("cook: %s is not a fracture: %s", label.c_str(), error.c_str());
                return {};
            }
            return write_cooked_fracture(*fracture);
        }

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

        // A GUID made from @p text alone, so a cook of the same content gives the same one.
        core::guid stable_guid(std::string_view text)
        {
            // Two FNV-1a hashes of the text from different offset bases, as the GUID's two halves.
            const auto fnv = [text](std::uint64_t hash)
            {
                for (const char c : text)
                {
                    hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001b3ull;
                }
                return hash;
            };
            char hex[33];
            std::snprintf(hex,
                          sizeof(hex),
                          "%016llx%016llx",
                          static_cast<unsigned long long>(fnv(0xcbf29ce484222325ull)),
                          static_cast<unsigned long long>(fnv(0x84222325cbf29ce4ull)));
            return core::guid::parse(hex).value_or(core::guid{});
        }

        // The version of what each processor makes, keyed into its derived data (assets/derived_data_cache.hpp):
        // bump a processor's when its output changes for the same inputs, which retires every entry it made. A
        // cooked model's format version is keyed besides.
        std::uint32_t processor_version(std::string_view processor)
        {
            struct versioned
            {
                std::string_view processor;
                std::uint32_t version;
            };
            static constexpr versioned versions[] = {
                {"texture", 1},
                {"virtual_texture", 1},
                {"model", 4},
                {"strings", 1},
                {"reflection_capture", 1},
                {"lightmap", 1},
                {"irradiance_volume", 1},
                {"fracture", 1},
                {"ies_profile", 1},
                {"navmesh", 1},
                {"navvolume", 1},
                {"audio", 1},
                {"motion_database", 2},
                {"animation_texture", 3},
                // A world cell's HLOD: bump for a change to what builds it from the same files, the HLOD build
                // (assets/hlod_build.hpp) and what it reaches (xatlas, meshoptimizer, the terrain, foliage and
                // prefab readers, the mesh generators, the glTF importer and the texture decoder), the KTX2 writer
                // and the HLOD files' packing; the cooked model format and the tool are keyed besides.
                {"hlod", 4},
                {"hlod_inputs", 1},
                {"hlod_node", 3},
            };
            for (const versioned& entry : versions)
            {
                if (entry.processor == processor)
                {
                    return entry.version;
                }
            }
            return 0;
        }

        // The operating system, keyed into what a processor makes through the C library's maths (see the file
        // comment of cook.hpp), so a cache shared across systems hands each one its own system's bytes.
        constexpr std::string_view k_platform =
#if defined(_WIN32)
            "windows";
#elif defined(__APPLE__)
            "macos";
#else
            "linux";
#endif

        // What cooking a world gives: its cooked file's text, the records of the HLOD models it wrote and how many.
        struct cooked_world
        {
            std::string text;
            std::vector<asset_record> records;
            std::size_t hlods{0};
            std::size_t hlods_reused{0};
            std::size_t partitioned_cells{0};
        };

        // Where an HLOD's files were written, for the level above, which reads them back (read_hlod_written) as it is
        // built, so no level's files are held in memory while the next is built: its cooked model's and textures'
        // paths, the colour it draws with without textures, how many of its triangles are of a terrain's tiles, and
        // the digest of its files, which keys the level above in the derived data cache.
        struct hlod_written
        {
            std::filesystem::path model;
            std::vector<std::filesystem::path> textures;
            core::math::vec4 color{1.0f};
            std::uint64_t tile_triangles{0};
            std::string digest;
            // Whether the cache holds what these files were built from: false for an HLOD built from a file that
            // changed while the world cooked, so one built over it is not stored either.
            bool settled{true};
        };

        // A file an HLOD's build read, as its cell's scene or a file that scene reaches names it: a glTF model
        // (kind "model"), a texture or another file, with the GUID the reference carried, so the path it names
        // now is found again the way the build found it.
        struct hlod_input
        {
            std::string kind;
            std::string path;
            std::string guid;

            auto operator<=>(const hlod_input&) const = default;
        };

        // The files an HLOD is written as: its cooked model and either its three baked textures' KTX2 files
        // (base colour, normal, occlusion-roughness-metalness) or the one colour it draws with, and what the level
        // above needs besides: how many of its triangles are of a terrain's tiles (cell_hlod::tile_triangles). A cell
        // with nothing to merge has none (empty model).
        struct hlod_files
        {
            std::vector<std::byte> model;
            std::vector<std::vector<std::byte>> textures;
            core::math::vec4 color{1.0f};
            std::uint64_t tile_triangles{0};
        };

        // The kinds of section an HLOD's entry in the derived data cache holds, each once at most.
        constexpr std::string_view k_hlod_model_section = "model";
        constexpr std::string_view k_hlod_texture_section = "texture";
        constexpr std::string_view k_hlod_color_section = "color";
        constexpr std::string_view k_hlod_tiles_section = "tile_triangles";

        // @p files as an entry of the derived data cache: sections of a name, its length as four little-endian
        // bytes, a size as eight and the bytes.
        std::vector<std::byte> pack_hlod_files(const hlod_files& files)
        {
            std::vector<std::byte> out;
            const auto put = [&out](std::uint64_t value, int bytes)
            {
                for (int i = 0; i < bytes; ++i)
                {
                    out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xFFu));
                }
            };
            const auto section = [&](std::string_view name, std::span<const std::byte> bytes)
            {
                put(name.size(), 4);
                const auto* begin = reinterpret_cast<const std::byte*>(name.data());
                out.insert(out.end(), begin, begin + name.size());
                put(bytes.size(), 8);
                out.insert(out.end(), bytes.begin(), bytes.end());
            };
            section(k_hlod_model_section, files.model);
            for (const std::vector<std::byte>& texture : files.textures)
            {
                section(k_hlod_texture_section, texture);
            }
            const float color[4] = {files.color.x, files.color.y, files.color.z, files.color.w};
            section(k_hlod_color_section, std::as_bytes(std::span{color}));
            // Eight little-endian bytes.
            std::array<std::byte, 8> tiles{};
            for (std::size_t i = 0; i < tiles.size(); ++i)
            {
                tiles[i] = static_cast<std::byte>((files.tile_triangles >> (8 * i)) & 0xFFu);
            }
            section(k_hlod_tiles_section, tiles);
            return out;
        }

        // The files @p entry holds, or nullopt for an entry that is not one pack_hlod_files wrote.
        std::optional<hlod_files> unpack_hlod_files(std::span<const std::byte> entry)
        {
            hlod_files files;
            std::size_t at = 0;
            const auto take = [&](int bytes) -> std::optional<std::uint64_t>
            {
                if (entry.size() - at < static_cast<std::size_t>(bytes))
                {
                    return std::nullopt;
                }
                std::uint64_t value = 0;
                for (int i = 0; i < bytes; ++i)
                {
                    value |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(entry[at + i])) << (8 * i);
                }
                at += static_cast<std::size_t>(bytes);
                return value;
            };
            bool colored = false;
            bool counted = false;
            while (at < entry.size())
            {
                const std::optional<std::uint64_t> name_size = take(4);
                if (!name_size || entry.size() - at < *name_size)
                {
                    return std::nullopt;
                }
                const std::string name{reinterpret_cast<const char*>(entry.data() + at),
                                       static_cast<std::size_t>(*name_size)};
                at += *name_size;
                const std::optional<std::uint64_t> size = take(8);
                if (!size || entry.size() - at < *size)
                {
                    return std::nullopt;
                }
                const std::span<const std::byte> bytes = entry.subspan(at, *size);
                at += *size;
                if (name == k_hlod_model_section)
                {
                    files.model.assign(bytes.begin(), bytes.end());
                }
                else if (name == k_hlod_texture_section)
                {
                    files.textures.emplace_back(bytes.begin(), bytes.end());
                }
                else if (name == k_hlod_color_section && bytes.size() == 4 * sizeof(float))
                {
                    float color[4];
                    std::memcpy(color, bytes.data(), sizeof(color));
                    files.color = {color[0], color[1], color[2], color[3]};
                    colored = true;
                }
                else if (name == k_hlod_tiles_section && bytes.size() == 8)
                {
                    for (std::size_t i = 0; i < bytes.size(); ++i)
                    {
                        files.tile_triangles |= std::to_integer<std::uint64_t>(bytes[i]) << (8 * i);
                    }
                    counted = true;
                }
                else
                {
                    return std::nullopt;
                }
            }
            if (!colored || !counted || (!files.textures.empty() && files.textures.size() != 3))
            {
                return std::nullopt;
            }
            return files;
        }

        // The files @p where names, read back as they were written; nullopt when one cannot be read.
        std::optional<hlod_files> read_hlod_written(const hlod_written& where)
        {
            hlod_files files;
            files.color = where.color;
            files.tile_triangles = where.tile_triangles;
            if (!core::os::read_file(where.model, files.model))
            {
                return std::nullopt;
            }
            for (const std::filesystem::path& texture : where.textures)
            {
                if (!core::os::read_file(texture, files.textures.emplace_back()))
                {
                    return std::nullopt;
                }
            }
            return files;
        }

        // The files @p hlod is written as (hlod_files): its mesh as a cooked model of one node named @p node_name
        // under the document identity of @p model, its baked textures as KTX2 files and its colour.
        hlod_files encode_hlod(cell_hlod hlod,
                               const std::string& model,
                               const std::string& node_name,
                               const std::filesystem::path& source_root)
        {
            hlod_files files;
            gltf_document document;
            document.identity = "gltf:" + model;
            gltf_primitive primitive;
            primitive.key = document.identity + "#mesh0/prim0";
            primitive.geometry = std::move(hlod.mesh);
            document.primitives.push_back(std::move(primitive));
            gltf_node node;
            node.name = node_name;
            node.primitives.push_back(0);
            document.nodes.push_back(std::move(node));
            document.root_nodes.push_back(0);
            files.model = write_cooked_model(document, source_root);
            if (hlod.textures)
            {
                files.textures.push_back(encode_ktx2_rgba8(hlod.textures->base_color, color_space::srgb, true));
                files.textures.push_back(encode_ktx2_rgba8(hlod.textures->normal, color_space::linear, true));
                files.textures.push_back(encode_ktx2_rgba8(hlod.textures->orm, color_space::linear, true));
            }
            files.color = hlod.base_color;
            files.tile_triangles = hlod.tile_triangles;
            return files;
        }

        // The HLOD @p files hold, read back as a coarser level builds from it (encode_hlod's inverse: the mesh of
        // its model, @p model, and its textures' base levels); nullopt for files that do not read back.
        std::optional<cell_hlod> decode_hlod(const hlod_files& files, const std::string& model)
        {
            try
            {
                const std::string_view bytes{reinterpret_cast<const char*>(files.model.data()), files.model.size()};
                gltf_document document = read_cooked_model(
                    bytes, core::os::utf8_path(model), [](const std::string&) { return std::optional<image>{}; });
                if (document.primitives.empty())
                {
                    return std::nullopt;
                }
                cell_hlod hlod;
                hlod.mesh = std::move(document.primitives.front().geometry);
                hlod.base_color = files.color;
                hlod.tile_triangles = static_cast<std::size_t>(files.tile_triangles);
                if (files.textures.size() == 3)
                {
                    const color_space spaces[3] = {color_space::srgb, color_space::linear, color_space::linear};
                    image maps[3];
                    for (std::size_t map = 0; map < 3; ++map)
                    {
                        decoded_texture decoded = decode_ktx2(files.textures[map].data(),
                                                              files.textures[map].size(),
                                                              spaces[map],
                                                              compressed_format_support{},
                                                              model);
                        if (!decoded.has_levels())
                        {
                            maps[map] = std::move(decoded.image);
                            continue;
                        }
                        const std::vector<std::byte>& level = decoded.levels.front();
                        if (level.size() != static_cast<std::size_t>(decoded.width) * decoded.height * 4u)
                        {
                            return std::nullopt;
                        }
                        auto* texels = new color[static_cast<std::size_t>(decoded.width) * decoded.height];
                        std::memcpy(texels, level.data(), level.size());
                        maps[map] = image{decoded.width, decoded.height, texels};
                    }
                    hlod.textures = hlod_textures{
                        .base_color = std::move(maps[0]), .normal = std::move(maps[1]), .orm = std::move(maps[2])};
                }
                return hlod;
            }
            catch (const std::exception&)
            {
                return std::nullopt;
            }
        }

        // Cooks the world @p world, read from @p file: a world edited as one (its "objects",
        // assets/world_partition.hpp) is partitioned again first, its cells and persistent level written whole as
        // <world>.partition/<name>.scene.json in place of those it lists; then it builds each cell's HLOD
        // (assets/hlod_build.hpp) from its scene's static meshes and writes, under @p output_root, the HLOD as a cooked
        // model and a scene of one node drawing it, which the cooked world's cell names as its "hlod". Each HLOD's
        // files are named by a GUID made from the world's and the cell's names, never by the cell's name itself. A
        // world with no HLOD distance draws no HLOD, so it gets none; a cell with nothing to merge, or whose scene
        // cannot be read, gets none (the latter warned about). Nullopt, logged, when the world does not parse or an
        // HLOD cannot be written, with what it wrote removed.
        //
        // With @p cache, a cell's HLOD is built again only when what it is built from changed: the cache keeps,
        // under the key of the cell's scene text, the files its last build read (hlod_input), and, under the key
        // of that text and those files' bytes, the files the build gave (hlod_files), which are written as they
        // are; a cell whose scene and every file it read are as they were takes them from there.
        std::optional<cooked_world> cook_world(const std::filesystem::path& file,
                                               const asset_record& world,
                                               const asset_database& database,
                                               const std::filesystem::path& source_root,
                                               const std::filesystem::path& output_root,
                                               derived_data_cache* cache)
        {
            const std::string& label = world.path;
            std::string text;
            std::string error;
            if (!core::os::read_text_file(file, text))
            {
                LOG_ERR("cook: %s cannot be read", label.c_str());
                return std::nullopt;
            }
            std::optional<world_layout> layout = parse_world_layout(text, &error);
            if (!layout)
            {
                LOG_ERR("cook: %s is not a world: %s", label.c_str(), error.c_str());
                return std::nullopt;
            }
            cooked_world cooked;
            // The editor-only data layers ship with no part: what a partition below makes of them is dropped too.
            std::set<std::string> editor_only;
            for (const world_data_layer& layer : layout->data_layers)
            {
                if (layer.editor_only)
                {
                    editor_only.insert(layer.name);
                }
            }
            // The partition reads every layer the objects name, editor-only ones included.
            const world_layout edited = *layout;
            strip_editor_only_layers(*layout);
            if (layout->streaming.hlod_distance <= 0.0f && layout->objects.empty())
            {
                LOG_INF("cook: %s has no HLOD distance, so its cells get no HLOD", label.c_str());
                cooked.text = to_json(*layout);
                return cooked;
            }
            const auto source_of = [&](const std::string& path)
            { return database.source_path(path).value_or(source_root / core::os::utf8_path(path)); };
            // The path a reference given by @p guid names its file by now, or @p path when the database does not
            // know the GUID: a renamed asset is still found.
            const auto current_path = [&](const std::string& path, const std::string& guid)
            {
                if (const std::optional<core::guid> id = core::guid::parse(guid))
                {
                    if (std::optional<std::string> now = database.path_of(*id))
                    {
                        return *now;
                    }
                }
                return path;
            };

            // The files the HLOD being built reads, in the order it first asks for each; none while no HLOD is
            // built (the partition asks for meshes too).
            std::vector<hlod_input>* reading = nullptr;
            const auto record_input =
                [&reading](std::string_view kind, const std::string& path, const std::string& guid)
            {
                if (reading != nullptr)
                {
                    hlod_input input{std::string{kind}, path, guid};
                    if (std::find(reading->begin(), reading->end(), input) == reading->end())
                    {
                        reading->push_back(std::move(input));
                    }
                }
            };

            // What each file the HLODs' builds read held as this cook saw it, by kind and the path it is found at:
            // the digest of the bytes the loaders below read (a model's with every file it reads), or "missing" for
            // one that could not be read. Kept once per cook, so a file several cells read is hashed once, and an
            // HLOD is keyed on the very bytes its build read, never on a second read after it. Without a cache there
            // is nothing to key, and no digest is taken.
            const bool caching = cache != nullptr;
            std::map<std::string, std::string> digests;
            constexpr std::string_view missing = "missing";
            // Set when a file's bytes as a loader reads them differ from those this cook saw of it before (a file
            // saved while the world cooks): the HLOD being built is not kept in the cache.
            bool changed_while_cooking = false;
            // The models whose files changed while their importer read them, whatever imported them (a cell's
            // build or the partition): an HLOD built from one is not kept in the cache.
            std::set<std::string> unsettled_models;
            const auto bytes_digest = [](std::span<const std::byte> bytes)
            {
                core::sha256 hasher;
                hasher.update(bytes.data(), bytes.size());
                return core::sha256::to_hex(hasher.finish());
            };
            const auto model_digest = [&](const std::string& path)
            {
                derived_data_key key{"hlod_model_input", 1};
                add_gltf_files(key, source_of(path));
                return key.finish();
            };
            // Records @p digest as what the file @p key names holds, as a loader read it.
            const auto note_digest = [&](const std::string& key, std::string digest)
            {
                if (!caching)
                {
                    return;
                }
                auto [entry, made] = digests.try_emplace(key, digest);
                if (!made && entry->second != digest)
                {
                    changed_while_cooking = true;
                    entry->second = std::move(digest);
                }
            };
            // The digest of the input of @p kind found at @p path, as this cook first saw it.
            const auto input_digest = [&](const std::string& kind, const std::string& path) -> std::string
            {
                const std::string key = kind + ":" + path;
                if (const auto found = digests.find(key); found != digests.end())
                {
                    return found->second;
                }
                std::string digest;
                if (kind == "model")
                {
                    digest = model_digest(path);
                }
                else
                {
                    std::vector<std::byte> bytes;
                    digest = core::os::read_file(source_of(path), bytes) ? bytes_digest(bytes) : std::string{missing};
                }
                digests.emplace(key, digest);
                return digest;
            };

            // The geometry every reference names, kept once for the whole world; a model is imported once and
            // only its primitives' geometry kept.
            std::map<std::string, std::optional<mesh_data>> geometry;
            std::set<std::string> imported;
            const hlod_mesh_loader load_mesh = [&](const std::string& reference,
                                                   const std::string& guid) -> const mesh_data*
            {
                constexpr std::string_view gltf_prefix = "gltf:";
                const std::size_t hash = reference.rfind('#');
                if (!reference.starts_with(gltf_prefix) || hash == std::string::npos)
                {
                    auto [entry, inserted] = geometry.try_emplace(reference);
                    if (inserted)
                    {
                        entry->second = mesh_generators::generate_from_cache_key(reference);
                    }
                    return entry->second ? &*entry->second : nullptr;
                }
                const std::string named = reference.substr(gltf_prefix.size(), hash - gltf_prefix.size());
                record_input("model", named, guid);
                const std::string model = current_path(named, guid);
                const std::string fragment = reference.substr(hash);
                if (imported.insert(model).second)
                {
                    // The importer reads the files itself: their digest just before it does and just after, the
                    // model unsettled when the two differ, since the importer read either or a mix of both. A model
                    // a cache lookup already hashed starts from that digest, which was taken before this import.
                    std::string before;
                    if (caching)
                    {
                        const auto seen = digests.find("model:" + model);
                        before = seen != digests.end() ? seen->second : model_digest(model);
                    }
                    try
                    {
                        gltf_document document = import_gltf(source_of(model));
                        for (gltf_primitive& primitive : document.primitives)
                        {
                            const std::size_t at = primitive.key.rfind('#');
                            if (at != std::string::npos)
                            {
                                geometry[model + primitive.key.substr(at)] = std::move(primitive.geometry);
                            }
                        }
                    }
                    catch (const std::exception& failure)
                    {
                        LOG_WRN("cook: %s names the model %s, which could not be imported: %s",
                                label.c_str(),
                                model.c_str(),
                                failure.what());
                    }
                    if (caching)
                    {
                        std::string after = model_digest(model);
                        if (after != before)
                        {
                            unsettled_models.insert(model);
                        }
                        note_digest("model:" + model, std::move(after));
                    }
                }
                const auto found = geometry.find(model + fragment);
                return found != geometry.end() && found->second ? &*found->second : nullptr;
            };
            // The textures the cells' materials name, decoded once for the whole world: an image of its texels as
            // stored, or none for one that cannot be decoded into one.
            std::map<std::string, std::optional<image>> textures;
            // The other files the cells' scenes name, prefabs, heightmaps and foliage, read once for the whole world.
            std::map<std::string, std::optional<std::vector<std::byte>>> files;
            const hlod_file_loader load_file = [&](const std::string& path,
                                                   const std::string& guid) -> const std::vector<std::byte>*
            {
                record_input("file", path, guid);
                const std::string file = current_path(path, guid);
                auto [entry, made] = files.try_emplace(file);
                if (made)
                {
                    std::vector<std::byte> bytes;
                    if (core::os::read_file(source_of(file), bytes))
                    {
                        note_digest("file:" + file, caching ? bytes_digest(bytes) : std::string{});
                        entry->second = std::move(bytes);
                    }
                    else
                    {
                        note_digest("file:" + file, std::string{missing});
                    }
                }
                return entry->second ? &*entry->second : nullptr;
            };
            const hlod_texture_loader load_texture = [&](const std::string& path,
                                                         const std::string& guid) -> const image*
            {
                record_input("texture", path, guid);
                const std::string file = current_path(path, guid);
                auto [entry, made] = textures.try_emplace(file);
                if (made)
                {
                    std::vector<std::byte> bytes;
                    std::string problem;
                    if (!core::os::read_file(source_of(file), bytes, &problem))
                    {
                        note_digest("texture:" + file, std::string{missing});
                        LOG_WRN("cook: %s: the texture %s cannot be read (%s); its material's factors stand alone",
                                label.c_str(),
                                file.c_str(),
                                problem.c_str());
                        return nullptr;
                    }
                    note_digest("texture:" + file, caching ? bytes_digest(bytes) : std::string{});
                    try
                    {
                        decoded_texture decoded = decode_texture_bytes(bytes.data(),
                                                                       bytes.size(),
                                                                       source_of(file),
                                                                       color_space::srgb,
                                                                       compressed_format_support{});
                        if (!decoded.has_levels() && decoded.image.get_width() > 0)
                        {
                            entry->second = std::move(decoded.image);
                        }
                    }
                    catch (const std::exception& failure)
                    {
                        LOG_WRN("cook: %s: the texture %s cannot be baked into an HLOD (%s); its material's factors "
                                "stand alone",
                                label.c_str(),
                                file.c_str(),
                                failure.what());
                    }
                }
                return entry->second ? &*entry->second : nullptr;
            };

            std::vector<std::filesystem::path> written;
            const auto give_up = [&written]() -> std::optional<cooked_world>
            {
                std::error_code ignored;
                for (const std::filesystem::path& path : written)
                {
                    std::filesystem::remove(path, ignored);
                }
                return std::nullopt;
            };
            const std::string stem = label.substr(0, label.size() - k_world_extension.size());

            // A world edited as one is partitioned again: its objects sorted into the cells of their grids by
            // the bounds of what they draw, each cell and the persistent level written whole beside the cooked
            // world, <world>.partition/<cell>.scene.json, in place of the cells and level the world lists.
            std::map<std::string, std::string> partitioned;
            if (!layout->objects.empty())
            {
                const std::filesystem::path objects_scene = source_of(layout->objects);
                const std::string directory = stem + ".partition/";
                // Its streamed terrains and foliage layers cut into cells first, their files written beside the
                // cells, under streamed/, and kept for the HLODs, which read them as they read the content's.
                std::optional<streamed_objects> cut = cut_streamed_objects(
                    edited, read_scene_object_files(objects_scene), load_file, directory + "streamed", &error);
                if (!cut)
                {
                    LOG_ERR("cook: %s cannot be partitioned: %s", label.c_str(), error.c_str());
                    return std::nullopt;
                }
                const std::vector<scene_object_source>& objects = cut->objects;
                std::vector<world_partition_file>& cut_files = cut->files;
                for (world_partition_file& made : cut_files)
                {
                    if (database.find(made.path) != nullptr)
                    {
                        LOG_ERR("cook: %s: its partition would be written over the content's own %s",
                                label.c_str(),
                                made.path.c_str());
                        return give_up();
                    }
                    written.push_back(output_root / core::os::utf8_path(made.path));
                    if (!write_bytes(written.back(), made.bytes.data(), made.bytes.size()))
                    {
                        LOG_ERR("cook: %s: %s could not be written", label.c_str(), made.path.c_str());
                        return give_up();
                    }
                    // What the cut made stands in the loaders' place: an HLOD built from it is keyed on its bytes,
                    // which change with the source maps it was cut from, though its path does not.
                    const std::string digest = bytes_digest(made.bytes);
                    note_digest("file:" + made.path, digest);
                    if (made.path.ends_with(".png"))
                    {
                        note_digest("texture:" + made.path, digest);
                        try
                        {
                            textures[made.path] =
                                image{reinterpret_cast<const uint8_t*>(made.bytes.data()), made.bytes.size()};
                        }
                        catch (const std::exception&)
                        {
                            textures[made.path] = std::nullopt;
                        }
                    }
                    files[made.path] = std::move(made.bytes);
                }
                std::optional<world_partition> partition =
                    partition_world(edited,
                                    objects,
                                    streamed_object_bounds(std::move(cut->bounds), mesh_object_bounds(load_mesh)),
                                    &error);
                if (!partition)
                {
                    LOG_ERR("cook: %s cannot be partitioned: %s", label.c_str(), error.c_str());
                    return give_up();
                }
                // Writes the whole scene of the objects @p members as @p path; false, logged, when it cannot.
                const auto write_scene = [&](const std::string& path, const std::vector<std::size_t>& members) -> bool
                {
                    if (database.find(path) != nullptr)
                    {
                        LOG_ERR("cook: %s: its partition would be written over the content's own %s",
                                label.c_str(),
                                path.c_str());
                        return false;
                    }
                    std::vector<scene_object_source> chosen;
                    chosen.reserve(members.size());
                    for (const std::size_t member : members)
                    {
                        chosen.push_back(objects[member]);
                    }
                    std::vector<std::string> problems;
                    std::optional<std::string> joined = join_scene_objects(
                        R"({"format": "alphaengine.scene", "version": 4, "layout": "split"})", chosen, false, problems);
                    if (!joined || !problems.empty())
                    {
                        LOG_ERR("cook: %s: %s cannot be joined: %s",
                                label.c_str(),
                                path.c_str(),
                                problems.empty() ? "" : problems.front().c_str());
                        return false;
                    }
                    written.push_back(output_root / core::os::utf8_path(path));
                    if (!write_bytes(written.back(), joined->data(), joined->size()))
                    {
                        LOG_ERR("cook: %s: %s could not be written", label.c_str(), path.c_str());
                        return false;
                    }
                    partitioned[path] = std::move(*joined);
                    return true;
                };
                layout->cells.clear();
                for (partitioned_cell& made : partition->cells)
                {
                    if (!made.objects.empty())
                    {
                        made.cell.scene = directory + made.cell.name + ".scene.json";
                        if (!write_scene(made.cell.scene, made.objects))
                        {
                            return give_up();
                        }
                    }
                    for (const partitioned_part& part : made.parts)
                    {
                        const std::vector<std::string> names = layer_set_names(part.layers);
                        if (std::any_of(names.begin(),
                                        names.end(),
                                        [&editor_only](const std::string& name) { return editor_only.contains(name); }))
                        {
                            continue;
                        }
                        made.cell.parts.push_back(world_cell_part{
                            part.layers, directory + world_cell_part_scene_name(made.cell.name, part.layers)});
                        if (!write_scene(made.cell.parts.back().scene, part.objects))
                        {
                            return give_up();
                        }
                    }
                    if (!made.cell.scene.empty() || !made.cell.parts.empty())
                    {
                        layout->cells.push_back(std::move(made.cell));
                    }
                }
                layout->persistent_level.clear();
                if (!partition->persistent.empty())
                {
                    layout->persistent_level = directory + std::string{k_partition_persistent_scene};
                    if (!write_scene(layout->persistent_level, partition->persistent))
                    {
                        return give_up();
                    }
                }
                cooked.partitioned_cells = layout->cells.size();
                LOG_INF("cook: %s: %zu objects partitioned into %zu cells",
                        label.c_str(),
                        objects.size(),
                        layout->cells.size());
            }
            if (layout->streaming.hlod_distance <= 0.0f)
            {
                cooked.text = to_json(*layout);
                return cooked;
            }

            // Writes the HLOD @p files under the name made from the world's and @p key, the cell's or the node's name,
            // what the manifest needs to load them and the scene that draws them; its scene's path, or nullopt, logged
            // (as @p what), when it cannot be written.
            const auto write_hlod = [&](const std::string& key,
                                        const std::string& what,
                                        const hlod_files& files,
                                        hlod_written* where) -> std::optional<std::string>
            {
                // The HLOD's model has no source file: it is named for a source path no file holds,
                // <world>.hlod/<guid>.glb, which only the manifest knows, mapping it to the cooked model written
                // below. It ends in .glb because the engine loads a model by its source path and claims .glb for
                // glTF models: the asset cache reads the cooked file the manifest maps a model's path to, so the
                // HLOD scene's "gltf:<path>#mesh0/prim0" loads like any cooked model's mesh, keyed by that path.
                const core::guid id = stable_guid(world.guid.to_string() + "/" + key);
                const std::string name = stem + ".hlod/" + id.to_string();
                const std::string model = name + ".glb";
                std::string scene_file = name + ".scene.json";
                if (database.find(model) != nullptr || database.find(scene_file) != nullptr)
                {
                    LOG_ERR("cook: %s: the HLOD of %s would be written over the content's own %s",
                            label.c_str(),
                            what.c_str(),
                            name.c_str());
                    return std::nullopt;
                }
                asset_record record;
                record.guid = id;
                record.path = model;
                record.importer = "model";
                record.cooked = std::string{k_cooked_directory} + "/" + record.guid.to_string() + ".amodel";
                written.push_back(output_root / core::os::utf8_path(record.cooked));
                if (!write_bytes(written.back(), files.model.data(), files.model.size()))
                {
                    LOG_ERR("cook: %s: the HLOD of %s could not be written", label.c_str(), what.c_str());
                    return std::nullopt;
                }
                if (where != nullptr)
                {
                    const std::vector<std::byte> packed = pack_hlod_files(files);
                    core::sha256 hasher;
                    hasher.update(packed.data(), packed.size());
                    *where = hlod_written{.model = written.back(),
                                          .color = files.color,
                                          .tile_triangles = files.tile_triangles,
                                          .digest = core::sha256::to_hex(hasher.finish())};
                }

                // Its baked textures, named like its model for source paths no file holds, <name>.<kind>.png,
                // which the manifest maps to the KTX2 files written here; the material draws with them in place of
                // the mean colour.
                nlohmann::ordered_json material_fields;
                if (!files.textures.empty())
                {
                    const struct
                    {
                        const char* kind;
                        const char* field;
                        color_space space;
                    } maps[] = {{"base_color", "albedo_map", color_space::srgb},
                                {"normal", "normal_map", color_space::linear},
                                {"orm", "orm_map", color_space::linear}};
                    material_fields["base_color"] = {1.0, 1.0, 1.0, 1.0};
                    material_fields["roughness"] = 1.0;
                    material_fields["metalness"] = 1.0;
                    for (std::size_t map_index = 0; map_index < std::size(maps); ++map_index)
                    {
                        const auto& map = maps[map_index];
                        const std::vector<std::byte>& encoded = files.textures[map_index];
                        asset_record texture;
                        texture.guid = stable_guid(id.to_string() + "/" + map.kind);
                        texture.path = name + "." + map.kind + ".png";
                        texture.importer = "texture";
                        texture.settings = {{"color_space", map.space == color_space::srgb ? "srgb" : "linear"}};
                        texture.cooked = std::string{k_cooked_directory} + "/" + texture.guid.to_string() + ".ktx2";
                        if (database.find(texture.path) != nullptr)
                        {
                            LOG_ERR("cook: %s: the HLOD of %s would be written over the content's own %s",
                                    label.c_str(),
                                    what.c_str(),
                                    texture.path.c_str());
                            return std::nullopt;
                        }
                        written.push_back(output_root / core::os::utf8_path(texture.cooked));
                        if (where != nullptr)
                        {
                            where->textures.push_back(written.back());
                        }
                        if (encoded.empty() || !write_bytes(written.back(), encoded.data(), encoded.size()))
                        {
                            LOG_ERR("cook: %s: the HLOD texture %s of %s could not be written",
                                    label.c_str(),
                                    map.kind,
                                    what.c_str());
                            return std::nullopt;
                        }
                        material_fields[map.field] = texture.path;
                        cooked.records.push_back(std::move(texture));
                    }
                }
                else
                {
                    const core::math::vec4& color = files.color;
                    material_fields["base_color"] = {color.x, color.y, color.z, color.w};
                    material_fields["roughness"] = 1.0;
                }
                const nlohmann::ordered_json hlod_scene = {
                    {"format", "alphaengine.scene"},
                    {"version", 3},
                    {"nodes",
                     nlohmann::ordered_json::array(
                         {{{"id", 1},
                           {"name", "hlod:" + key},
                           {"parent", nullptr},
                           {"active", true},
                           {"transform", {{"position", {0, 0, 0}}, {"rotation", {1, 0, 0, 0}}, {"scale", {1, 1, 1}}}},
                           {"components",
                            nlohmann::ordered_json::array(
                                {{{"type", "mesh"},
                                  {"fields",
                                   {{"mesh", "gltf:" + model + "#mesh0/prim0"},
                                    {"material", {{"type", "standard"}, {"fields", material_fields}}}}}}})}}})}};
                const std::string scene_bytes = hlod_scene.dump(4) + "\n";
                written.push_back(output_root / core::os::utf8_path(scene_file));
                if (!write_bytes(written.back(), scene_bytes.data(), scene_bytes.size()))
                {
                    LOG_ERR("cook: %s: the HLOD scene of %s could not be written", label.c_str(), what.c_str());
                    return std::nullopt;
                }
                cooked.records.push_back(std::move(record));
                ++cooked.hlods;
                return scene_file;
            };

            // Each cell's HLOD files, by its index, kept for the coarser levels built from them when the world has
            // any.
            std::map<std::size_t, hlod_written> built;

            for (world_cell& cell : layout->cells)
            {
                // A cell of layered parts alone has nothing of its own to draw from afar.
                if (cell.scene.empty())
                {
                    continue;
                }
                const std::string scene = current_path(cell.scene, cell.scene);
                std::optional<std::string> scene_text;
                if (const auto made = partitioned.find(cell.scene); made != partitioned.end())
                {
                    scene_text = made->second;
                }
                else if (!scene.empty() && !core::guid::parse(scene))
                {
                    scene_text = read_scene_source(source_of(scene));
                }
                if (!scene_text.has_value())
                {
                    LOG_WRN("cook: %s: the scene of cell '%s' cannot be read; it gets no HLOD",
                            label.c_str(),
                            cell.name.c_str());
                    continue;
                }
                // The HLOD's model has no source file: it is named for a source path no file holds,
                // <world>.hlod/<guid>.glb, which only the manifest knows, mapping it to the cooked model written
                // below. It ends in .glb because the engine loads a model by its source path and claims .glb for
                // glTF models: the asset cache reads the cooked file the manifest maps a model's path to, so the
                // HLOD scene's "gltf:<path>#mesh0/prim0" loads like any cooked model's mesh, keyed by that path.
                const core::guid id = stable_guid(world.guid.to_string() + "/" + cell.name);
                const std::string name = stem + ".hlod/" + id.to_string();
                const std::string model = name + ".glb";

                // What the cell's HLOD is built from besides the files it reads: its scene and its names.
                const auto key_cell = [&](derived_data_key& key)
                {
                    key.add("world", world.guid.to_string());
                    key.add("name", name);
                    key.add("cell", cell.name);
                    key.add("scene", *scene_text);
                };
                // The key of the files the HLOD's build gives when it reads @p inputs.
                const auto files_key = [&](const std::vector<hlod_input>& inputs)
                {
                    derived_data_key key{"hlod", processor_version("hlod")};
                    key_cell(key);
                    // The tool that builds it, since its floating point maths may round differently on another
                    // system, compiler or configuration.
                    key.add("tool", cook_identity());
                    key.add("cooked_model_version", std::to_string(cooked_model_version));
                    for (const hlod_input& input : inputs)
                    {
                        const std::string path = current_path(input.path, input.guid);
                        key.add("input", input.kind + ":" + path);
                        key.add("digest", input_digest(input.kind, path));
                    }
                    return key.finish();
                };
                std::string inputs_key;
                std::optional<hlod_files> files;
                if (cache != nullptr)
                {
                    derived_data_key key{"hlod_inputs", processor_version("hlod_inputs")};
                    key_cell(key);
                    inputs_key = key.finish();
                    if (const std::optional<std::vector<std::byte>> listed = cache->get(inputs_key))
                    {
                        const nlohmann::json read =
                            nlohmann::json::parse(reinterpret_cast<const char*>(listed->data()),
                                                  reinterpret_cast<const char*>(listed->data() + listed->size()),
                                                  nullptr,
                                                  false);
                        std::vector<hlod_input> inputs;
                        bool valid = read.is_array();
                        for (const nlohmann::json& entry : valid ? read : nlohmann::json::array())
                        {
                            if (!entry.is_array() || entry.size() != 3 || !entry[0].is_string() ||
                                !entry[1].is_string() || !entry[2].is_string())
                            {
                                valid = false;
                                break;
                            }
                            inputs.push_back(hlod_input{
                                entry[0].get<std::string>(), entry[1].get<std::string>(), entry[2].get<std::string>()});
                        }
                        if (valid)
                        {
                            if (const std::optional<std::vector<std::byte>> made = cache->get(files_key(inputs)))
                            {
                                files = unpack_hlod_files(*made);
                            }
                        }
                    }
                }
                const bool reused = files.has_value();
                bool settled = true;
                if (!files.has_value())
                {
                    std::vector<hlod_input> inputs;
                    changed_while_cooking = false;
                    reading = &inputs;
                    std::optional<cell_hlod> hlod = build_textured_cell_hlod(
                        *scene_text,
                        hlod_loaders{.mesh = load_mesh, .texture = load_texture, .file = load_file},
                        {},
                        {},
                        &error);
                    reading = nullptr;
                    if (!hlod && !error.empty())
                    {
                        // Not kept in the cache, so the next cook says so again.
                        LOG_WRN(
                            "cook: %s: cell '%s' gets no HLOD: %s", label.c_str(), cell.name.c_str(), error.c_str());
                        error.clear();
                        continue;
                    }
                    files = hlod ? encode_hlod(std::move(*hlod), model, cell.name, source_root) : hlod_files{};
                    for (const hlod_input& input : inputs)
                    {
                        if (input.kind == "model" && unsettled_models.contains(current_path(input.path, input.guid)))
                        {
                            changed_while_cooking = true;
                        }
                    }
                    if (changed_while_cooking)
                    {
                        LOG_WRN("cook: %s: a file cell '%s' reads changed while the world cooked; its HLOD is not kept "
                                "for later cooks",
                                label.c_str(),
                                cell.name.c_str());
                    }
                    settled = !changed_while_cooking;
                    if (cache != nullptr && !changed_while_cooking)
                    {
                        nlohmann::json listed = nlohmann::json::array();
                        for (const hlod_input& input : inputs)
                        {
                            listed.push_back({input.kind, input.path, input.guid});
                        }
                        const std::string text = listed.dump();
                        cache->put(files_key(inputs), pack_hlod_files(*files));
                        cache->put(inputs_key, std::as_bytes(std::span{text.data(), text.size()}));
                    }
                }
                if (files->model.empty())
                {
                    continue;
                }
                if (reused)
                {
                    ++cooked.hlods_reused;
                }

                const bool leveled = !layout->streaming.hlod_levels.empty();
                hlod_written where;
                const std::optional<std::string> written_scene =
                    write_hlod(cell.name, "cell '" + cell.name + "'", *files, leveled ? &where : nullptr);
                if (!written_scene)
                {
                    return give_up();
                }
                cell.hlod = *written_scene;
                if (leveled)
                {
                    where.settled = settled;
                    built.emplace(static_cast<std::size_t>(&cell - layout->cells.data()), std::move(where));
                }
            }

            // The coarser levels, each built from the level below: on each grid, the squares of 2^level x 2^level
            // cells, by where each cell's box centre lies, every square holding an HLOD below it getting one. A
            // node is built from the files of those it covers, read back, so a node over cells the cache gave is
            // built as one over cells built afresh; the cache keeps its files under the key of theirs.
            layout->hlod_nodes.clear();
            if (!layout->streaming.hlod_levels.empty())
            {
                const std::vector<world_grid> grids = resolved_grids(*layout);
                // The HLODs of the level below in one square: the cells they cover, their box and their files
                // (cells whose boxes do not follow the grid can share a square).
                struct level_entry
                {
                    std::vector<std::string> cells;
                    core::math::dvec3 min{};
                    core::math::dvec3 max{};
                    std::vector<const hlod_written*> files;
                };
                for (std::size_t which_grid = 0; which_grid < grids.size(); ++which_grid)
                {
                    const world_grid& grid = grids[which_grid];
                    if (!(grid.cell_size > 0.0f))
                    {
                        LOG_WRN("cook: %s: the grid '%s' has no cell size to cut into the squares of the coarser "
                                "HLOD levels; its cells get none",
                                label.c_str(),
                                grid.name.c_str());
                        continue;
                    }
                    // Level 0, the cells' own HLODs, by the square each cell's box centre lies in.
                    std::map<std::pair<std::int64_t, std::int64_t>, level_entry> below;
                    for (const auto& [index, made] : built)
                    {
                        const world_cell& cell = layout->cells[index];
                        if (grid_index(grids, cell).value_or(0) != which_grid)
                        {
                            continue;
                        }
                        const double size = grid.cell_size;
                        const auto x = static_cast<std::int64_t>(std::floor((cell.min.x + cell.max.x) * 0.5 / size));
                        const auto y = static_cast<std::int64_t>(std::floor((cell.min.y + cell.max.y) * 0.5 / size));
                        auto [entry, fresh] =
                            below.try_emplace(std::pair{x, y}, level_entry{{}, cell.min, cell.max, {}});
                        level_entry& square = entry->second;
                        square.cells.push_back(cell.name);
                        square.files.push_back(&made);
                        square.min = core::math::dvec3{std::min(square.min.x, cell.min.x),
                                                       std::min(square.min.y, cell.min.y),
                                                       std::min(square.min.z, cell.min.z)};
                        square.max = core::math::dvec3{std::max(square.max.x, cell.max.x),
                                                       std::max(square.max.y, cell.max.y),
                                                       std::max(square.max.z, cell.max.z)};
                    }
                    // The files of the level just built, which the next is built from; the level before them goes.
                    std::vector<std::unique_ptr<hlod_written>> kept;
                    for (std::size_t level = 1; level <= layout->streaming.hlod_levels.size() && !below.empty();
                         ++level)
                    {
                        const auto floor_half = [](std::int64_t value)
                        { return value >= 0 ? value / 2 : -((-value + 1) / 2); };
                        std::map<std::pair<std::int64_t, std::int64_t>, std::vector<const level_entry*>> squares;
                        for (const auto& [key, entry] : below)
                        {
                            squares[{floor_half(key.first), floor_half(key.second)}].push_back(&entry);
                        }
                        std::map<std::pair<std::int64_t, std::int64_t>, level_entry> above;
                        std::vector<std::unique_ptr<hlod_written>> made_here;
                        for (const auto& [key, entries] : squares)
                        {
                            level_entry made;
                            made.min = entries.front()->min;
                            made.max = entries.front()->max;
                            std::vector<const hlod_written*> children;
                            for (const level_entry* entry : entries)
                            {
                                children.insert(children.end(), entry->files.begin(), entry->files.end());
                                made.cells.insert(made.cells.end(), entry->cells.begin(), entry->cells.end());
                                made.min = core::math::dvec3{std::min(made.min.x, entry->min.x),
                                                             std::min(made.min.y, entry->min.y),
                                                             std::min(made.min.z, entry->min.z)};
                                made.max = core::math::dvec3{std::max(made.max.x, entry->max.x),
                                                             std::max(made.max.y, entry->max.y),
                                                             std::max(made.max.z, entry->max.z)};
                            }
                            const std::string node_key = grid.name + ":" + std::to_string(level) + ":" +
                                                         std::to_string(key.first) + "_" + std::to_string(key.second);
                            const std::string what = "the level " + std::to_string(level) + " node " + node_key;
                            const std::string model = stem + ".hlod/" +
                                                      stable_guid(world.guid.to_string() + "/" + node_key).to_string() +
                                                      ".glb";
                            // What the node is built from: its name and its children's files, by the tool that
                            // builds it.
                            std::string node_cache_key;
                            std::optional<hlod_files> files;
                            bool node_reused = false;
                            bool node_settled = true;
                            if (cache != nullptr)
                            {
                                derived_data_key cache_key{"hlod_node", processor_version("hlod_node")};
                                cache_key.add("world", world.guid.to_string());
                                cache_key.add("node", node_key);
                                cache_key.add("tool", cook_identity());
                                cache_key.add("cooked_model_version", std::to_string(cooked_model_version));
                                for (const hlod_written* child : children)
                                {
                                    cache_key.add("child", child->digest);
                                }
                                node_cache_key = cache_key.finish();
                                if (const std::optional<std::vector<std::byte>> held = cache->get(node_cache_key))
                                {
                                    files = unpack_hlod_files(*held);
                                }
                            }
                            node_reused = files.has_value();
                            if (!files.has_value())
                            {
                                std::vector<cell_hlod> read;
                                read.reserve(children.size());
                                // A child left out may read back next time (a file a scanner held), so a node built
                                // without one is not stored under the key of them all.
                                bool left_out = false;
                                const bool children_settled =
                                    std::all_of(children.begin(),
                                                children.end(),
                                                [](const hlod_written* child) { return child->settled; });
                                for (const hlod_written* child : children)
                                {
                                    // The children's files hold the same model name a cell's or node's are written
                                    // under; any name reads them back.
                                    const std::optional<hlod_files> child_files = read_hlod_written(*child);
                                    if (std::optional<cell_hlod> back =
                                            child_files ? decode_hlod(*child_files, model) : std::nullopt)
                                    {
                                        read.push_back(std::move(*back));
                                    }
                                    else
                                    {
                                        left_out = true;
                                        LOG_WRN("cook: %s: an HLOD under %s does not read back; it is left out of it",
                                                label.c_str(),
                                                what.c_str());
                                    }
                                }
                                std::vector<const cell_hlod*> pointers;
                                pointers.reserve(read.size());
                                for (const cell_hlod& child : read)
                                {
                                    pointers.push_back(&child);
                                }
                                std::optional<cell_hlod> parent = build_parent_hlod(pointers);
                                files = parent ? encode_hlod(std::move(*parent), model, node_key, source_root)
                                               : hlod_files{};
                                node_settled = children_settled && !left_out;
                                if (cache != nullptr && node_settled)
                                {
                                    cache->put(node_cache_key, pack_hlod_files(*files));
                                }
                            }
                            if (files->model.empty())
                            {
                                continue;
                            }
                            if (node_reused)
                            {
                                ++cooked.hlods_reused;
                            }
                            auto where = std::make_unique<hlod_written>();
                            const std::optional<std::string> scene_file =
                                write_hlod(node_key, what, *files, where.get());
                            if (!scene_file)
                            {
                                return give_up();
                            }
                            where->settled = node_settled;
                            made_here.push_back(std::move(where));
                            made.files = {made_here.back().get()};
                            layout->hlod_nodes.push_back(world_hlod_node{.level = static_cast<std::uint32_t>(level),
                                                                         .grid = grid.name,
                                                                         .min = made.min,
                                                                         .max = made.max,
                                                                         .hlod = *scene_file,
                                                                         .cells = made.cells});
                            above.emplace(key, std::move(made));
                        }
                        below = std::move(above);
                        kept = std::move(made_here);
                        if (level == 1)
                        {
                            // The grid's cell HLODs are built from no more.
                            std::erase_if(
                                built,
                                [&](const auto& entry)
                                { return grid_index(grids, layout->cells[entry.first]).value_or(0) == which_grid; });
                        }
                    }
                }
                LOG_INF("cook: %s: %zu HLODs of coarser levels", label.c_str(), layout->hlod_nodes.size());
            }
            cooked.text = to_json(*layout);
            return cooked;
        }

#if ALPHA_WITH_AUDIO
        // The viseme tracks of the dialogue lines' audio (assets/viseme_track.hpp): for each line and each locale
        // whose string tables hold its text, the audio its pattern names for that locale, when the content has it,
        // read with that text as its transcript, the track written at its path with the extension replaced into the
        // content root @p root_of names for the audio's path; a track the content holds already ships as it is.
        // Returns the record of each track it wrote, with its audio's path.
        std::vector<std::pair<asset_record, std::string>>
        cook_viseme_tracks(const asset_database& database,
                           const std::vector<asset_record>& records,
                           const std::filesystem::path& source_root,
                           const std::function<std::filesystem::path(const std::string&)>& root_of,
                           cook_report& report)
        {
            std::vector<std::pair<asset_record, std::string>> made;
            const auto source_of = [&](const std::string& path)
            { return database.source_path(path).value_or(source_root / core::os::utf8_path(path)); };
            // Every locale's text by key, the tables taken in the order of their paths.
            std::vector<const asset_record*> tables;
            std::vector<const asset_record*> dialogues;
            for (const asset_record& record : records)
            {
                if (record.importer == "strings")
                {
                    tables.push_back(&record);
                }
                else if (record.importer == "dialogue")
                {
                    dialogues.push_back(&record);
                }
            }
            const auto by_path = [](const asset_record* a, const asset_record* b) { return a->path < b->path; };
            std::sort(tables.begin(), tables.end(), by_path);
            std::sort(dialogues.begin(), dialogues.end(), by_path);
            std::map<std::string, std::map<std::string, std::string>> text_of;
            for (const asset_record* record : tables)
            {
                std::vector<std::byte> bytes;
                std::string error;
                std::optional<string_table> table;
                if (core::os::read_file(source_of(record->path), bytes, &error))
                {
                    table = read_string_table(bytes, error);
                }
                if (!table.has_value())
                {
                    continue;
                }
                text_of[table->locale].insert(table->strings.begin(), table->strings.end());
            }
            std::set<std::string> done;
            for (const asset_record* record : dialogues)
            {
                std::string text;
                std::string error;
                if (!core::os::read_text_file(source_of(record->path), text))
                {
                    continue;
                }
                const std::optional<dialogue> lines = parse_dialogue(text, record->path, error);
                if (!lines.has_value())
                {
                    continue;
                }
                for (const dialogue_line& line : lines->lines)
                {
                    for (const auto& [locale, texts] : text_of)
                    {
                        const auto transcript = texts.find(line.text_key);
                        if (line.audio.empty() || transcript == texts.end())
                        {
                            continue;
                        }
                        const std::string audio_path = dialogue_audio_path(line.audio, line.id, locale);
                        const std::string track_path = viseme_track_path(audio_path);
                        const asset_record* audio = database.find(audio_path);
                        if (audio == nullptr || audio->importer != "audio" || database.find(track_path) != nullptr ||
                            !done.insert(track_path).second)
                        {
                            continue;
                        }
                        std::vector<std::byte> bytes;
                        std::optional<pcm_audio> pcm;
                        if (core::os::read_file(source_of(audio_path), bytes, &error))
                        {
                            pcm = decode_audio(bytes, error);
                        }
                        if (!pcm.has_value())
                        {
                            LOG_WRN("cook: %s: the audio of line '%s', %s, gives no viseme track: %s",
                                    record->path.c_str(),
                                    line.id.c_str(),
                                    audio_path.c_str(),
                                    error.c_str());
                            continue;
                        }
                        const std::string track = write_viseme_track(
                            make_viseme_track(pcm->samples, pcm->channels, pcm->sample_rate, transcript->second));
                        if (!write_bytes(
                                root_of(audio_path) / core::os::utf8_path(track_path), track.data(), track.size()))
                        {
                            report.failed.push_back(track_path);
                            continue;
                        }
                        asset_record made_record;
                        made_record.guid = stable_guid(audio->guid.to_string() + "/visemes");
                        made_record.path = track_path;
                        made_record.importer = "visemes";
                        made.emplace_back(std::move(made_record), audio_path);
                        ++report.viseme_tracks;
                    }
                }
            }
            return made;
        }
#endif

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

        // The baked irradiance volume at @p source, checked as it is read and
        // shipped as it is; empty on failure.
        std::vector<std::byte> cook_irradiance_volume(const std::filesystem::path& source, const std::string& label)
        {
            std::vector<std::byte> bytes;
            std::string error;
            if (!core::os::read_file(source, bytes, &error))
            {
                LOG_ERR("cook: could not read %s: %s", label.c_str(), error.c_str());
                return {};
            }
            if (!decode_irradiance_volume(bytes, error).has_value())
            {
                LOG_ERR("cook: %s is not an irradiance volume: %s", label.c_str(), error.c_str());
                return {};
            }
            return bytes;
        }

        // The key of what @p processor makes of the asset @p record, whose source is @p file, under the added
        // root of prefix @p prefix (empty for the game's own).
        std::string derived_key(std::string_view processor,
                                const asset_record& record,
                                const std::filesystem::path& file,
                                const std::string& prefix,
                                const std::function<void(derived_data_key&)>& extra = {})
        {
            derived_data_key key{processor, processor_version(processor)};
            key.add("path", record.path);
            key.add("prefix", prefix);
            key.add("settings", record.settings.dump());
            key.add("features",
                    std::string{"audio="} + (alpha::config::audio ? "1" : "0") +
                        " physics=" + (alpha::config::physics ? "1" : "0"));
            const bool system_maths = processor == "audio" || processor == "fracture" ||
                                      (processor == "model" && record.settings.value("lightmap", false));
            if (system_maths)
            {
                key.add("platform", k_platform);
            }
            if (processor == "model")
            {
                key.add("cooked_model_version", std::to_string(cooked_model_version));
                add_gltf_files(key, file);
            }
            else
            {
                key.add_file("source", file);
            }
            if (extra)
            {
                extra(key);
            }
            return key.finish();
        }

        // What @p make makes, taken from @p cache under @p key when it holds it, else made and stored there;
        // counted in @p report. A model's entry carries, before its bytes, how many of its meshes got lightmap UVs.
        std::vector<std::byte> through_cache(derived_data_cache* cache,
                                             cook_report& report,
                                             const std::string& key,
                                             bool model,
                                             const std::function<std::vector<std::byte>()>& make)
        {
            if (cache != nullptr && !key.empty())
            {
                if (std::optional<std::vector<std::byte>> hit = cache->get(key);
                    hit.has_value() && (!model || hit->size() >= 4))
                {
                    ++report.cache_hits;
                    if (model)
                    {
                        std::uint32_t lightmapped = 0;
                        for (int i = 0; i < 4; ++i)
                        {
                            lightmapped |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>((*hit)[i]))
                                           << (8 * i);
                        }
                        report.lightmapped_meshes += lightmapped;
                        hit->erase(hit->begin(), hit->begin() + 4);
                    }
                    return std::move(*hit);
                }
                ++report.cache_misses;
            }
            const std::size_t lightmapped_before = report.lightmapped_meshes;
            std::vector<std::byte> bytes = make();
            if (cache != nullptr && !key.empty() && !bytes.empty())
            {
                if (model)
                {
                    const auto lightmapped = static_cast<std::uint32_t>(report.lightmapped_meshes - lightmapped_before);
                    std::vector<std::byte> entry;
                    entry.reserve(4 + bytes.size());
                    for (int i = 0; i < 4; ++i)
                    {
                        entry.push_back(static_cast<std::byte>((lightmapped >> (8 * i)) & 0xFFu));
                    }
                    entry.insert(entry.end(), bytes.begin(), bytes.end());
                    cache->put(key, entry);
                }
                else
                {
                    cache->put(key, bytes);
                }
            }
            return bytes;
        }

        // cook_audio through @p cache, for a clip it encodes.
        std::optional<cooked_audio> cook_audio_through_cache(derived_data_cache* cache,
                                                             cook_report& report,
                                                             const asset_record& record,
                                                             const std::filesystem::path& file,
                                                             const std::string& label)
        {
            const nlohmann::json format_setting = record.settings.value("format", nlohmann::json("source"));
            const std::string format = format_setting.is_string() ? format_setting.get<std::string>() : std::string{};
            if (cache == nullptr || !alpha::config::audio || (format != "vorbis" && format != "opus"))
            {
                return cook_audio(file, label, record.settings);
            }
            std::vector<std::byte> bytes =
                through_cache(cache,
                              report,
                              derived_key("audio", record, file, {}),
                              false,
                              [&]
                              {
                                  std::optional<cooked_audio> made = cook_audio(file, label, record.settings);
                                  return made.has_value() ? std::move(made->bytes) : std::vector<std::byte>{};
                              });
            return cooked_audio{std::move(bytes), format == "vorbis" ? std::string_view{".ogg"} : ".opus"};
        }

        // Whether assets of @p importer can name other assets in their bytes.
        bool can_reference(const std::string& importer)
        {
            return importer == "scene" || importer == "prefab" || importer == "ui" || importer == "ui_style" ||
                   importer == "icon_atlas" || importer == "script" || importer == "shader" || importer == "model" ||
                   importer == "world" || importer == "sound" || importer == "music";
        }

        // The game's assets each asset of @p records references, by path: every asset of the content root its
        // text names by path or GUID (a split scene's objects joined, assets/scene_objects.hpp), and the buffers
        // and images a model reads. The engine's and the plugins' assets are named nowhere here: they stay in the
        // base chunk.
        std::map<std::string, std::set<std::string>> asset_references(const asset_database& database,
                                                                      const std::vector<asset_record>& records)
        {
            std::vector<const asset_record*> game;
            for (const asset_record& record : records)
            {
                if (record.path.find(":/") == std::string::npos)
                {
                    game.push_back(&record);
                }
            }
            std::map<std::string, std::set<std::string>> references;
            for (const asset_record* record : game)
            {
                const std::optional<std::filesystem::path> file = database.source_path(record->path);
                if (!file.has_value() || !can_reference(record->importer))
                {
                    continue;
                }
                std::set<std::string>& named = references[record->path];
                if (record->importer == "model")
                {
                    const std::filesystem::path directory = core::os::utf8_path(record->path).parent_path();
                    for (const auto& [uri, path] : gltf_dependencies(*file))
                    {
                        const std::string target =
                            core::os::generic_path_to_utf8((directory / core::os::utf8_path(uri)).lexically_normal());
                        if (database.find(target) != nullptr)
                        {
                            named.insert(target);
                        }
                    }
                }
                std::optional<std::string> text;
                if (record->importer == "scene")
                {
                    text = read_scene_source(*file);
                }
                else if (std::string read; core::os::read_text_file(*file, read))
                {
                    text = std::move(read);
                }
                if (!text.has_value())
                {
                    continue;
                }
                for (const asset_record* target : game)
                {
                    if (target != record && (text->find(target->path) != std::string::npos ||
                                             text->find(target->guid.to_string()) != std::string::npos))
                    {
                        named.insert(target->path);
                    }
                }
            }
            return references;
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
                if (!file.has_value())
                {
                    return;
                }
                // A split scene's references are in its object files.
                if (std::optional<std::string> read =
                        record.importer == "scene" ? read_scene_source(*file) : std::nullopt;
                    read.has_value())
                {
                    text = std::move(*read);
                }
                else if (record.importer == "scene" || !core::os::read_text_file(*file, text))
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

        // Writes @p archive, the patch of the chunk cooked into @p directory from the release that listed @p released
        // to the one listing @p cooked: the files added or changed since, the chunk's asset manifest whole with a
        // patch object naming @p info, and the files gone since as removed paths. False on a failure, logged.
        bool write_content_patch(const std::filesystem::path& directory,
                                 const std::filesystem::path& archive,
                                 const std::map<std::string, release_entry>& released,
                                 const std::map<std::string, release_entry>& cooked,
                                 const content_patch_info& info,
                                 std::size_t& changed,
                                 std::size_t& removed)
        {
            const std::string manifest_name{asset_manifest_name};
            core::archive_writer writer;
            std::string error;
            bool ok = writer.open(archive, error);
            for (const auto& [path, entry] : cooked)
            {
                const auto before = released.find(path);
                if (!ok || (path != manifest_name && before != released.end() && before->second == entry))
                {
                    continue;
                }
                std::vector<std::byte> bytes;
                ok = core::os::read_file(directory / core::os::utf8_path(path), bytes, &error);
                if (ok && path == manifest_name)
                {
                    nlohmann::ordered_json manifest = nlohmann::ordered_json::parse(
                        std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()}, nullptr, false);
                    ok = manifest.is_object();
                    if (ok)
                    {
                        manifest[std::string{content_patch_key}] = {{"content_version", info.content_version},
                                                                    {"base_version", info.base_version},
                                                                    {"chunk", info.chunk}};
                        const std::string text = manifest.dump(4) + "\n";
                        bytes.assign(reinterpret_cast<const std::byte*>(text.data()),
                                     reinterpret_cast<const std::byte*>(text.data()) + text.size());
                    }
                    else
                    {
                        error = "the asset manifest does not read as JSON";
                    }
                }
                else if (ok)
                {
                    ++changed;
                }
                ok = ok && writer.add(path, bytes.data(), bytes.size(), error);
            }
            for (const auto& [path, entry] : released)
            {
                if (ok && !cooked.contains(path))
                {
                    ok = writer.remove(path, error);
                    ++removed;
                }
            }
            ok = ok && writer.finish(error);
            if (!ok)
            {
                LOG_ERR(
                    "cook: could not write the patch %s: %s", core::os::path_to_utf8(archive).c_str(), error.c_str());
            }
            return ok;
        }

        // Runs @p run for every index of @p units, @p jobs at once (the hardware's threads when 0), the calling thread
        // among them; one at a time in a build without threads. A unit's exception is its own to catch: one that
        // escapes is logged and its unit left as it stands.
        void
        run_units(const std::vector<std::size_t>& units, unsigned int jobs, const std::function<void(std::size_t)>& run)
        {
            unsigned int count = jobs != 0 ? jobs : std::max(1u, std::thread::hardware_concurrency());
            if constexpr (!alpha::config::threads)
            {
                count = 1;
            }
            count = static_cast<unsigned int>(std::min<std::size_t>(count, units.size()));
            std::atomic<std::size_t> next{0};
            const auto work = [&]
            {
                for (std::size_t at = next.fetch_add(1); at < units.size(); at = next.fetch_add(1))
                {
                    try
                    {
                        run(units[at]);
                    }
                    catch (const std::exception& error)
                    {
                        LOG_ERR("cook: a unit failed: %s", error.what());
                    }
                }
            };
            std::vector<std::thread> threads;
            for (unsigned int i = 1; i < count; ++i)
            {
                threads.emplace_back(work);
            }
            work();
            for (std::thread& thread : threads)
            {
                thread.join();
            }
        }

        // Whether another machine can make @p record's cooked bytes into the derived data cache: an asset of a
        // processor whose output the cache keeps (cook_into_cache), from the files @ref remote_unit_files names.
        bool remote_cookable(const asset_record& record)
        {
            if (record.importer == "texture" || record.importer == "model" || record.importer == "fracture")
            {
                return true;
            }
            const nlohmann::json format = record.settings.value("format", nlohmann::json("source"));
            return alpha::config::audio && record.importer == "audio" && format.is_string() &&
                   (format.get<std::string>() == "vorbis" || format.get<std::string>() == "opus");
        }

        // The files @p record, whose source is @p file, is made from, each by its path relative to the content root:
        // the source and a model's buffers and images. Empty when one lies outside the content root's tree.
        std::vector<std::pair<std::string, std::filesystem::path>> remote_unit_files(const asset_record& record,
                                                                                     const std::filesystem::path& file)
        {
            std::vector<std::pair<std::string, std::filesystem::path>> files{{record.path, file}};
            if (record.importer != "model")
            {
                return files;
            }
            const std::filesystem::path directory = core::os::utf8_path(record.path).parent_path();
            for (const auto& [uri, path] : gltf_dependencies(file))
            {
                const std::filesystem::path relative = (directory / core::os::utf8_path(uri)).lexically_normal();
                if (relative.empty() || relative.is_absolute() || *relative.begin() == "..")
                {
                    return {};
                }
                files.emplace_back(core::os::generic_path_to_utf8(relative), path);
            }
            return files;
        }

        // Adds what one unit's cook did, @p unit, to @p into.
        void add_report(cook_report& into, const cook_report& unit)
        {
            into.textures += unit.textures;
            into.models += unit.models;
            into.audio += unit.audio;
            into.string_tables += unit.string_tables;
            into.navmeshes += unit.navmeshes;
            into.nav_volumes += unit.nav_volumes;
            into.animation_textures += unit.animation_textures;
            into.fractures += unit.fractures;
            into.ies_profiles += unit.ies_profiles;
            into.motion_databases += unit.motion_databases;
            into.reflection_captures += unit.reflection_captures;
            into.hlods += unit.hlods;
            into.hlods_reused += unit.hlods_reused;
            into.lightmaps += unit.lightmaps;
            into.irradiance_volumes += unit.irradiance_volumes;
            into.copied += unit.copied;
            into.cache_hits += unit.cache_hits;
            into.cache_misses += unit.cache_misses;
            into.lightmapped_meshes += unit.lightmapped_meshes;
            into.engine_assets.insert(into.engine_assets.end(), unit.engine_assets.begin(), unit.engine_assets.end());
            into.plugin_assets.insert(into.plugin_assets.end(), unit.plugin_assets.begin(), unit.plugin_assets.end());
            into.failed.insert(into.failed.end(), unit.failed.begin(), unit.failed.end());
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
        database.set_frozen(options.frozen);
        const scan_report scanned = database.scan();
        if (options.frozen && (!scanned.stale.empty() || !scanned.invalid.empty()))
        {
            for (const std::string& stale : scanned.stale)
            {
                LOG_ERR("cook: frozen, and %s", stale.c_str());
                report.failed.push_back(stale.substr(0, stale.find(": ")));
            }
            for (const std::string& invalid : scanned.invalid)
            {
                LOG_ERR("cook: frozen, and %s is not a valid meta file", invalid.c_str());
                report.failed.push_back(invalid);
            }
            return report;
        }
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
        // The chunk each asset is cooked into (assets/content_chunks.hpp), when the project names chunks; a
        // reference into a chunk its asset's chunk does not require fails the cook, naming both, unless a script
        // makes it, which asks whether the chunk is mounted before it loads from it.
        std::map<std::string, std::string> chunk_of;
        if (!options.chunks.empty() && !database.cooked())
        {
            const std::map<std::string, std::set<std::string>> references = asset_references(database, records);
            chunk_of = assign_chunks(records, references, options.chunks);
            std::set<std::string> scripts;
            for (const asset_record& record : records)
            {
                if (record.importer == "script")
                {
                    scripts.insert(record.path);
                }
            }
            for (const chunk_reference_error& error :
                 check_chunk_references(references, chunk_of, options.chunks, scripts))
            {
                LOG_ERR("cook: %s (chunk '%s') references %s (chunk '%s'), a chunk '%s' does not require",
                        error.from.c_str(),
                        error.from_chunk.c_str(),
                        error.to.c_str(),
                        error.to_chunk.c_str(),
                        error.from_chunk.c_str());
                report.failed.push_back(error.from);
            }
        }
        const auto chunk_name_of = [&](const std::string& path) -> std::string
        {
            const auto found = chunk_of.find(path);
            return found != chunk_of.end() ? found->second : std::string{base_chunk};
        };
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
        // The HLOD models the worlds' cells were given, recorded once every asset is cooked.
        std::vector<asset_record> hlod_records;
        // Every asset is a unit of its own, cooked into a report of its own: an override as the units are planned, a
        // world once every other unit is done, one after another (it writes its cells' scenes and builds their HLODs
        // from them), and the rest at once, on options.jobs threads. The reports are summed in record order, so the
        // report reads as it would from a cook of one unit at a time.
        std::vector<cook_report> unit_reports(records.size());
        std::vector<std::size_t> parallel_units;
        std::vector<std::size_t> world_units;
        for (std::size_t index = 0; index < records.size(); ++index)
        {
            const asset_record& record = records[index];
            const added_root* from = added_of(record.path);
            if (std::string game_path = override_of(record); !game_path.empty())
            {
                LOG_INF("cook: %s is overridden by the game's %s", record.path.c_str(), game_path.c_str());
                overridden.push_back(overridden_asset{index, std::move(game_path)});
                (from->engine ? unit_reports[index].engine_assets : unit_reports[index].plugin_assets)
                    .push_back(record.path);
                continue;
            }
            (record.importer == "world" && from == nullptr ? world_units : parallel_units).push_back(index);
        }
        const auto cook_unit = [&](std::size_t index)
        {
            asset_record& record = records[index];
            cook_report& unit = unit_reports[index];
            const added_root* from = added_of(record.path);
            const bool engine = from != nullptr && from->engine;
            std::vector<std::string>& kept = engine ? unit.engine_assets : unit.plugin_assets;
            const std::optional<std::filesystem::path> source_file = database.source_path(record.path);
            const std::filesystem::path file = source_file.value_or(source_root / core::os::utf8_path(record.path));
            // The content root of the asset's chunk: the output root for the base.
            const std::filesystem::path record_root = chunk_root(output_root, chunk_name_of(record.path));
            const std::string& label = record.path;
            try
            {
                if (record.importer == "texture" || record.importer == "model" || record.importer == "strings" ||
                    record.importer == "reflection_capture" || record.importer == "lightmap" ||
                    record.importer == "irradiance_volume" || record.importer == "fracture" ||
                    record.importer == "ies_profile" || record.importer == "motion_database" ||
                    record.importer == "animation_texture" ||
                    (alpha::config::physics && (record.importer == "navmesh" || record.importer == "navvolume")))
                {
                    std::string_view processor = record.importer;
                    std::string_view extension;
                    std::size_t* count = nullptr;
                    std::function<std::vector<std::byte>()> make;
                    if (record.importer == "texture" && record.settings.value("virtual", false))
                    {
                        processor = "virtual_texture";
                        make = [&] { return cook_virtual_texture(file, label, record.settings); };
                        extension = ".vtex";
                        count = &unit.textures;
                    }
                    else if (record.importer == "texture")
                    {
                        make = [&] { return cook_texture(file, label, record.settings); };
                        extension = ".ktx2";
                        count = &unit.textures;
                    }
                    else if (record.importer == "model")
                    {
                        make = [&]
                        {
                            return cook_model(file,
                                              from != nullptr ? from->root : source_root,
                                              from != nullptr ? std::string_view{from->prefix} : std::string_view{},
                                              label,
                                              record.settings,
                                              unit.lightmapped_meshes);
                        };
                        extension = ".amodel";
                        count = &unit.models;
                    }
                    else if (record.importer == "strings")
                    {
                        make = [&] { return cook_string_table(file, label); };
                        extension = ".astr";
                        count = &unit.string_tables;
                    }
                    else if (record.importer == "reflection_capture")
                    {
                        make = [&] { return cook_reflection_capture(file, label); };
                        extension = ".probe.ktx2";
                        count = &unit.reflection_captures;
                    }
                    else if (record.importer == "lightmap")
                    {
                        make = [&] { return cook_lightmap(file, label); };
                        extension = ".lightmap.ktx2";
                        count = &unit.lightmaps;
                    }
                    else if (record.importer == "irradiance_volume")
                    {
                        make = [&] { return cook_irradiance_volume(file, label); };
                        extension = ".irradiance.ktx2";
                        count = &unit.irradiance_volumes;
                    }
                    else if (record.importer == "fracture")
                    {
                        make = [&] { return cook_fracture(file, label); };
                        extension = ".afrac";
                        count = &unit.fractures;
                    }
                    else if (record.importer == "ies_profile")
                    {
                        make = [&] { return cook_ies_profile(file, label); };
                        extension = ".aies";
                        count = &unit.ies_profiles;
                    }
                    else if (record.importer == "motion_database")
                    {
                        make = [&] { return cook_motion_database(file, label, database, source_root); };
                        extension = ".amdb";
                        count = &unit.motion_databases;
                    }
                    else if (record.importer == "navvolume")
                    {
                        make = [&]
                        {
#if ALPHA_WITH_PHYSICS
                            return cook_nav_volume(file, label, scenes);
#else
                            return std::vector<std::byte>{};
#endif
                        };
                        extension = ".anvv";
                        count = &unit.nav_volumes;
                    }
                    else if (record.importer == "animation_texture")
                    {
                        make = [&] { return cook_animation_texture(file, label, database, source_root); };
                        extension = ".aanimtex";
                        count = &unit.animation_textures;
                    }
                    else
                    {
                        make = [&]
                        {
#if ALPHA_WITH_PHYSICS
                            return cook_navmesh(file, label, scenes);
#else
                            return std::vector<std::byte>{};
#endif
                        };
                        extension = ".anav";
                        count = &unit.navmeshes;
                    }
                    std::vector<std::byte> bytes = through_cache(
                        options.cache,
                        unit,
                        options.cache != nullptr
                            ? derived_key(processor,
                                          record,
                                          file,
                                          from != nullptr ? from->prefix : std::string{},
                                          [&](derived_data_key& key)
                                          {
                                              // A database or an animation texture is made from its model
                                              // too: its files and its meta.
                                              if (record.importer != "motion_database" &&
                                                  record.importer != "animation_texture")
                                              {
                                                  return;
                                              }
                                              std::string text;
                                              core::os::read_text_file(file, text);
                                              std::optional<std::string> model_reference;
                                              if (record.importer == "motion_database")
                                              {
                                                  if (const std::optional<motion_database_source> source =
                                                          parse_motion_database_source(text))
                                                  {
                                                      model_reference = source->model;
                                                  }
                                              }
                                              else if (const std::optional<animation_texture_source> source =
                                                           parse_animation_texture_source(text))
                                              {
                                                  model_reference = source->model;
                                              }
                                              const motion_model model =
                                                  model_reference
                                                      ? find_motion_model(*model_reference, database, source_root)
                                                      : motion_model{};
                                              if (model.record != nullptr)
                                              {
                                                  key.add("model_settings", model.record->settings.dump());
                                                  add_gltf_files(key, model.file);
                                              }
                                          })
                            : std::string{},
                        record.importer == "model",
                        make);
                    if (bytes.empty())
                    {
                        unit.failed.push_back(record.path);
                        return;
                    }
                    const std::string cooked =
                        std::string{k_cooked_directory} + "/" + record.guid.to_string() + std::string{extension};
                    if (!write_bytes(record_root / core::os::utf8_path(cooked), bytes.data(), bytes.size()))
                    {
                        unit.failed.push_back(record.path);
                        return;
                    }
                    record.cooked = cooked;
                    ++*count;
                }
                else if (std::optional<cooked_audio> audio =
                             record.importer == "audio"
                                 ? cook_audio_through_cache(options.cache, unit, record, file, label)
                                 : std::nullopt;
                         audio.has_value())
                {
                    const std::string cooked =
                        std::string{k_cooked_directory} + "/" + record.guid.to_string() + std::string{audio->extension};
                    if (!write_bytes(
                            record_root / core::os::utf8_path(cooked), audio->bytes.data(), audio->bytes.size()))
                    {
                        unit.failed.push_back(record.path);
                        return;
                    }
                    record.cooked = cooked;
                    ++unit.audio;
                }
                else if (record.importer == "world" && from == nullptr)
                {
                    std::optional<cooked_world> world =
                        cook_world(file, record, database, source_root, record_root, options.cache);
                    if (world.has_value())
                    {
                        // A world's HLODs are its chunk's.
                        for (const asset_record& hlod : world->records)
                        {
                            chunk_of[hlod.path] = chunk_name_of(record.path);
                        }
                    }
                    if (!world || !write_bytes(record_root / core::os::utf8_path(record.path),
                                               world->text.data(),
                                               world->text.size()))
                    {
                        unit.failed.push_back(record.path);
                        return;
                    }
                    unit.hlods += world->hlods;
                    unit.hlods_reused += world->hlods_reused;
                    hlod_records.insert(hlod_records.end(),
                                        std::make_move_iterator(world->records.begin()),
                                        std::make_move_iterator(world->records.end()));
                    ++unit.copied;
                }
                else
                {
                    if (!check_asset(file, label, record.importer))
                    {
                        unit.failed.push_back(record.path);
                        return;
                    }
                    // An engine or plugin asset is copied to
                    // <prefix>/<path>, where the VFS reads <prefix>:/<path>
                    // from the game's content root.
                    const std::string copied =
                        from != nullptr ? from->prefix + "/" + record.path.substr(from->lead.size()) : record.path;
                    // A split scene ships joined into one file, as it
                    // would be whole; its object files are no assets.
                    std::string scene_text;
                    const bool split = record.importer == "scene" && core::os::read_text_file(file, scene_text) &&
                                       is_split_scene(scene_text);
                    if (split)
                    {
                        std::string error;
                        const std::optional<std::string> joined = read_scene_source(file, &error);
                        if (!joined.has_value() ||
                            !write_bytes(record_root / core::os::utf8_path(copied), joined->data(), joined->size()))
                        {
                            LOG_ERR("cook: the split scene %s could not be joined: %s", label.c_str(), error.c_str());
                            unit.failed.push_back(record.path);
                            return;
                        }
                    }
                    else if (!copy_asset(file, record_root / core::os::utf8_path(copied)))
                    {
                        unit.failed.push_back(record.path);
                        return;
                    }
                    ++unit.copied;
                }
                if (from != nullptr)
                {
                    kept.push_back(record.path);
                }
            }
            catch (const std::exception& error)
            {
                LOG_ERR("cook: %s could not be cooked: %s", label.c_str(), error.what());
                unit.failed.push_back(record.path);
            }
        };
        // The units another machine can make go to the distributor first, which has them made into the cache that
        // the cook below then takes them from, so the output is what a cook of every unit here makes.
        if (options.distributor != nullptr && options.cache != nullptr)
        {
            std::vector<remote_cook_unit> remote;
            for (const std::size_t index : parallel_units)
            {
                const asset_record& record = records[index];
                if (added_of(record.path) != nullptr || !remote_cookable(record))
                {
                    continue;
                }
                const std::filesystem::path file = source_root / core::os::utf8_path(record.path);
                std::vector<std::pair<std::string, std::filesystem::path>> files = remote_unit_files(record, file);
                if (!files.empty())
                {
                    remote.push_back(remote_cook_unit{record, std::move(files)});
                }
            }
            if (!remote.empty())
            {
                options.distributor->distribute(
                    remote,
                    [&](std::size_t unit)
                    {
                        std::string error;
                        if (!cook_into_cache(source_root, remote[unit].record, *options.cache, &error))
                        {
                            // The cook below cooks it again and reports why.
                            LOG_DBG("cook: %s: %s", remote[unit].record.path.c_str(), error.c_str());
                        }
                    });
            }
        }
        run_units(parallel_units, options.jobs, cook_unit);
        for (const std::size_t index : world_units)
        {
            cook_unit(index);
        }
        for (const cook_report& unit : unit_reports)
        {
            add_report(report, unit);
        }

#if ALPHA_WITH_AUDIO
        if (!database.cooked())
        {
            for (auto& [track, audio] : cook_viseme_tracks(
                     database,
                     records,
                     source_root,
                     [&](const std::string& path) { return chunk_root(output_root, chunk_name_of(path)); },
                     report))
            {
                // A track is its audio's chunk's.
                chunk_of[track.path] = chunk_name_of(audio);
                hlod_records.push_back(std::move(track));
            }
        }
#endif
        records.insert(
            records.end(), std::make_move_iterator(hlod_records.begin()), std::make_move_iterator(hlod_records.end()));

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

        // A manifest per chunk, each listing its chunk's assets; one for every chunk the project names, so each
        // mounts as content even when it holds nothing.
        std::map<std::string, std::vector<asset_record>> by_chunk;
        by_chunk[std::string{base_chunk}];
        for (const content_chunk& chunk : options.chunks)
        {
            by_chunk[chunk.name];
        }
        for (asset_record& record : records)
        {
            const std::string chunk = chunk_name_of(record.path);
            by_chunk[chunk].push_back(std::move(record));
        }
        for (const auto& [chunk, chunk_records] : by_chunk)
        {
            const std::filesystem::path root = chunk_root(output_root, chunk);
            if (!write_asset_manifest(root / std::filesystem::path{asset_manifest_name}, chunk_records))
            {
                report.failed.emplace_back(chunk == base_chunk ? std::string{asset_manifest_name}
                                                               : chunk + "/" + std::string{asset_manifest_name});
            }
        }
        LOG_INF("cook: %zu textures, %zu models, %zu encoded audio clips, %zu viseme tracks, %zu string tables, "
                "%zu navigation meshes, %zu navigation volumes, %zu fractures, %zu IES profiles, %zu motion databases, "
                "%zu animation textures, "
                "%zu reflection probe captures, "
                "%zu world cell HLODs, %zu lightmaps, "
                "%zu irradiance volumes and %zu other assets "
                "(%zu of them the engine's, %zu the plugins') from %s into %s%s",
                report.textures,
                report.models,
                report.audio,
                report.viseme_tracks,
                report.string_tables,
                report.navmeshes,
                report.nav_volumes,
                report.fractures,
                report.ies_profiles,
                report.motion_databases,
                report.animation_textures,
                report.reflection_captures,
                report.hlods,
                report.lightmaps,
                report.irradiance_volumes,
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
        if (options.cache != nullptr)
        {
            LOG_INF("cook: derived data cache: %zu hits, %zu misses", report.cache_hits, report.cache_misses);
            if (report.hlods > 0)
            {
                LOG_INF("cook: %zu of %zu world cell HLODs unchanged, taken from the derived data cache",
                        report.hlods_reused,
                        report.hlods);
            }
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
        // The project's chunks, each cooked into a content root of its own; the cooked project keeps them, as the
        // engine mounts them by name.
        if (const auto chunks = document.find("chunks"); chunks != document.end())
        {
            std::string error;
            std::optional<std::vector<content_chunk>> parsed = parse_content_chunks(*chunks, error);
            if (!parsed.has_value())
            {
                LOG_ERR("cook: %s: %s", label.c_str(), error.c_str());
                return false;
            }
            project_options.chunks = std::move(*parsed);
        }

        // The project's content version, which the release manifest records and a patch is named by.
        release_manifest release;
        if (const auto version = document.find("content_version"); version != document.end())
        {
            if (!version->is_string() || !valid_content_version(version->get<std::string>()))
            {
                LOG_ERR("cook: %s: content_version is not a content version (letters, digits, '.', '_' and '-')",
                        label.c_str());
                return false;
            }
            release.content_version = version->get<std::string>();
        }
        if (options.patch_against.has_value())
        {
            const std::string& base_version = options.patch_against->content_version;
            if (release.content_version.empty() || base_version.empty() || base_version == release.content_version)
            {
                LOG_ERR("cook: %s: a patch needs the project's content_version and the release's, and they must "
                        "differ (the project names '%s', the release '%s')",
                        label.c_str(),
                        release.content_version.c_str(),
                        base_version.c_str());
                return false;
            }
        }

        const cook_report cooked = cook_content(source_root, output_directory / "content", project_options);
        if (report != nullptr)
        {
            *report = cooked;
        }
        std::vector<std::string> chunks{std::string{base_chunk}};
        for (const content_chunk& chunk : project_options.chunks)
        {
            chunks.push_back(chunk.name);
        }
        // Each chunk's asset manifest names the content version, so a content root, and a patch made from it, tells
        // the engine which version it holds (assets/content_patches.hpp).
        bool listed = true;
        if (!release.content_version.empty())
        {
            for (const std::string& chunk : chunks)
            {
                const std::filesystem::path manifest_path =
                    chunk_root(output_directory / "content", chunk) / std::filesystem::path{asset_manifest_name};
                std::string manifest_text;
                if (!core::os::read_text_file(manifest_path, manifest_text))
                {
                    continue;
                }
                nlohmann::ordered_json manifest = nlohmann::ordered_json::parse(manifest_text, nullptr, false);
                if (!manifest.is_object())
                {
                    continue;
                }
                manifest["content_version"] = release.content_version;
                const std::string versioned = manifest.dump(4) + "\n";
                listed = write_bytes(manifest_path, versioned.data(), versioned.size()) && listed;
            }
        }
        // What this cook released, taken from each chunk's content root before it is packed.
        for (const std::string& chunk : chunks)
        {
            std::optional<std::map<std::string, release_entry>> entries =
                release_entries_of(chunk_root(output_directory / "content", chunk));
            if (!entries.has_value())
            {
                LOG_ERR("cook: could not read the cooked files of the chunk '%s' for the release manifest",
                        chunk.c_str());
                listed = false;
                continue;
            }
            release.chunks[chunk] = std::move(*entries);
        }
        const std::string release_text = to_json_text(release);
        listed = listed && write_bytes(output_directory / std::string{release_manifest_file_name},
                                       release_text.data(),
                                       release_text.size());
        // A patch per chunk: its files that differ from the release's, the release's chunk files a new chunk lacks.
        // Every manifest names the new content version, so a chunk whose files are as released is patched by its
        // manifest alone, and every chunk moves to the new version.
        bool patched = true;
        if (options.patch_against.has_value() && listed)
        {
            static const std::map<std::string, release_entry> none;
            for (const std::string& chunk : chunks)
            {
                const auto released_chunk = options.patch_against->chunks.find(chunk);
                const std::map<std::string, release_entry>& released =
                    released_chunk != options.patch_against->chunks.end() ? released_chunk->second : none;
                const std::map<std::string, release_entry>& cooked_files = release.chunks.at(chunk);
                if (released == cooked_files)
                {
                    LOG_INF("cook: the chunk '%s' is as released; no patch", chunk.c_str());
                    continue;
                }
                const std::filesystem::path archive =
                    output_directory / core::os::utf8_path(patch_archive_name(chunk, release.content_version));
                std::size_t changed = 0;
                std::size_t removed = 0;
                const content_patch_info info{release.content_version, options.patch_against->content_version, chunk};
                if (write_content_patch(chunk_root(output_directory / "content", chunk),
                                        archive,
                                        released,
                                        cooked_files,
                                        info,
                                        changed,
                                        removed))
                {
                    LOG_INF(
                        "cook: patched the chunk '%s' from %s to %s into %s: %zu files added or changed, %zu removed",
                        chunk.c_str(),
                        info.base_version.c_str(),
                        info.content_version.c_str(),
                        core::os::path_to_utf8(archive).c_str(),
                        changed,
                        removed);
                }
                else
                {
                    patched = false;
                }
            }
        }
        bool packed = true;
        document["content_root"] = "content";
        if (project_options.archive)
        {
            for (const std::string& chunk : chunks)
            {
                const std::filesystem::path directory = chunk_root(output_directory / "content", chunk);
                const std::filesystem::path archive = chunk_root(output_directory / "content.apak", chunk);
                std::string error;
                if (core::write_archive_from_directory(directory, archive, error))
                {
                    std::filesystem::remove_all(directory, ec);
                    LOG_INF("cook: packed %s into %s",
                            chunk == base_chunk ? "the content" : ("the chunk '" + chunk + "'").c_str(),
                            core::os::path_to_utf8(archive).c_str());
                }
                else
                {
                    LOG_ERR("cook: could not pack %s into an archive: %s",
                            core::os::path_to_utf8(directory).c_str(),
                            error.c_str());
                    packed = false;
                }
            }
            if (packed)
            {
                document["content_root"] = "content.apak";
            }
        }
        const std::string written = document.dump(4) + "\n";
        const bool project_written = write_bytes(output_directory / "project.json", written.data(), written.size());
        return project_written && listed && patched && packed && cooked.ok();
    }

    bool cook_into_cache(const std::filesystem::path& content_root,
                         const asset_record& record,
                         derived_data_cache& cache,
                         std::string* error)
    {
        const auto fail = [error](std::string reason)
        {
            if (error != nullptr)
            {
                *error = std::move(reason);
            }
            return false;
        };
        if (!remote_cookable(record))
        {
            return fail("no unit another machine cooks: " + record.importer);
        }
        // Absolute, as cook_content's root is, so a model's image files are written relative to it alike.
        std::error_code absolute_ec;
        const std::filesystem::path root = std::filesystem::absolute(content_root, absolute_ec).lexically_normal();
        const std::filesystem::path file = root / core::os::utf8_path(record.path);
        const std::string& label = record.path;
        // The counts of a unit made here go nowhere: the cook that takes it from the cache counts it.
        cook_report unit;
        std::vector<std::byte> bytes;
        try
        {
            if (record.importer == "texture" && record.settings.value("virtual", false))
            {
                bytes = through_cache(&cache,
                                      unit,
                                      derived_key("virtual_texture", record, file, {}),
                                      false,
                                      [&] { return cook_virtual_texture(file, label, record.settings); });
            }
            else if (record.importer == "texture")
            {
                bytes = through_cache(&cache,
                                      unit,
                                      derived_key("texture", record, file, {}),
                                      false,
                                      [&] { return cook_texture(file, label, record.settings); });
            }
            else if (record.importer == "model")
            {
                bytes = through_cache(
                    &cache,
                    unit,
                    derived_key("model", record, file, {}),
                    true,
                    [&] { return cook_model(file, root, {}, label, record.settings, unit.lightmapped_meshes); });
            }
            else if (record.importer == "fracture")
            {
                bytes = through_cache(&cache,
                                      unit,
                                      derived_key("fracture", record, file, {}),
                                      false,
                                      [&] { return cook_fracture(file, label); });
            }
            else
            {
                std::optional<cooked_audio> audio = cook_audio_through_cache(&cache, unit, record, file, label);
                if (audio.has_value())
                {
                    bytes = std::move(audio->bytes);
                }
            }
        }
        catch (const std::exception& e)
        {
            return fail(e.what());
        }
        if (bytes.empty())
        {
            return fail("it did not cook");
        }
        return true;
    }

    std::string cook_identity()
    {
        // The compiler and the build configuration, since floating point maths may round differently with either:
        // the cook is the same bytes from the same tool build alone.
#if defined(__clang__)
        const std::string compiler = "clang " + std::to_string(__clang_major__) + "." + std::to_string(__clang_minor__);
#elif defined(__GNUC__)
        const std::string compiler = "gcc " + std::to_string(__GNUC__) + "." + std::to_string(__GNUC_MINOR__);
#elif defined(_MSC_VER)
        const std::string compiler = "msvc " + std::to_string(_MSC_VER);
#else
        const std::string compiler = "unknown compiler";
#endif
        // The build configuration tells Development (optimised, asserts kept) from Debug and Release, which NDEBUG
        // alone does not; a build with no configuration falls back to whether asserts are compiled out.
        std::string_view configuration = ALPHAENGINE_CONFIGURATION;
        if (configuration.empty())
        {
#if defined(NDEBUG)
            configuration = "unnamed optimised";
#else
            configuration = "unnamed unoptimised";
#endif
        }
        std::string identity = core::version::get_version();
        identity += " ";
        identity += k_platform;
        identity += " audio=";
        identity += alpha::config::audio ? "1" : "0";
        identity += " physics=";
        identity += alpha::config::physics ? "1" : "0";
        identity += " ";
        identity += compiler;
        identity += " ";
        identity += configuration;
        return identity;
    }
} // namespace assets
