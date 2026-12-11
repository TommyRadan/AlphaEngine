// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/gltf_importer.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <assets/tangent.hpp>
#include <assets/vertex.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/profiler.hpp>
#include <core/vfs/vfs.hpp>

// cgltf is a single-header library; this is its one implementation unit
// (the same arrangement as stb_image in assets/image.cpp).
#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

namespace assets
{
    namespace
    {
        namespace math = core::math;

        using base_vertex = vertex_position_uv_normal;
        using tangent_vertex = vertex_position_uv_normal_tangent;
        using skin_vertex = vertex_position_uv_normal_tangent_skin;

        // Thrown by the geometry builder, so a primitive that cannot be
        // imported is skipped without an entry in the document.
        struct primitive_import_error : std::runtime_error
        {
            using std::runtime_error::runtime_error;
        };

        struct cgltf_data_deleter
        {
            void operator()(cgltf_data* data) const noexcept
            {
                cgltf_free(data);
            }
        };
        using cgltf_data_ptr = std::unique_ptr<cgltf_data, cgltf_data_deleter>;

        const char* result_name(cgltf_result result)
        {
            switch (result)
            {
            case cgltf_result_success:
                return "success";
            case cgltf_result_data_too_short:
                return "data too short";
            case cgltf_result_unknown_format:
                return "unknown format";
            case cgltf_result_invalid_json:
                return "invalid JSON";
            case cgltf_result_invalid_gltf:
                return "invalid glTF";
            case cgltf_result_invalid_options:
                return "invalid options";
            case cgltf_result_file_not_found:
                return "file not found";
            case cgltf_result_io_error:
                return "I/O error";
            case cgltf_result_out_of_memory:
                return "out of memory";
            case cgltf_result_legacy_gltf:
                return "legacy (1.0) glTF";
            default:
                return "unknown error";
            }
        }

        const char* topology_name(cgltf_primitive_type type)
        {
            switch (type)
            {
            case cgltf_primitive_type_points:
                return "POINTS";
            case cgltf_primitive_type_lines:
                return "LINES";
            case cgltf_primitive_type_line_loop:
                return "LINE_LOOP";
            case cgltf_primitive_type_line_strip:
                return "LINE_STRIP";
            case cgltf_primitive_type_triangles:
                return "TRIANGLES";
            case cgltf_primitive_type_triangle_strip:
                return "TRIANGLE_STRIP";
            case cgltf_primitive_type_triangle_fan:
                return "TRIANGLE_FAN";
            default:
                return "unknown";
            }
        }

        // The stable identity every cache key for this file hangs off:
        // "gltf:<canonical path>", so the same file reached through two
        // spellings shares one set of uploads.
        std::string file_identity(const std::filesystem::path& path)
        {
            return "gltf:" + core::default_vfs().canonical_key(path);
        }

        // cgltf's file hooks, so the .gltf / .glb itself and every external
        // .bin it references are read through the virtual filesystem: a
        // mount-relative model path resolves its buffers under the same
        // mount. cgltf combines the glTF's directory with each (decoded)
        // buffer URI before calling read, so `path` arrives fully spelled.
        // The bytes come from the memory hooks' allocator (malloc by default)
        // because cgltf_free releases the glTF's own file data through it.
        cgltf_result vfs_file_read(const cgltf_memory_options* memory_options,
                                   const cgltf_file_options* /*file_options*/,
                                   const char* path,
                                   cgltf_size* size,
                                   void** data)
        {
            std::vector<std::byte> bytes;
            if (!core::default_vfs().read_file(core::os::utf8_path(path), bytes))
            {
                return cgltf_result_file_not_found;
            }
            // A non-zero *size is the byte count the caller expects (a buffer's
            // declared length); a shorter file cannot satisfy it.
            cgltf_size wanted = size != nullptr ? *size : 0;
            if (wanted == 0)
            {
                wanted = bytes.size();
            }
            else if (bytes.size() < wanted)
            {
                return cgltf_result_io_error;
            }

            void* (*allocate)(void*, cgltf_size) = memory_options->alloc_func;
            void* block = allocate != nullptr ? allocate(memory_options->user_data, wanted) : std::malloc(wanted);
            if (block == nullptr)
            {
                return cgltf_result_out_of_memory;
            }
            if (wanted > 0)
            {
                std::memcpy(block, bytes.data(), wanted);
            }
            if (size != nullptr)
            {
                *size = wanted;
            }
            if (data != nullptr)
            {
                *data = block;
            }
            return cgltf_result_success;
        }

        void vfs_file_release(const cgltf_memory_options* memory_options,
                              const cgltf_file_options* /*file_options*/,
                              void* data,
                              cgltf_size /*size*/)
        {
            void (*release)(void*, void*) = memory_options->free_func;
            if (release != nullptr)
            {
                release(memory_options->user_data, data);
            }
            else
            {
                std::free(data);
            }
        }

        // Decodes a base64 payload (as found after the comma of a data URI).
        // Returns an empty vector on any character outside the alphabet.
        std::vector<uint8_t> decode_base64(const char* text)
        {
            std::vector<uint8_t> out;
            uint32_t buffer = 0;
            int bits = 0;
            for (const char* p = text; *p != '\0' && *p != '='; ++p)
            {
                const char c = *p;
                int value = -1;
                if (c >= 'A' && c <= 'Z')
                {
                    value = c - 'A';
                }
                else if (c >= 'a' && c <= 'z')
                {
                    value = c - 'a' + 26;
                }
                else if (c >= '0' && c <= '9')
                {
                    value = c - '0' + 52;
                }
                else if (c == '+')
                {
                    value = 62;
                }
                else if (c == '/')
                {
                    value = 63;
                }
                else
                {
                    return {};
                }
                buffer = (buffer << 6) | static_cast<uint32_t>(value);
                bits += 6;
                if (bits >= 8)
                {
                    bits -= 8;
                    out.push_back(static_cast<uint8_t>((buffer >> bits) & 0xffu));
                }
            }
            return out;
        }

        // A data URI's base64 payload, or nullptr when @p uri is not one.
        const char* data_uri_payload(const char* uri)
        {
            if (uri == nullptr || std::strncmp(uri, "data:", 5) != 0)
            {
                return nullptr;
            }
            const char* comma = std::strchr(uri, ',');
            if (comma == nullptr || comma - uri < 7 || std::strncmp(comma - 7, ";base64", 7) != 0)
            {
                return nullptr;
            }
            return comma + 1;
        }

        bool is_file_uri(const char* uri)
        {
            return uri != nullptr && std::strncmp(uri, "data:", 5) != 0 && std::strstr(uri, "://") == nullptr;
        }

        // Resolves a relative, percent-encoded glTF URI against the file's
        // directory.
        std::filesystem::path resolve_file_uri(const std::filesystem::path& base_dir, const char* uri)
        {
            std::string decoded = uri;
            decoded.resize(cgltf_decode_uri(decoded.data()));
            return base_dir / core::os::utf8_path(decoded);
        }

        // Unpacks @p accessor into floats, converting normalized integer
        // components, and checks it carries @p components values per element.
        bool unpack_floats(const cgltf_accessor& accessor,
                           std::size_t components,
                           std::vector<float>& out,
                           const char* attribute,
                           const std::string& label)
        {
            if (cgltf_num_components(accessor.type) != components)
            {
                LOG_WRN("gltf: %s attribute of %s has %zu components, expected %zu",
                        attribute,
                        label.c_str(),
                        cgltf_num_components(accessor.type),
                        components);
                return false;
            }
            out.resize(accessor.count * components);
            const cgltf_size unpacked = cgltf_accessor_unpack_floats(&accessor, out.data(), out.size());
            if (unpacked != out.size())
            {
                LOG_WRN("gltf: could not read the %s attribute of %s", attribute, label.c_str());
                return false;
            }
            return true;
        }

        math::vec3 read_vec3(const std::vector<float>& values, std::size_t index)
        {
            return math::vec3{values[index * 3], values[index * 3 + 1], values[index * 3 + 2]};
        }

        math::vec2 read_vec2(const std::vector<float>& values, std::size_t index)
        {
            return math::vec2{values[index * 2], values[index * 2 + 1]};
        }

        math::vec4 read_vec4(const std::vector<float>& values, std::size_t index)
        {
            return math::vec4{values[index * 4], values[index * 4 + 1], values[index * 4 + 2], values[index * 4 + 3]};
        }

        // The file's object-space box for a POSITION accessor, when it
        // supplies min / max (the spec requires them). Forwarded as
        // mesh_data::bounds so the geometry carries the authoritative box;
        // a file that omits them leaves it unset and the positions are
        // scanned instead (mesh_data::compute_bounds).
        std::optional<math::aabb> accessor_bounds(const cgltf_accessor& position)
        {
            if (!position.has_min || !position.has_max)
            {
                return std::nullopt;
            }
            return math::aabb{math::vec3{position.min[0], position.min[1], position.min[2]},
                              math::vec3{position.max[0], position.max[1], position.max[2]}};
        }

        // A tangent for records that carry none and cannot derive one. Only
        // acceptable when nothing samples a normal map through it.
        std::vector<tangent_vertex> with_placeholder_tangents(const std::vector<base_vertex>& vertices)
        {
            std::vector<tangent_vertex> out;
            out.reserve(vertices.size());
            for (const base_vertex& v : vertices)
            {
                out.push_back(tangent_vertex{v.pos, v.uv, v.normal, math::vec4{1.0f, 0.0f, 0.0f, 1.0f}});
            }
            return out;
        }

        // Unpacks a JOINTS_0 accessor (u8 or u16 VEC4) into four indices per
        // vertex.
        bool unpack_joints(const cgltf_accessor& accessor, std::vector<cgltf_uint>& out, const std::string& label)
        {
            if (cgltf_num_components(accessor.type) != 4)
            {
                LOG_WRN("gltf: JOINTS_0 attribute of %s has %zu components, expected 4",
                        label.c_str(),
                        cgltf_num_components(accessor.type));
                return false;
            }
            out.resize(accessor.count * 4);
            for (std::size_t v = 0; v < accessor.count; ++v)
            {
                if (!cgltf_accessor_read_uint(&accessor, v, &out[v * 4], 4))
                {
                    LOG_WRN("gltf: could not read the JOINTS_0 attribute of %s", label.c_str());
                    return false;
                }
            }
            return true;
        }

        // The skinned records: each tangent record with the joints and
        // weights of the source vertex it was built from. Weights are
        // renormalised to sum to 1 (quantised exports drift); a vertex with
        // no weight at all is bound wholly to its first joint.
        std::vector<skin_vertex> with_skin(const std::vector<tangent_vertex>& records,
                                           const std::vector<uint32_t>& sources,
                                           const std::vector<cgltf_uint>& joints,
                                           const std::vector<float>& weights)
        {
            std::vector<skin_vertex> out;
            out.reserve(records.size());
            for (std::size_t v = 0; v < records.size(); ++v)
            {
                const std::size_t source = sources[v];
                skin_vertex record{};
                record.pos = records[v].pos;
                record.uv = records[v].uv;
                record.normal = records[v].normal;
                record.tangent = records[v].tangent;
                for (std::size_t k = 0; k < 4; ++k)
                {
                    record.joints[k] = static_cast<uint16_t>(std::min<cgltf_uint>(joints[source * 4 + k], UINT16_MAX));
                }
                const math::vec4 w = read_vec4(weights, source);
                const float sum = w.x + w.y + w.z + w.w;
                record.weights = sum > 0.0f ? w / sum : math::vec4{1.0f, 0.0f, 0.0f, 0.0f};
                out.push_back(record);
            }
            return out;
        }

        // The morph targets of @p primitive, following the vertices the
        // records were built from (@p sources: output vertex -> file vertex,
        // so the flat-shading split carries them too). A channel the file
        // gives no offsets for, or that cannot be read (warned about), stays
        // empty. Normal offsets are dropped for flat-shaded geometry, whose
        // normals are the faces', and tangent offsets for geometry whose
        // tangents were derived rather than read, since neither base they
        // offset is the file's.
        std::vector<morph_target> read_morph_targets(const cgltf_primitive& primitive,
                                                     const std::vector<uint32_t>& sources,
                                                     std::size_t vertex_count,
                                                     bool file_normals,
                                                     bool file_tangents,
                                                     const std::string& label)
        {
            std::vector<morph_target> targets(primitive.targets_count);
            for (std::size_t t = 0; t < primitive.targets_count; ++t)
            {
                const cgltf_morph_target& source = primitive.targets[t];
                for (std::size_t a = 0; a < source.attributes_count; ++a)
                {
                    const cgltf_attribute& attribute = source.attributes[a];
                    std::vector<math::vec3>* channel = nullptr;
                    const char* name = "";
                    if (attribute.type == cgltf_attribute_type_position && attribute.index == 0)
                    {
                        channel = &targets[t].positions;
                        name = "morph target POSITION";
                    }
                    else if (attribute.type == cgltf_attribute_type_normal && attribute.index == 0 && file_normals)
                    {
                        channel = &targets[t].normals;
                        name = "morph target NORMAL";
                    }
                    else if (attribute.type == cgltf_attribute_type_tangent && attribute.index == 0 && file_tangents)
                    {
                        channel = &targets[t].tangents;
                        name = "morph target TANGENT";
                    }
                    if (channel == nullptr || attribute.data == nullptr)
                    {
                        continue;
                    }
                    std::vector<float> values;
                    if (attribute.data->count != vertex_count ||
                        !unpack_floats(*attribute.data, 3, values, name, label))
                    {
                        LOG_WRN("gltf: %s of target %zu of %s does not match the vertices; skipped",
                                name,
                                t,
                                label.c_str());
                        continue;
                    }
                    channel->reserve(sources.size());
                    for (const uint32_t vertex : sources)
                    {
                        channel->push_back(read_vec3(values, vertex));
                    }
                }
            }
            return targets;
        }

        // The primitive's TEXCOORD_1 as lightmap UVs, one per output vertex
        // (@p sources names the file vertex each was built from); empty, with
        // a warning, when the channel is unreadable or leaves [0, 1], which a
        // lightmap's UVs never do, and silently when there is none.
        std::vector<math::vec2> read_lightmap_uvs(const cgltf_primitive& primitive,
                                                  const std::vector<uint32_t>& sources,
                                                  std::size_t vertex_count,
                                                  const std::string& label)
        {
            const cgltf_accessor* texcoord = cgltf_find_accessor(&primitive, cgltf_attribute_type_texcoord, 1);
            if (texcoord == nullptr)
            {
                return {};
            }
            std::vector<float> values;
            if (texcoord->count != vertex_count || !unpack_floats(*texcoord, 2, values, "TEXCOORD_1", label))
            {
                return {};
            }
            for (const float value : values)
            {
                if (!(value >= 0.0f && value <= 1.0f))
                {
                    LOG_WRN("gltf: the TEXCOORD_1 of %s leaves [0, 1], so it is not a lightmap's; not imported",
                            label.c_str());
                    return {};
                }
            }
            std::vector<math::vec2> uvs;
            uvs.reserve(sources.size());
            for (const uint32_t source : sources)
            {
                uvs.push_back(read_vec2(values, source));
            }
            return uvs;
        }

        // Builds the vertex_position_uv_normal_tangent records (with the skin
        // channels, vertex_position_uv_normal_tangent_skin, when the
        // primitive has JOINTS_0 and WEIGHTS_0) and 32-bit indices of one
        // TRIANGLES primitive. Throws primitive_import_error (after warning)
        // when the attributes cannot be read.
        mesh_data
        build_geometry(const cgltf_primitive& primitive, const gltf_import_options& options, const std::string& label)
        {
            const cgltf_accessor* position = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
            const cgltf_accessor* normal = cgltf_find_accessor(&primitive, cgltf_attribute_type_normal, 0);
            const cgltf_accessor* texcoord = cgltf_find_accessor(&primitive, cgltf_attribute_type_texcoord, 0);
            const cgltf_accessor* tangent = cgltf_find_accessor(&primitive, cgltf_attribute_type_tangent, 0);
            const cgltf_accessor* joint = cgltf_find_accessor(&primitive, cgltf_attribute_type_joints, 0);
            const cgltf_accessor* weight = cgltf_find_accessor(&primitive, cgltf_attribute_type_weights, 0);

            std::vector<float> positions;
            if (position == nullptr || position->count == 0 ||
                !unpack_floats(*position, 3, positions, "POSITION", label))
            {
                throw primitive_import_error{"missing POSITION"};
            }
            const std::size_t vertex_count = position->count;

            // The optional channels: a mismatched or unreadable one is
            // dropped (warned about) rather than failing the primitive.
            std::vector<float> normals;
            const bool has_normals = normal != nullptr && normal->count == vertex_count &&
                                     unpack_floats(*normal, 3, normals, "NORMAL", label);
            std::vector<float> uvs;
            const bool has_uvs = texcoord != nullptr && texcoord->count == vertex_count &&
                                 unpack_floats(*texcoord, 2, uvs, "TEXCOORD_0", label);
            std::vector<float> tangents;
            const bool has_tangents = tangent != nullptr && tangent->count == vertex_count &&
                                      unpack_floats(*tangent, 4, tangents, "TANGENT", label);
            std::vector<cgltf_uint> joints;
            std::vector<float> weights;
            const bool has_skin = joint != nullptr && weight != nullptr && joint->count == vertex_count &&
                                  weight->count == vertex_count && unpack_joints(*joint, joints, label) &&
                                  unpack_floats(*weight, 4, weights, "WEIGHTS_0", label);
            if (has_skin && cgltf_find_accessor(&primitive, cgltf_attribute_type_joints, 1) != nullptr)
            {
                LOG_WRN("gltf: %s has more than four joint influences per vertex; only JOINTS_0 / WEIGHTS_0 "
                        "are imported",
                        label.c_str());
            }

            // Indices: widen u8 / u16 / u32 to u32, or number the vertices for
            // a non-indexed primitive.
            std::vector<uint32_t> indices;
            if (primitive.indices != nullptr)
            {
                indices.resize(primitive.indices->count);
                if (cgltf_accessor_unpack_indices(
                        primitive.indices, indices.data(), sizeof(uint32_t), indices.size()) != indices.size())
                {
                    LOG_WRN("gltf: could not read the indices of %s", label.c_str());
                    throw primitive_import_error{"unreadable indices"};
                }
            }
            else
            {
                indices.resize(vertex_count);
                std::iota(indices.begin(), indices.end(), 0u);
            }
            if (indices.size() % 3 != 0)
            {
                LOG_WRN("gltf: %s has %zu indices, not a multiple of 3; trailing vertices dropped",
                        label.c_str(),
                        indices.size());
                indices.resize(indices.size() - indices.size() % 3);
            }
            for (const uint32_t index : indices)
            {
                if (index >= vertex_count)
                {
                    LOG_WRN("gltf: %s indexes vertex %u of %zu", label.c_str(), index, vertex_count);
                    throw primitive_import_error{"index out of range"};
                }
            }
            if (indices.empty())
            {
                LOG_WRN("gltf: %s has no triangles", label.c_str());
                throw primitive_import_error{"no triangles"};
            }

            // sources[v] is the file vertex output vertex v was built from, so
            // the skin channels follow the flat-shading split below.
            std::vector<base_vertex> vertices;
            std::vector<uint32_t> sources;
            std::vector<tangent_vertex> records;
            if (has_normals)
            {
                vertices.resize(vertex_count);
                sources.resize(vertex_count);
                std::iota(sources.begin(), sources.end(), 0u);
                for (std::size_t v = 0; v < vertex_count; ++v)
                {
                    vertices[v].pos = read_vec3(positions, v);
                    vertices[v].uv = has_uvs ? read_vec2(uvs, v) : math::vec2{0.0f, 0.0f};
                    vertices[v].normal = read_vec3(normals, v);
                }

                if (has_tangents)
                {
                    records.reserve(vertex_count);
                    for (std::size_t v = 0; v < vertex_count; ++v)
                    {
                        records.push_back(tangent_vertex{
                            vertices[v].pos, vertices[v].uv, vertices[v].normal, read_vec4(tangents, v)});
                    }
                }
            }
            else
            {
                // No normals: the spec says to shade flat, ignoring any
                // supplied tangents. Every triangle gets its own three
                // vertices carrying the face normal.
                vertices.reserve(indices.size());
                for (std::size_t t = 0; t + 2 < indices.size(); t += 3)
                {
                    const math::vec3 a = read_vec3(positions, indices[t]);
                    const math::vec3 b = read_vec3(positions, indices[t + 1]);
                    const math::vec3 c = read_vec3(positions, indices[t + 2]);
                    math::vec3 face_normal = math::cross(b - a, c - a);
                    if (math::length(face_normal) > 0.0f)
                    {
                        face_normal = math::normalize(face_normal);
                    }
                    else
                    {
                        face_normal = math::vec3{0.0f, 0.0f, 1.0f};
                    }
                    for (std::size_t corner = 0; corner < 3; ++corner)
                    {
                        const uint32_t source = indices[t + corner];
                        vertices.push_back(base_vertex{read_vec3(positions, source),
                                                       has_uvs ? read_vec2(uvs, source) : math::vec2{0.0f, 0.0f},
                                                       face_normal});
                        sources.push_back(source);
                    }
                }
                indices.resize(vertices.size());
                std::iota(indices.begin(), indices.end(), 0u);
            }

            if (records.empty())
            {
                records = options.generate_missing_tangents ? generate_tangents(vertices, indices)
                                                            : with_placeholder_tangents(vertices);
            }
            mesh_data geometry =
                has_skin ? mesh_data::from_vertices(with_skin(records, sources, joints, weights), std::move(indices))
                         : mesh_data::from_vertices(records, std::move(indices));
            if (options.lightmap_uvs)
            {
                geometry.lightmap_uvs = read_lightmap_uvs(primitive, sources, vertex_count, label);
            }
            if (primitive.targets_count > 0)
            {
                geometry.morph_targets = read_morph_targets(
                    primitive, sources, vertex_count, has_normals, has_normals && has_tangents, label);
            }
            return geometry;
        }

        std::string primitive_label(std::size_t mesh, std::size_t primitive, const std::filesystem::path& path)
        {
            return "mesh " + std::to_string(mesh) + " primitive " + std::to_string(primitive) + " of '" +
                   core::os::path_to_utf8(path) + "'";
        }

        // Whether @p primitive is one the importer turns into geometry:
        // TRIANGLES, not Draco-compressed, with a POSITION attribute. The
        // reason one is skipped is logged.
        bool importable_primitive(const cgltf_primitive& primitive, const std::string& label)
        {
            if (primitive.type == cgltf_primitive_type_lines || primitive.type == cgltf_primitive_type_line_strip)
            {
                return false; // strands, which import_strands reads
            }
            if (primitive.type != cgltf_primitive_type_triangles)
            {
                LOG_WRN("gltf: %s uses %s topology; only TRIANGLES, LINES and LINE_STRIP are imported, skipped",
                        label.c_str(),
                        topology_name(primitive.type));
                return false;
            }
            if (primitive.has_draco_mesh_compression)
            {
                LOG_WRN("gltf: %s is Draco-compressed, which is not supported; skipped", label.c_str());
                return false;
            }
            if (cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0) == nullptr)
            {
                LOG_WRN("gltf: %s has no POSITION attribute; skipped", label.c_str());
                return false;
            }
            return true;
        }

        // What the import stages share: the parsed file, where its relative
        // URIs resolve, the options, and the document they fill in.
        struct import_context
        {
            const cgltf_data& data;
            std::filesystem::path base_dir;
            std::string path_text;
            gltf_import_options options;
            gltf_document& document;

            // The file name for log lines.
            const char* path_name() const
            {
                return path_text.c_str();
            }
        };

        // Decodes image @p index of the file; std::nullopt (warned about)
        // when it cannot be.
        std::optional<image> decode_image(const import_context& ctx, std::size_t index)
        {
            const cgltf_image& source = ctx.data.images[index];
            try
            {
                if (source.buffer_view != nullptr)
                {
                    const uint8_t* bytes = cgltf_buffer_view_data(source.buffer_view);
                    if (bytes == nullptr)
                    {
                        LOG_WRN("gltf: image %zu of '%s' has no buffer data", index, ctx.path_name());
                        return std::nullopt;
                    }
                    return image{bytes, source.buffer_view->size};
                }
                if (const char* payload = data_uri_payload(source.uri); payload != nullptr)
                {
                    const std::vector<uint8_t> bytes = decode_base64(payload);
                    if (bytes.empty())
                    {
                        LOG_WRN("gltf: image %zu of '%s' has a malformed data URI", index, ctx.path_name());
                        return std::nullopt;
                    }
                    return image{bytes.data(), bytes.size()};
                }
                if (!is_file_uri(source.uri))
                {
                    LOG_WRN("gltf: image %zu of '%s' has an unsupported URI (%s)",
                            index,
                            ctx.path_name(),
                            source.uri != nullptr ? source.uri : "none");
                    return std::nullopt;
                }
                return image{core::os::path_to_utf8(resolve_file_uri(ctx.base_dir, source.uri))};
            }
            catch (const std::runtime_error&)
            {
                // assets::image already logged the decoder's reason.
                LOG_WRN(
                    "gltf: image %zu of '%s' could not be decoded; maps using it are skipped", index, ctx.path_name());
                return std::nullopt;
            }
        }

        // Every importable primitive's geometry. Fills @p primitives_by_mesh
        // (glTF mesh index -> document primitive indices) for the node links.
        void import_primitives(import_context& ctx, std::vector<std::vector<std::size_t>>& primitives_by_mesh)
        {
            gltf_document& document = ctx.document;
            primitives_by_mesh.assign(ctx.data.meshes_count, {});
            for (std::size_t i = 0; i < ctx.data.meshes_count; ++i)
            {
                const cgltf_mesh& mesh = ctx.data.meshes[i];
                for (std::size_t j = 0; j < mesh.primitives_count; ++j)
                {
                    const cgltf_primitive& primitive = mesh.primitives[j];
                    const std::string label = primitive_label(i, j, document.path);
                    if (!importable_primitive(primitive, label))
                    {
                        continue;
                    }

                    gltf_primitive imported;
                    try
                    {
                        imported.geometry = build_geometry(primitive, ctx.options, label);
                    }
                    catch (const primitive_import_error&)
                    {
                        continue; // already warned
                    }
                    imported.geometry.bounds =
                        accessor_bounds(*cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0));
                    imported.key = document.identity + "#mesh" + std::to_string(i) + "/prim" + std::to_string(j);
                    for (std::size_t t = 0; t < imported.geometry.morph_targets.size() && t < mesh.target_names_count;
                         ++t)
                    {
                        if (mesh.target_names[t] != nullptr)
                        {
                            imported.geometry.morph_targets[t].name = mesh.target_names[t];
                        }
                    }
                    imported.skinned = imported.geometry.format == vertex_format::position_uv_normal_tangent_skin;
                    imported.material =
                        primitive.material != nullptr ? cgltf_material_index(&ctx.data, primitive.material) : gltf_npos;
                    primitives_by_mesh[i].push_back(document.primitives.size());
                    document.primitives.push_back(std::move(imported));
                }
            }
        }

        // The indices of @p primitive, or 0 to count - 1 for one without.
        std::vector<uint32_t> read_primitive_indices(const cgltf_primitive& primitive, std::size_t vertex_count)
        {
            std::vector<uint32_t> indices;
            if (primitive.indices != nullptr)
            {
                indices.resize(primitive.indices->count);
                for (std::size_t i = 0; i < indices.size(); ++i)
                {
                    indices[i] = static_cast<uint32_t>(cgltf_accessor_read_index(primitive.indices, i));
                }
            }
            else
            {
                indices.resize(vertex_count);
                std::iota(indices.begin(), indices.end(), 0u);
            }
            return indices;
        }

        // Appends the strands of line primitive @p primitive to @p out: a
        // LINE_STRIP is one strand; LINES chain segment to segment where one
        // ends at the index the next starts at, each chain from the point
        // no segment ends at.
        void read_line_strands(const cgltf_primitive& primitive, const std::string& label, strand_set& out)
        {
            const cgltf_accessor* position = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
            std::vector<float> positions;
            if (position == nullptr || !unpack_floats(*position, 3, positions, "POSITION", label))
            {
                LOG_WRN("gltf: %s has no readable POSITION attribute; its strands are skipped", label.c_str());
                return;
            }
            const std::size_t vertex_count = position->count;
            std::vector<float> radii;
            for (std::size_t a = 0; a < primitive.attributes_count; ++a)
            {
                const cgltf_attribute& attribute = primitive.attributes[a];
                if (attribute.name != nullptr && std::strcmp(attribute.name, "_RADIUS") == 0 &&
                    attribute.data->count == vertex_count &&
                    !unpack_floats(*attribute.data, 1, radii, "_RADIUS", label))
                {
                    radii.clear();
                }
            }
            const std::vector<uint32_t> indices = read_primitive_indices(primitive, vertex_count);

            std::vector<math::vec3> points;
            std::vector<float> point_radii;
            const auto emit = [&](const std::vector<uint32_t>& chain)
            {
                if (chain.size() < 2)
                {
                    return;
                }
                points.clear();
                point_radii.clear();
                for (const uint32_t index : chain)
                {
                    points.push_back(read_vec3(positions, index));
                    if (!radii.empty())
                    {
                        point_radii.push_back(std::max(radii[index], 0.0f));
                    }
                }
                out.add(points, point_radii);
            };
            for (const uint32_t index : indices)
            {
                if (index >= vertex_count)
                {
                    LOG_WRN("gltf: %s indexes past its vertices; its strands are skipped", label.c_str());
                    return;
                }
            }

            if (primitive.type == cgltf_primitive_type_line_strip)
            {
                emit(indices);
                return;
            }

            // LINES: each segment's end leads to the segment starting there.
            constexpr uint32_t none = std::numeric_limits<uint32_t>::max();
            std::vector<uint32_t> next(vertex_count, none);
            std::vector<bool> ends(vertex_count, false);
            std::vector<bool> starts(vertex_count, false);
            for (std::size_t i = 0; i + 1 < indices.size(); i += 2)
            {
                next[indices[i]] = indices[i + 1];
                starts[indices[i]] = true;
                ends[indices[i + 1]] = true;
            }
            std::vector<bool> visited(vertex_count, false);
            std::vector<uint32_t> chain;
            for (std::size_t i = 0; i + 1 < indices.size(); i += 2)
            {
                const uint32_t root = indices[i];
                if (ends[root] || visited[root])
                {
                    continue;
                }
                chain.clear();
                for (uint32_t at = root; at != none && !visited[at]; at = next[at])
                {
                    visited[at] = true;
                    chain.push_back(at);
                }
                emit(chain);
            }
        }

        // Every mesh's strands, bound to the first of its TRIANGLES
        // primitives the importer read, @p primitives_by_mesh's first.
        // Fills @p strands_by_mesh (glTF mesh index -> document strands
        // index, or gltf_npos) for the node links.
        void import_strands(import_context& ctx,
                            const std::vector<std::vector<std::size_t>>& primitives_by_mesh,
                            std::vector<std::size_t>& strands_by_mesh)
        {
            gltf_document& document = ctx.document;
            strands_by_mesh.assign(ctx.data.meshes_count, gltf_npos);
            for (std::size_t i = 0; i < ctx.data.meshes_count; ++i)
            {
                const cgltf_mesh& mesh = ctx.data.meshes[i];
                gltf_strands imported;
                for (std::size_t j = 0; j < mesh.primitives_count; ++j)
                {
                    const cgltf_primitive& primitive = mesh.primitives[j];
                    if (primitive.type == cgltf_primitive_type_lines ||
                        primitive.type == cgltf_primitive_type_line_strip)
                    {
                        read_line_strands(primitive, primitive_label(i, j, document.path), imported.strands);
                    }
                }
                if (imported.strands.count() == 0)
                {
                    continue;
                }
                imported.key = document.identity + "#mesh" + std::to_string(i) + "/strands";
                if (!primitives_by_mesh[i].empty())
                {
                    imported.scalp = primitives_by_mesh[i].front();
                    bind_strand_roots(imported.strands, document.primitives[imported.scalp].geometry);
                }
                strands_by_mesh[i] = document.strands.size();
                document.strands.push_back(std::move(imported));
            }
        }

        // The wrap mode a sampler's wrapS or wrapT (@p field) names: repeat,
        // warned about, for a value glTF does not define.
        texture_wrap read_wrap(const import_context& ctx, std::size_t sampler, const char* field, cgltf_wrap_mode value)
        {
            switch (value)
            {
            case cgltf_wrap_mode_repeat:
                return texture_wrap::repeat;
            case cgltf_wrap_mode_clamp_to_edge:
                return texture_wrap::clamp_to_edge;
            case cgltf_wrap_mode_mirrored_repeat:
                return texture_wrap::mirrored_repeat;
            }
            LOG_WRN("gltf: sampler %zu of '%s' has %s %d, which glTF does not define; it repeats",
                    sampler,
                    ctx.path_name(),
                    field,
                    static_cast<int>(value));
            return texture_wrap::repeat;
        }

        // The sampling glTF sampler @p index asks for. A filter the file
        // leaves out is the viewer's choice, the default's linear filtering;
        // a value glTF does not define is warned about and read the same way.
        texture_sampler read_sampler(const import_context& ctx, std::size_t index)
        {
            const cgltf_sampler& source = ctx.data.samplers[index];
            texture_sampler sampler;
            sampler.wrap_u = read_wrap(ctx, index, "wrapS", source.wrap_s);
            sampler.wrap_v = read_wrap(ctx, index, "wrapT", source.wrap_t);

            if (source.mag_filter == cgltf_filter_type_nearest)
            {
                sampler.mag_filter = texture_filter::nearest;
            }
            else if (source.mag_filter != cgltf_filter_type_undefined && source.mag_filter != cgltf_filter_type_linear)
            {
                LOG_WRN("gltf: sampler %zu of '%s' has magFilter %d, which glTF does not define; it filters linearly",
                        index,
                        ctx.path_name(),
                        static_cast<int>(source.mag_filter));
            }

            // minFilter names the minification filter and the mip filter at
            // once; NEAREST and LINEAR read the base level alone.
            const auto minify = [&sampler](texture_filter filter, texture_mip_filter mip)
            {
                sampler.min_filter = filter;
                sampler.mip_filter = mip;
            };
            switch (source.min_filter)
            {
            case cgltf_filter_type_undefined:
                return sampler;
            case cgltf_filter_type_nearest:
                minify(texture_filter::nearest, texture_mip_filter::none);
                return sampler;
            case cgltf_filter_type_linear:
                minify(texture_filter::linear, texture_mip_filter::none);
                return sampler;
            case cgltf_filter_type_nearest_mipmap_nearest:
                minify(texture_filter::nearest, texture_mip_filter::nearest);
                return sampler;
            case cgltf_filter_type_linear_mipmap_nearest:
                minify(texture_filter::linear, texture_mip_filter::nearest);
                return sampler;
            case cgltf_filter_type_nearest_mipmap_linear:
                minify(texture_filter::nearest, texture_mip_filter::linear);
                return sampler;
            case cgltf_filter_type_linear_mipmap_linear:
                minify(texture_filter::linear, texture_mip_filter::linear);
                return sampler;
            }
            LOG_WRN("gltf: sampler %zu of '%s' has minFilter %d, which glTF does not define; it filters linearly",
                    index,
                    ctx.path_name(),
                    static_cast<int>(source.min_filter));
            return sampler;
        }

        // One entry per glTF image and texture, in the colour space the
        // materials sampling each texture expect and with its sampler;
        // every image a texture references is decoded once (external files
        // included).
        void import_textures(import_context& ctx)
        {
            gltf_document& document = ctx.document;
            document.images.resize(ctx.data.images_count);
            for (std::size_t i = 0; i < ctx.data.images_count; ++i)
            {
                const cgltf_image& source = ctx.data.images[i];
                if (source.buffer_view == nullptr && is_file_uri(source.uri))
                {
                    document.images[i].file = resolve_file_uri(ctx.base_dir, source.uri);
                }
                else
                {
                    document.images[i].key = document.identity + "#image" + std::to_string(i);
                }
            }

            // Usage bits per texture, gathered from the materials. Colour
            // (base colour; emissive and the extensions' colour textures,
            // sRGB) wins over data when a texture is, unusually, sampled
            // both ways. A slot that reads the alpha channel alone (sheen
            // roughness, specular) is data that shares an RGBA texture with
            // a colour slot by design: sRGB leaves alpha linear, so it is
            // loaded linear only where nothing samples it as colour, and
            // never conflicts with colour.
            constexpr uint8_t used_as_base_color = 1;
            constexpr uint8_t used_as_srgb_color = 2;
            constexpr uint8_t used_as_data = 4;
            constexpr uint8_t used_as_alpha_data = 8;
            std::vector<uint8_t> usage(ctx.data.textures_count, 0);
            const auto mark = [&](const cgltf_texture_view& view, uint8_t bit)
            {
                if (view.texture != nullptr)
                {
                    usage[cgltf_texture_index(&ctx.data, view.texture)] |= bit;
                }
            };
            for (std::size_t m = 0; m < ctx.data.materials_count; ++m)
            {
                const cgltf_material& material = ctx.data.materials[m];
                if (material.has_pbr_metallic_roughness)
                {
                    mark(material.pbr_metallic_roughness.base_color_texture, used_as_base_color);
                    mark(material.pbr_metallic_roughness.metallic_roughness_texture, used_as_data);
                }
                mark(material.emissive_texture, used_as_srgb_color);
                mark(material.normal_texture, used_as_data);
                mark(material.occlusion_texture, used_as_data);
                // The extensions' colour textures are sRGB, as emissive is;
                // the rest data.
                if (material.has_clearcoat)
                {
                    mark(material.clearcoat.clearcoat_texture, used_as_data);
                    mark(material.clearcoat.clearcoat_roughness_texture, used_as_data);
                    mark(material.clearcoat.clearcoat_normal_texture, used_as_data);
                }
                if (material.has_sheen)
                {
                    mark(material.sheen.sheen_color_texture, used_as_srgb_color);
                    mark(material.sheen.sheen_roughness_texture, used_as_alpha_data);
                }
                if (material.has_anisotropy)
                {
                    mark(material.anisotropy.anisotropy_texture, used_as_data);
                }
                if (material.has_specular)
                {
                    mark(material.specular.specular_texture, used_as_alpha_data);
                    mark(material.specular.specular_color_texture, used_as_srgb_color);
                }
                if (material.has_transmission)
                {
                    mark(material.transmission.transmission_texture, used_as_data);
                }
                if (material.has_volume)
                {
                    mark(material.volume.thickness_texture, used_as_data);
                }
                if (material.has_diffuse_transmission)
                {
                    mark(material.diffuse_transmission.diffuse_transmission_texture, used_as_alpha_data);
                    mark(material.diffuse_transmission.diffuse_transmission_color_texture, used_as_srgb_color);
                }
            }

            // Each sampler is read once, however many textures name it.
            std::vector<texture_sampler> samplers(ctx.data.samplers_count);
            for (std::size_t i = 0; i < ctx.data.samplers_count; ++i)
            {
                samplers[i] = read_sampler(ctx, i);
            }

            document.textures.resize(ctx.data.textures_count);
            std::vector<bool> decode_tried(ctx.data.images_count, false);
            for (std::size_t t = 0; t < ctx.data.textures_count; ++t)
            {
                const cgltf_texture& texture = ctx.data.textures[t];
                gltf_texture& imported = document.textures[t];
                if (texture.sampler != nullptr)
                {
                    imported.sampler = samplers[cgltf_sampler_index(&ctx.data, texture.sampler)];
                }
                if ((usage[t] & used_as_base_color) != 0)
                {
                    imported.space = ctx.options.base_color_space;
                }
                else if ((usage[t] & used_as_srgb_color) != 0)
                {
                    imported.space = color_space::srgb;
                }
                else if ((usage[t] & (used_as_data | used_as_alpha_data)) != 0)
                {
                    imported.space = color_space::linear;
                }
                if (texture.image == nullptr)
                {
                    LOG_WRN(
                        "gltf: texture %zu of '%s' has no image source (only plain PNG / JPEG images are supported)",
                        t,
                        ctx.path_name());
                    continue;
                }
                if ((usage[t] & (used_as_base_color | used_as_srgb_color)) != 0 && (usage[t] & used_as_data) != 0)
                {
                    LOG_WRN("gltf: texture %zu of '%s' is sampled both as colour and as data; loaded as colour",
                            t,
                            ctx.path_name());
                }

                imported.image = cgltf_image_index(&ctx.data, texture.image);
                if (!decode_tried[imported.image])
                {
                    decode_tried[imported.image] = true;
                    document.images[imported.image].pixels = decode_image(ctx, imported.image);
                }
            }
        }

        // The texture a material slot samples, or gltf_npos when the view
        // names none (or a texture without an image).
        std::size_t slot_texture(const import_context& ctx, const cgltf_texture_view& view, const char* slot)
        {
            if (view.texture == nullptr || view.texture->image == nullptr)
            {
                return gltf_npos;
            }
            if (view.texcoord != 0)
            {
                LOG_WRN("gltf: %s of '%s' samples TEXCOORD_%d; only TEXCOORD_0 is imported",
                        slot,
                        ctx.path_name(),
                        view.texcoord);
            }
            if (view.has_transform)
            {
                LOG_WRN("gltf: %s of '%s' uses KHR_texture_transform, which is ignored", slot, ctx.path_name());
            }
            return cgltf_texture_index(&ctx.data, view.texture);
        }

        math::vec3 to_vec3(const cgltf_float (&value)[3])
        {
            return math::vec3{value[0], value[1], value[2]};
        }

        // The KHR_materials_* extensions @p material uses, into @p description.
        void read_extensions(const import_context& ctx, const cgltf_material& material, gltf_material& description)
        {
            if (material.has_clearcoat)
            {
                const cgltf_clearcoat& read = material.clearcoat;
                gltf_clearcoat& layer = description.clearcoat.emplace();
                layer.factor = read.clearcoat_factor;
                layer.texture = slot_texture(ctx, read.clearcoat_texture, "clearcoatTexture");
                layer.roughness_factor = read.clearcoat_roughness_factor;
                layer.roughness_texture =
                    slot_texture(ctx, read.clearcoat_roughness_texture, "clearcoatRoughnessTexture");
                layer.normal_texture = slot_texture(ctx, read.clearcoat_normal_texture, "clearcoatNormalTexture");
                if (layer.normal_texture != gltf_npos)
                {
                    layer.normal_scale = read.clearcoat_normal_texture.scale;
                }
            }
            if (material.has_sheen)
            {
                const cgltf_sheen& read = material.sheen;
                gltf_sheen& sheen = description.sheen.emplace();
                sheen.color_factor = to_vec3(read.sheen_color_factor);
                sheen.color_texture = slot_texture(ctx, read.sheen_color_texture, "sheenColorTexture");
                sheen.roughness_factor = read.sheen_roughness_factor;
                sheen.roughness_texture = slot_texture(ctx, read.sheen_roughness_texture, "sheenRoughnessTexture");
            }
            if (material.has_anisotropy)
            {
                const cgltf_anisotropy& read = material.anisotropy;
                gltf_anisotropy& anisotropy = description.anisotropy.emplace();
                anisotropy.strength = read.anisotropy_strength;
                anisotropy.rotation = read.anisotropy_rotation;
                anisotropy.texture = slot_texture(ctx, read.anisotropy_texture, "anisotropyTexture");
            }
            if (material.has_specular)
            {
                const cgltf_specular& read = material.specular;
                gltf_specular& specular = description.specular.emplace();
                specular.factor = read.specular_factor;
                specular.texture = slot_texture(ctx, read.specular_texture, "specularTexture");
                specular.color_factor = to_vec3(read.specular_color_factor);
                specular.color_texture = slot_texture(ctx, read.specular_color_texture, "specularColorTexture");
            }
            if (material.has_transmission)
            {
                const cgltf_transmission& read = material.transmission;
                gltf_transmission& transmission = description.transmission.emplace();
                transmission.factor = read.transmission_factor;
                transmission.texture = slot_texture(ctx, read.transmission_texture, "transmissionTexture");
            }
            if (material.has_volume)
            {
                const cgltf_volume& read = material.volume;
                gltf_volume& volume = description.volume.emplace();
                volume.thickness_factor = read.thickness_factor;
                volume.thickness_texture = slot_texture(ctx, read.thickness_texture, "thicknessTexture");
                // cgltf gives the largest float for an absent distance.
                volume.attenuation_distance = read.attenuation_distance >= std::numeric_limits<float>::max()
                                                  ? std::numeric_limits<float>::infinity()
                                                  : read.attenuation_distance;
                volume.attenuation_color = to_vec3(read.attenuation_color);
            }
            if (material.has_diffuse_transmission)
            {
                const cgltf_diffuse_transmission& read = material.diffuse_transmission;
                gltf_diffuse_transmission& diffuse = description.diffuse_transmission.emplace();
                diffuse.factor = read.diffuse_transmission_factor;
                diffuse.texture = slot_texture(ctx, read.diffuse_transmission_texture, "diffuseTransmissionTexture");
                diffuse.color_factor = to_vec3(read.diffuse_transmission_color_factor);
                diffuse.color_texture =
                    slot_texture(ctx, read.diffuse_transmission_color_texture, "diffuseTransmissionColorTexture");
            }
            if (material.has_ior)
            {
                description.ior = material.ior.ior;
            }
        }

        gltf_material describe_material(const import_context& ctx, const cgltf_material& material)
        {
            gltf_material description;
            description.name = material.name != nullptr ? material.name : "";
            description.base_color_space = ctx.options.base_color_space;

            if (material.has_pbr_metallic_roughness)
            {
                const cgltf_pbr_metallic_roughness& pbr = material.pbr_metallic_roughness;
                description.base_color_factor = math::vec4{pbr.base_color_factor[0],
                                                           pbr.base_color_factor[1],
                                                           pbr.base_color_factor[2],
                                                           pbr.base_color_factor[3]};
                description.metallic_factor = pbr.metallic_factor;
                description.roughness_factor = pbr.roughness_factor;
                description.base_color_texture = slot_texture(ctx, pbr.base_color_texture, "baseColorTexture");
                // Passed through packed: G roughness, B metallic, the ORM
                // layout the renderer samples directly.
                description.metallic_roughness_texture =
                    slot_texture(ctx, pbr.metallic_roughness_texture, "metallicRoughnessTexture");
            }
            else if (material.has_pbr_specular_glossiness)
            {
                LOG_WRN("gltf: material '%s' of '%s' is specular-glossiness only, which is not supported; "
                        "using default factors",
                        description.name.c_str(),
                        ctx.path_name());
            }

            description.emissive_factor =
                math::vec3{material.emissive_factor[0], material.emissive_factor[1], material.emissive_factor[2]};
            if (material.has_emissive_strength)
            {
                description.emissive_strength = material.emissive_strength.emissive_strength;
            }
            read_extensions(ctx, material, description);
            description.normal_texture = slot_texture(ctx, material.normal_texture, "normalTexture");
            description.emissive_texture = slot_texture(ctx, material.emissive_texture, "emissiveTexture");
            // The occlusion texture is usually the metallic-roughness image
            // itself (R channel). cgltf stores strength in scale.
            description.occlusion_texture = slot_texture(ctx, material.occlusion_texture, "occlusionTexture");
            if (description.occlusion_texture != gltf_npos)
            {
                description.occlusion_strength = material.occlusion_texture.scale;
            }

            switch (material.alpha_mode)
            {
            case cgltf_alpha_mode_mask:
                description.alpha_mode = gltf_alpha_mode::mask;
                break;
            case cgltf_alpha_mode_blend:
                description.alpha_mode = gltf_alpha_mode::blend;
                break;
            default:
                description.alpha_mode = gltf_alpha_mode::opaque;
                break;
            }
            description.alpha_cutoff = material.alpha_cutoff;
            description.double_sided = material.double_sided != 0;
            return description;
        }

        // One description per glTF material.
        void import_materials(import_context& ctx)
        {
            ctx.document.materials.reserve(ctx.data.materials_count);
            for (std::size_t m = 0; m < ctx.data.materials_count; ++m)
            {
                ctx.document.materials.push_back(describe_material(ctx, ctx.data.materials[m]));
            }
        }

        // TRS of a node authored as a matrix (column-major, as glTF stores
        // it). The scale is the length of each basis column (negated on X
        // for a mirroring matrix), the rotation the normalized basis.
        void decompose_matrix(const cgltf_float* m, gltf_node& node)
        {
            node.translation = math::vec3{m[12], m[13], m[14]};

            const math::vec3 c0{m[0], m[1], m[2]};
            const math::vec3 c1{m[4], m[5], m[6]};
            const math::vec3 c2{m[8], m[9], m[10]};
            math::vec3 scale{math::length(c0), math::length(c1), math::length(c2)};
            if (math::dot(math::cross(c0, c1), c2) < 0.0f)
            {
                scale.x = -scale.x;
            }
            node.scale = scale;

            if (scale.x == 0.0f || scale.y == 0.0f || scale.z == 0.0f)
            {
                node.rotation = math::quat{};
                return;
            }
            const math::vec3 x = c0 / scale.x;
            const math::vec3 y = c1 / scale.y;
            const math::vec3 z = c2 / scale.z;
            // r[row][column] of the rotation matrix whose columns are x, y, z.
            const float r00 = x.x, r01 = y.x, r02 = z.x;
            const float r10 = x.y, r11 = y.y, r12 = z.y;
            const float r20 = x.z, r21 = y.z, r22 = z.z;

            math::quat q;
            const float trace = r00 + r11 + r22;
            if (trace > 0.0f)
            {
                const float s = std::sqrt(trace + 1.0f) * 2.0f;
                q = math::quat{0.25f * s, (r21 - r12) / s, (r02 - r20) / s, (r10 - r01) / s};
            }
            else if (r00 > r11 && r00 > r22)
            {
                const float s = std::sqrt(1.0f + r00 - r11 - r22) * 2.0f;
                q = math::quat{(r21 - r12) / s, 0.25f * s, (r01 + r10) / s, (r02 + r20) / s};
            }
            else if (r11 > r22)
            {
                const float s = std::sqrt(1.0f + r11 - r00 - r22) * 2.0f;
                q = math::quat{(r02 - r20) / s, (r01 + r10) / s, 0.25f * s, (r12 + r21) / s};
            }
            else
            {
                const float s = std::sqrt(1.0f + r22 - r00 - r11) * 2.0f;
                q = math::quat{(r10 - r01) / s, (r02 + r20) / s, (r12 + r21) / s, 0.25f * s};
            }
            node.rotation = math::normalize(q);
        }

        // The node tree, each node's primitives (numbered by
        // import_primitives) and which roots to instantiate.
        void import_nodes(import_context& ctx,
                          const std::vector<std::vector<std::size_t>>& primitives_by_mesh,
                          const std::vector<std::size_t>& strands_by_mesh)
        {
            gltf_document& document = ctx.document;
            document.nodes.resize(ctx.data.nodes_count);
            for (std::size_t k = 0; k < ctx.data.nodes_count; ++k)
            {
                const cgltf_node& source = ctx.data.nodes[k];
                gltf_node& node = document.nodes[k];
                node.name = source.name != nullptr ? source.name : "";
                node.parent = source.parent != nullptr ? cgltf_node_index(&ctx.data, source.parent) : gltf_npos;
                node.children.reserve(source.children_count);
                for (std::size_t c = 0; c < source.children_count; ++c)
                {
                    node.children.push_back(cgltf_node_index(&ctx.data, source.children[c]));
                }

                if (source.has_matrix)
                {
                    decompose_matrix(source.matrix, node);
                }
                else
                {
                    if (source.has_translation)
                    {
                        node.translation =
                            math::vec3{source.translation[0], source.translation[1], source.translation[2]};
                    }
                    if (source.has_rotation)
                    {
                        // glTF stores (x, y, z, w); the engine's quat is (w, x, y, z).
                        node.rotation =
                            math::quat{source.rotation[3], source.rotation[0], source.rotation[1], source.rotation[2]};
                    }
                    if (source.has_scale)
                    {
                        node.scale = math::vec3{source.scale[0], source.scale[1], source.scale[2]};
                    }
                }

                if (source.mesh != nullptr)
                {
                    node.primitives = primitives_by_mesh[cgltf_mesh_index(&ctx.data, source.mesh)];
                    node.strands = strands_by_mesh[cgltf_mesh_index(&ctx.data, source.mesh)];
                    // The node's own weights override its mesh's defaults.
                    if (source.weights_count > 0)
                    {
                        node.weights.assign(source.weights, source.weights + source.weights_count);
                    }
                    else if (source.mesh->weights_count > 0)
                    {
                        node.weights.assign(source.mesh->weights, source.mesh->weights + source.mesh->weights_count);
                    }
                }
                node.skin = source.skin != nullptr ? cgltf_skin_index(&ctx.data, source.skin) : gltf_npos;
            }

            // The default scene names the roots; without one fall back to the
            // first scene, then to every parentless node.
            const cgltf_scene* scene = ctx.data.scene;
            if (scene == nullptr && ctx.data.scenes_count > 0)
            {
                scene = &ctx.data.scenes[0];
            }
            if (scene != nullptr)
            {
                document.root_nodes.reserve(scene->nodes_count);
                for (std::size_t n = 0; n < scene->nodes_count; ++n)
                {
                    document.root_nodes.push_back(cgltf_node_index(&ctx.data, scene->nodes[n]));
                }
            }
            else
            {
                for (std::size_t k = 0; k < document.nodes.size(); ++k)
                {
                    if (document.nodes[k].parent == gltf_npos)
                    {
                        document.root_nodes.push_back(k);
                    }
                }
            }
        }

        // One palette per glTF skin, in the skin's joint order, with its
        // inverse bind matrices.
        void import_skins(import_context& ctx)
        {
            gltf_document& document = ctx.document;
            document.skins.resize(ctx.data.skins_count);
            for (std::size_t s = 0; s < ctx.data.skins_count; ++s)
            {
                const cgltf_skin& source = ctx.data.skins[s];
                gltf_skin& skin = document.skins[s];
                skin.name = source.name != nullptr ? source.name : "skin " + std::to_string(s);
                skin.joints.reserve(source.joints_count);
                for (std::size_t j = 0; j < source.joints_count; ++j)
                {
                    skin.joints.push_back(source.joints[j] != nullptr ? cgltf_node_index(&ctx.data, source.joints[j])
                                                                      : gltf_npos);
                }

                // Absent inverse bind matrices are identity, which is what
                // the spec defaults them to.
                std::vector<float> matrices;
                const std::string label = "skin '" + skin.name + "' of '" + core::os::path_to_utf8(document.path) + "'";
                if (source.inverse_bind_matrices != nullptr &&
                    unpack_floats(*source.inverse_bind_matrices, 16, matrices, "inverseBindMatrices", label))
                {
                    const std::size_t count = std::min(source.inverse_bind_matrices->count, source.joints_count);
                    skin.inverse_bind_matrices.resize(count);
                    for (std::size_t j = 0; j < count; ++j)
                    {
                        std::copy_n(&matrices[j * 16], 16, skin.inverse_bind_matrices[j].m);
                    }
                }
            }
        }

        math::interpolation to_interpolation(cgltf_interpolation_type type)
        {
            switch (type)
            {
            case cgltf_interpolation_type_step:
                return math::interpolation::step;
            case cgltf_interpolation_type_cubic_spline:
                return math::interpolation::cubic_spline;
            default:
                return math::interpolation::linear;
            }
        }

        // glTF stores a rotation as (x, y, z, w); the engine's quat is (w, x, y, z).
        math::quat read_rotation(const std::vector<float>& values, std::size_t index)
        {
            const math::vec4 v = read_vec4(values, index);
            return math::quat{v.w, v.x, v.y, v.z};
        }

        // The curve of one sampler: @p values holds one element per key, or
        // three (in-tangent, value, out-tangent) for a cubic spline.
        template<typename T, typename Read>
        math::curve<T> make_curve(const std::vector<float>& times,
                                  const std::vector<float>& values,
                                  math::interpolation mode,
                                  Read read)
        {
            math::curve<T> result;
            result.mode = mode;
            result.keys.resize(times.size());
            for (std::size_t k = 0; k < times.size(); ++k)
            {
                math::keyframe<T>& key = result.keys[k];
                key.time = times[k];
                if (mode == math::interpolation::cubic_spline)
                {
                    key.in_tangent = read(values, k * 3);
                    key.value = read(values, k * 3 + 1);
                    key.out_tangent = read(values, k * 3 + 2);
                }
                else
                {
                    key.value = read(values, k);
                }
            }
            return result;
        }

        // One curve per morph target from a weights channel's output, which
        // holds the @p targets weights of each key in turn (for a cubic
        // spline, each key's in-tangents, then its values, then its
        // out-tangents).
        std::vector<math::curve<float>> make_weight_curves(const std::vector<float>& times,
                                                           const std::vector<float>& values,
                                                           math::interpolation mode,
                                                           std::size_t targets)
        {
            std::vector<math::curve<float>> curves(targets);
            const bool cubic = mode == math::interpolation::cubic_spline;
            const std::size_t per_key = cubic ? targets * 3 : targets;
            for (std::size_t t = 0; t < targets; ++t)
            {
                math::curve<float>& curve = curves[t];
                curve.mode = mode;
                curve.keys.resize(times.size());
                for (std::size_t k = 0; k < times.size(); ++k)
                {
                    math::keyframe<float>& key = curve.keys[k];
                    key.time = times[k];
                    const std::size_t base = k * per_key;
                    if (cubic)
                    {
                        key.in_tangent = values[base + t];
                        key.value = values[base + targets + t];
                        key.out_tangent = values[base + 2 * targets + t];
                    }
                    else
                    {
                        key.value = values[base + t];
                    }
                }
            }
            return curves;
        }

        // One entry per glTF animation. Channels are grouped into one track
        // per node they drive.
        void import_animations(import_context& ctx)
        {
            gltf_document& document = ctx.document;
            document.animations.reserve(ctx.data.animations_count);
            for (std::size_t a = 0; a < ctx.data.animations_count; ++a)
            {
                const cgltf_animation& animation = ctx.data.animations[a];
                const std::string name = animation.name != nullptr ? animation.name : "animation " + std::to_string(a);
                const std::string label = "animation '" + name + "' of '" + core::os::path_to_utf8(document.path) + "'";

                std::vector<gltf_node_track> tracks;
                std::vector<std::size_t> track_of(document.nodes.size(), gltf_npos);
                for (std::size_t c = 0; c < animation.channels_count; ++c)
                {
                    const cgltf_animation_channel& channel = animation.channels[c];
                    if (channel.target_node == nullptr || channel.sampler == nullptr ||
                        channel.sampler->input == nullptr || channel.sampler->output == nullptr)
                    {
                        continue;
                    }
                    const bool is_weights = channel.target_path == cgltf_animation_path_type_weights;
                    const bool is_rotation = channel.target_path == cgltf_animation_path_type_rotation;
                    if (!is_rotation && !is_weights && channel.target_path != cgltf_animation_path_type_translation &&
                        channel.target_path != cgltf_animation_path_type_scale)
                    {
                        continue;
                    }

                    const cgltf_animation_sampler& sampler = *channel.sampler;
                    std::vector<float> times;
                    if (!unpack_floats(*sampler.input, 1, times, "animation input", label) || times.empty())
                    {
                        continue;
                    }
                    if (!std::is_sorted(times.begin(), times.end()))
                    {
                        LOG_WRN("gltf: %s has a channel whose key times are not ascending; skipped", label.c_str());
                        continue;
                    }
                    const math::interpolation mode = to_interpolation(sampler.interpolation);
                    const std::size_t per_key = mode == math::interpolation::cubic_spline ? 3 : 1;
                    std::vector<float> values;
                    if (is_weights)
                    {
                        // One scalar per morph target of the node's mesh per
                        // key (three per key for a cubic spline).
                        const cgltf_mesh* mesh = channel.target_node->mesh;
                        const std::size_t targets =
                            mesh != nullptr && mesh->primitives_count > 0 ? mesh->primitives[0].targets_count : 0;
                        if (targets == 0 || sampler.output->count != times.size() * per_key * targets ||
                            !unpack_floats(*sampler.output, 1, values, "animation output", label))
                        {
                            LOG_WRN("gltf: %s has a weights channel that does not match its node's morph targets; "
                                    "skipped",
                                    label.c_str());
                            continue;
                        }
                        const std::size_t node = cgltf_node_index(&ctx.data, channel.target_node);
                        if (track_of[node] == gltf_npos)
                        {
                            track_of[node] = tracks.size();
                            tracks.push_back(gltf_node_track{});
                            tracks.back().node = node;
                        }
                        tracks[track_of[node]].weights = make_weight_curves(times, values, mode, targets);
                        continue;
                    }
                    if (sampler.output->count != times.size() * per_key ||
                        !unpack_floats(*sampler.output, is_rotation ? 4 : 3, values, "animation output", label))
                    {
                        LOG_WRN("gltf: %s has a channel whose output does not match its %zu keys; skipped",
                                label.c_str(),
                                times.size());
                        continue;
                    }

                    const std::size_t target = cgltf_node_index(&ctx.data, channel.target_node);
                    if (track_of[target] == gltf_npos)
                    {
                        track_of[target] = tracks.size();
                        tracks.push_back(gltf_node_track{});
                        tracks.back().node = target;
                    }
                    gltf_node_track& track = tracks[track_of[target]];
                    if (channel.target_path == cgltf_animation_path_type_translation)
                    {
                        track.translation = make_curve<math::vec3>(times, values, mode, read_vec3);
                    }
                    else if (channel.target_path == cgltf_animation_path_type_scale)
                    {
                        track.scale = make_curve<math::vec3>(times, values, mode, read_vec3);
                    }
                    else
                    {
                        track.rotation = make_curve<math::quat>(times, values, mode, read_rotation);
                        if (mode != math::interpolation::cubic_spline)
                        {
                            // Quantised or hand-written keys drift off the
                            // unit sphere; slerp wants them on it.
                            for (math::keyframe<math::quat>& key : track.rotation.keys)
                            {
                                key.value = math::normalize(key.value);
                            }
                        }
                    }
                }
                document.animations.push_back(gltf_animation{name, std::move(tracks)});
            }
        }
    } // namespace

    gltf_document import_gltf(const std::filesystem::path& path, const gltf_import_options& options)
    {
        PROFILE_SCOPE("asset import gltf");
        // Generic separators: cgltf derives the buffers' directory from this
        // string, and the VFS reads the result whether it is mount-relative
        // or native.
        const std::string path_string = core::os::generic_path_to_utf8(path);

        cgltf_options parse_options{};
        parse_options.file.read = &vfs_file_read;
        parse_options.file.release = &vfs_file_release;
        cgltf_data* raw = nullptr;
        cgltf_result result = cgltf_parse_file(&parse_options, path_string.c_str(), &raw);
        if (result != cgltf_result_success)
        {
            LOG_ERR("gltf: could not parse '%s': %s", path_string.c_str(), result_name(result));
            throw std::runtime_error{"Could not parse glTF file (" + path_string + ")"};
        }
        const cgltf_data_ptr data{raw};

        // Pulls external .bin files (relative to the glTF), base64 buffer
        // URIs and the GLB binary chunk into memory.
        result = cgltf_load_buffers(&parse_options, data.get(), path_string.c_str());
        if (result != cgltf_result_success)
        {
            LOG_ERR("gltf: could not load the buffers of '%s': %s", path_string.c_str(), result_name(result));
            throw std::runtime_error{"Could not load glTF buffers (" + path_string + ")"};
        }

        // Accessor ranges, index bounds and the like: nothing below reads
        // buffer memory a validated file cannot vouch for.
        result = cgltf_validate(data.get());
        if (result != cgltf_result_success)
        {
            LOG_ERR("gltf: '%s' failed validation: %s", path_string.c_str(), result_name(result));
            throw std::runtime_error{"Invalid glTF file (" + path_string + ")"};
        }

        gltf_document document;
        document.path = path;
        document.identity = file_identity(path);
        import_context ctx{*data, path.parent_path(), core::os::path_to_utf8(path), options, document};

        std::vector<std::vector<std::size_t>> primitives_by_mesh;
        import_primitives(ctx, primitives_by_mesh);
        std::vector<std::size_t> strands_by_mesh;
        import_strands(ctx, primitives_by_mesh, strands_by_mesh);
        import_textures(ctx);
        import_materials(ctx);
        import_nodes(ctx, primitives_by_mesh, strands_by_mesh);
        import_skins(ctx);
        import_animations(ctx);
        return document;
    }
} // namespace assets
