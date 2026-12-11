// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/cooked_model.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include <assets/strands.hpp>
#include <assets/texture_sampler.hpp>
#include <core/log.hpp>
#include <core/math/aabb.hpp>
#include <core/math/curve.hpp>
#include <core/math/mat4.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

namespace assets
{
    namespace
    {
        constexpr std::array<char, 8> k_magic = {'A', 'E', 'M', 'O', 'D', 'E', 'L', '\0'};
        constexpr std::array<char, 8> k_pages_magic = {'A', 'E', 'P', 'A', 'G', 'E', 'S', '\0'};

        // What an image entry holds.
        enum class image_kind : uint8_t
        {
            none,
            file,
            embedded,
        };

        // Little-endian writes; every platform the engine targets is little-endian.
        struct writer
        {
            std::vector<std::byte> bytes;
            // The cluster pages whose payloads follow the document, in the
            // order their offsets were given, and the bytes they take.
            std::vector<const cluster_page*> pages;
            uint64_t page_bytes{0};

            void raw(const void* data, std::size_t size)
            {
                const std::size_t at = bytes.size();
                bytes.resize(at + size);
                if (size != 0)
                {
                    std::memcpy(bytes.data() + at, data, size);
                }
            }

            template<typename T>
            void put(const T& value)
            {
                static_assert(std::is_trivially_copyable_v<T>, "written as its bytes");
                raw(&value, sizeof(T));
            }

            void index(std::size_t value)
            {
                put<uint64_t>(value == gltf_npos ? UINT64_MAX : static_cast<uint64_t>(value));
            }

            void text(std::string_view value)
            {
                put<uint32_t>(static_cast<uint32_t>(value.size()));
                raw(value.data(), value.size());
            }

            void indices(const std::vector<std::size_t>& values)
            {
                put<uint32_t>(static_cast<uint32_t>(values.size()));
                for (const std::size_t value : values)
                {
                    index(value);
                }
            }

            template<typename T>
            void values(const std::vector<T>& list)
            {
                static_assert(std::is_trivially_copyable_v<T>, "written as its bytes");
                put<uint32_t>(static_cast<uint32_t>(list.size()));
                raw(list.data(), list.size() * sizeof(T));
            }

            template<typename T>
            void curve(const core::math::curve<T>& value)
            {
                put<uint8_t>(static_cast<uint8_t>(value.mode));
                put<uint32_t>(static_cast<uint32_t>(value.keys.size()));
                for (const core::math::keyframe<T>& key : value.keys)
                {
                    put(key.time);
                    put(key.value);
                    put(key.in_tangent);
                    put(key.out_tangent);
                    put<uint8_t>(static_cast<uint8_t>(key.ease));
                }
            }

            void channel(const quantized_channel& value)
            {
                put<uint8_t>(static_cast<uint8_t>(value.mode));
                put<uint8_t>(value.components);
                put<uint8_t>(value.quantized ? 1 : 0);
                put<uint32_t>(static_cast<uint32_t>(value.times.size()));
                raw(value.times.data(), value.times.size() * sizeof(float));
                const std::size_t count = value.times.size() * value.components;
                if (value.quantized)
                {
                    raw(value.minimum.data(), value.components * sizeof(float));
                    raw(value.extent.data(), value.components * sizeof(float));
                    if (value.values.size() != count)
                    {
                        throw std::runtime_error{"a compressed channel has the wrong number of values"};
                    }
                    raw(value.values.data(), count * sizeof(uint16_t));
                }
                else
                {
                    if (value.exact.size() != count)
                    {
                        throw std::runtime_error{"a compressed channel has the wrong number of values"};
                    }
                    raw(value.exact.data(), count * sizeof(float));
                }
            }
        };

        // How an animation's tracks are written.
        enum class animation_encoding : uint8_t
        {
            curves,
            compressed,
        };

        struct reader
        {
            std::string_view bytes;
            std::size_t at{0};

            void raw(void* out, std::size_t size)
            {
                if (size > bytes.size() - at)
                {
                    throw std::runtime_error{"the cooked model ends early"};
                }
                if (size != 0)
                {
                    std::memcpy(out, bytes.data() + at, size);
                }
                at += size;
            }

            template<typename T>
            T get()
            {
                static_assert(std::is_trivially_copyable_v<T>, "read as its bytes");
                T value{};
                raw(&value, sizeof(T));
                return value;
            }

            // A count of items of at least @p item_size bytes each, refused when
            // the rest of the bytes could not hold them.
            std::size_t count(std::size_t item_size)
            {
                const auto n = static_cast<std::size_t>(get<uint32_t>());
                if (item_size != 0 && n > (bytes.size() - at) / item_size)
                {
                    throw std::runtime_error{"the cooked model ends early"};
                }
                return n;
            }

            std::size_t index()
            {
                const auto value = get<uint64_t>();
                return value == UINT64_MAX ? gltf_npos : static_cast<std::size_t>(value);
            }

            std::string text()
            {
                std::string value(count(1), '\0');
                raw(value.data(), value.size());
                return value;
            }

            std::vector<std::size_t> indices()
            {
                std::vector<std::size_t> values(count(sizeof(uint64_t)));
                for (std::size_t& value : values)
                {
                    value = index();
                }
                return values;
            }

            template<typename T>
            std::vector<T> values()
            {
                std::vector<T> list(count(sizeof(T)));
                raw(list.data(), list.size() * sizeof(T));
                return list;
            }

            template<typename T>
            core::math::curve<T> curve()
            {
                core::math::curve<T> value;
                value.mode = static_cast<core::math::interpolation>(get<uint8_t>());
                value.keys.resize(count(sizeof(float) + 3 * sizeof(T) + 1));
                for (core::math::keyframe<T>& key : value.keys)
                {
                    key.time = get<float>();
                    key.value = get<T>();
                    key.in_tangent = get<T>();
                    key.out_tangent = get<T>();
                    key.ease = static_cast<core::math::easing>(get<uint8_t>());
                }
                return value;
            }

            // A compressed channel of @p components components per key (or
            // none, with no keys).
            quantized_channel channel(uint8_t components)
            {
                quantized_channel value;
                const auto mode = get<uint8_t>();
                if (mode > static_cast<uint8_t>(core::math::interpolation::linear))
                {
                    throw std::runtime_error{"a compressed channel has an unknown interpolation"};
                }
                value.mode = static_cast<core::math::interpolation>(mode);
                value.components = get<uint8_t>();
                value.quantized = get<uint8_t>() != 0;
                const std::size_t keys = count(sizeof(float));
                if (value.components != components && !(value.components == 0 && keys == 0))
                {
                    throw std::runtime_error{"a compressed channel has the wrong number of components"};
                }
                value.times.resize(keys);
                raw(value.times.data(), keys * sizeof(float));
                const std::size_t total = keys * value.components;
                if (value.quantized)
                {
                    raw(value.minimum.data(), value.components * sizeof(float));
                    raw(value.extent.data(), value.components * sizeof(float));
                    value.values.resize(total);
                    raw(value.values.data(), total * sizeof(uint16_t));
                }
                else
                {
                    value.exact.resize(total);
                    raw(value.exact.data(), total * sizeof(float));
                }
                return value;
            }
        };

        // The part of @p key after the document identity and its '#'.
        std::string key_suffix(const std::string& key, const std::string& identity)
        {
            if (key.size() > identity.size() + 1 && key.starts_with(identity) && key[identity.size()] == '#')
            {
                return key.substr(identity.size() + 1);
            }
            const std::size_t hash = key.rfind('#');
            return hash == std::string::npos ? key : key.substr(hash + 1);
        }

        // Which of a material's KHR_materials_* extensions follow it, one bit each.
        enum extension_bit : uint8_t
        {
            has_clearcoat = 1U << 0U,
            has_sheen = 1U << 1U,
            has_anisotropy = 1U << 2U,
            has_specular = 1U << 3U,
            has_transmission = 1U << 4U,
            has_volume = 1U << 5U,
            has_ior = 1U << 6U,
        };

        void write_extensions(writer& out, const gltf_material& material)
        {
            uint8_t present = 0;
            present |= material.clearcoat ? has_clearcoat : 0;
            present |= material.sheen ? has_sheen : 0;
            present |= material.anisotropy ? has_anisotropy : 0;
            present |= material.specular ? has_specular : 0;
            present |= material.transmission ? has_transmission : 0;
            present |= material.volume ? has_volume : 0;
            present |= material.ior ? has_ior : 0;
            out.put(present);
            if (const auto& layer = material.clearcoat)
            {
                out.put(layer->factor);
                out.index(layer->texture);
                out.put(layer->roughness_factor);
                out.index(layer->roughness_texture);
                out.index(layer->normal_texture);
                out.put(layer->normal_scale);
            }
            if (const auto& sheen = material.sheen)
            {
                out.put(sheen->color_factor);
                out.index(sheen->color_texture);
                out.put(sheen->roughness_factor);
                out.index(sheen->roughness_texture);
            }
            if (const auto& anisotropy = material.anisotropy)
            {
                out.put(anisotropy->strength);
                out.put(anisotropy->rotation);
                out.index(anisotropy->texture);
            }
            if (const auto& specular = material.specular)
            {
                out.put(specular->factor);
                out.index(specular->texture);
                out.put(specular->color_factor);
                out.index(specular->color_texture);
            }
            if (const auto& transmission = material.transmission)
            {
                out.put(transmission->factor);
                out.index(transmission->texture);
            }
            if (const auto& volume = material.volume)
            {
                out.put(volume->thickness_factor);
                out.index(volume->thickness_texture);
                out.put(volume->attenuation_distance);
                out.put(volume->attenuation_color);
            }
            if (material.ior)
            {
                out.put(*material.ior);
            }
        }

        void read_extensions(reader& in, gltf_material& material)
        {
            const auto present = in.get<uint8_t>();
            constexpr uint8_t known =
                has_clearcoat | has_sheen | has_anisotropy | has_specular | has_transmission | has_volume | has_ior;
            if ((present & static_cast<uint8_t>(~known)) != 0)
            {
                throw std::runtime_error{"a material names an extension this build does not know"};
            }
            if ((present & has_clearcoat) != 0)
            {
                gltf_clearcoat& layer = material.clearcoat.emplace();
                layer.factor = in.get<float>();
                layer.texture = in.index();
                layer.roughness_factor = in.get<float>();
                layer.roughness_texture = in.index();
                layer.normal_texture = in.index();
                layer.normal_scale = in.get<float>();
            }
            if ((present & has_sheen) != 0)
            {
                gltf_sheen& sheen = material.sheen.emplace();
                sheen.color_factor = in.get<core::math::vec3>();
                sheen.color_texture = in.index();
                sheen.roughness_factor = in.get<float>();
                sheen.roughness_texture = in.index();
            }
            if ((present & has_anisotropy) != 0)
            {
                gltf_anisotropy& anisotropy = material.anisotropy.emplace();
                anisotropy.strength = in.get<float>();
                anisotropy.rotation = in.get<float>();
                anisotropy.texture = in.index();
            }
            if ((present & has_specular) != 0)
            {
                gltf_specular& specular = material.specular.emplace();
                specular.factor = in.get<float>();
                specular.texture = in.index();
                specular.color_factor = in.get<core::math::vec3>();
                specular.color_texture = in.index();
            }
            if ((present & has_transmission) != 0)
            {
                gltf_transmission& transmission = material.transmission.emplace();
                transmission.factor = in.get<float>();
                transmission.texture = in.index();
            }
            if ((present & has_volume) != 0)
            {
                gltf_volume& volume = material.volume.emplace();
                volume.thickness_factor = in.get<float>();
                volume.thickness_texture = in.index();
                volume.attenuation_distance = in.get<float>();
                volume.attenuation_color = in.get<core::math::vec3>();
            }
            if ((present & has_ior) != 0)
            {
                material.ior = in.get<float>();
            }
        }

        // A texture's sampler: its two wrap modes and three filters, a byte
        // each.
        void write_sampler(writer& out, const texture_sampler& sampler)
        {
            out.put<uint8_t>(static_cast<uint8_t>(sampler.wrap_u));
            out.put<uint8_t>(static_cast<uint8_t>(sampler.wrap_v));
            out.put<uint8_t>(static_cast<uint8_t>(sampler.mag_filter));
            out.put<uint8_t>(static_cast<uint8_t>(sampler.min_filter));
            out.put<uint8_t>(static_cast<uint8_t>(sampler.mip_filter));
        }

        // The next byte of @p in as an enumerator of @p Enum, whose last
        // enumerator is @p last; refused when it names none.
        template<typename Enum>
        Enum read_enumerator(reader& in, Enum last)
        {
            const auto value = in.get<uint8_t>();
            if (value > static_cast<uint8_t>(last))
            {
                throw std::runtime_error{"a texture's sampler holds a value this build does not know"};
            }
            return static_cast<Enum>(value);
        }

        texture_sampler read_sampler(reader& in)
        {
            texture_sampler sampler;
            sampler.wrap_u = read_enumerator(in, texture_wrap::mirrored_repeat);
            sampler.wrap_v = read_enumerator(in, texture_wrap::mirrored_repeat);
            sampler.mag_filter = read_enumerator(in, texture_filter::linear);
            sampler.min_filter = read_enumerator(in, texture_filter::linear);
            sampler.mip_filter = read_enumerator(in, texture_mip_filter::linear);
            return sampler;
        }

        void write_material(writer& out, const gltf_material& material)
        {
            out.text(material.name);
            out.put(material.base_color_factor);
            out.put(material.metallic_factor);
            out.put(material.roughness_factor);
            out.put(material.emissive_factor);
            out.put(material.emissive_strength);
            out.put<uint8_t>(static_cast<uint8_t>(material.base_color_space));
            out.index(material.base_color_texture);
            out.index(material.metallic_roughness_texture);
            out.index(material.normal_texture);
            out.index(material.occlusion_texture);
            out.index(material.emissive_texture);
            out.put(material.occlusion_strength);
            out.put<uint8_t>(static_cast<uint8_t>(material.alpha_mode));
            out.put(material.alpha_cutoff);
            out.put<uint8_t>(material.double_sided ? 1 : 0);
            write_extensions(out, material);
        }

        gltf_material read_material(reader& in, uint32_t version)
        {
            gltf_material material;
            material.name = in.text();
            material.base_color_factor = in.get<core::math::vec4>();
            material.metallic_factor = in.get<float>();
            material.roughness_factor = in.get<float>();
            material.emissive_factor = in.get<core::math::vec3>();
            material.emissive_strength = in.get<float>();
            material.base_color_space = static_cast<color_space>(in.get<uint8_t>());
            material.base_color_texture = in.index();
            material.metallic_roughness_texture = in.index();
            material.normal_texture = in.index();
            material.occlusion_texture = in.index();
            material.emissive_texture = in.index();
            material.occlusion_strength = in.get<float>();
            material.alpha_mode = static_cast<gltf_alpha_mode>(in.get<uint8_t>());
            material.alpha_cutoff = in.get<float>();
            material.double_sided = in.get<uint8_t>() != 0;
            if (version >= 5)
            {
                read_extensions(in, material);
            }
            return material;
        }

        // A cluster's fields; from version 9 with its errors and spheres
        // (mesh_cluster's lod and parent fields).
        void write_cluster(writer& out, const mesh_cluster& cluster)
        {
            out.put(cluster.first_index);
            out.put(cluster.index_count);
            out.put(cluster.bounds.min);
            out.put(cluster.bounds.max);
            out.put(cluster.sphere_center);
            out.put(cluster.sphere_radius);
            out.put(cluster.cone_apex);
            out.put(cluster.cone_axis);
            out.put(cluster.cone_cutoff);
            out.put(cluster.lod_center);
            out.put(cluster.lod_radius);
            out.put(cluster.lod_error);
            out.put(cluster.parent_center);
            out.put(cluster.parent_radius);
            out.put(cluster.parent_error);
        }

        std::size_t cluster_bytes(uint32_t version)
        {
            return sizeof(uint32_t) * 2 + sizeof(float) * (version >= 9 ? 27 : 17);
        }

        mesh_cluster read_cluster(reader& in, uint32_t version)
        {
            mesh_cluster cluster;
            cluster.first_index = in.get<uint32_t>();
            cluster.index_count = in.get<uint32_t>();
            cluster.bounds.min = in.get<core::math::vec3>();
            cluster.bounds.max = in.get<core::math::vec3>();
            cluster.sphere_center = in.get<core::math::vec3>();
            cluster.sphere_radius = in.get<float>();
            cluster.cone_apex = in.get<core::math::vec3>();
            cluster.cone_axis = in.get<core::math::vec3>();
            cluster.cone_cutoff = in.get<float>();
            if (version >= 9)
            {
                cluster.lod_center = in.get<core::math::vec3>();
                cluster.lod_radius = in.get<float>();
                cluster.lod_error = in.get<float>();
                cluster.parent_center = in.get<core::math::vec3>();
                cluster.parent_radius = in.get<float>();
                cluster.parent_error = in.get<float>();
            }
            return cluster;
        }

        // A hierarchy's pages (version 11): its groups, members, the
        // per-cluster group, source and geometry, and each page's place in
        // the page section, whose payloads write_cooked_model appends.
        void write_paging(writer& out, const cluster_paging& paging)
        {
            out.put(static_cast<uint32_t>(paging.groups.size()));
            for (const cluster_group& group : paging.groups)
            {
                out.put(group.first_member);
                out.put(group.member_count);
                out.put(group.page);
                out.values(group.parents);
            }
            out.values(paging.members);
            out.values(paging.group);
            out.values(paging.source);
            out.values(paging.geometry);
            out.put(static_cast<uint32_t>(paging.pages.size()));
            for (const cluster_page& page : paging.pages)
            {
                out.put(page.first_group);
                out.put(page.group_count);
                out.put(page.vertex_count);
                out.put(page.geometry_words);
                out.values(page.dependencies);
                out.put(out.page_bytes);
                out.put(static_cast<uint32_t>(page.bytes.size()));
                out.pages.push_back(&page);
                out.page_bytes += page.bytes.size();
            }
        }

        void write_primitive(writer& out, const gltf_primitive& primitive, const std::string& identity)
        {
            out.text(key_suffix(primitive.key, identity));
            const mesh_data& geometry = primitive.geometry;
            out.values(geometry.vertex_bytes);
            out.values(geometry.indices);
            out.put(geometry.vertex_stride);
            out.put<uint8_t>(static_cast<uint8_t>(geometry.format));
            out.put<uint8_t>(geometry.bounds.has_value() ? 1 : 0);
            if (geometry.bounds.has_value())
            {
                out.put(geometry.bounds->min);
                out.put(geometry.bounds->max);
            }
            out.put<uint8_t>(primitive.skinned ? 1 : 0);
            out.index(primitive.material);
            out.put(static_cast<uint32_t>(geometry.lods.size()));
            for (const mesh_lod& lod : geometry.lods)
            {
                out.put(lod.first_index);
                out.put(lod.index_count);
                out.put(lod.error);
            }
            out.put(static_cast<uint32_t>(geometry.morph_targets.size()));
            for (const morph_target& target : geometry.morph_targets)
            {
                out.text(target.name);
                out.values(target.positions);
                out.values(target.normals);
                out.values(target.tangents);
            }
            out.values(geometry.lightmap_uvs);
            for (const std::vector<mesh_cluster>* clusters : {&geometry.clusters, &geometry.cluster_hierarchy})
            {
                out.put(static_cast<uint32_t>(clusters->size()));
                for (const mesh_cluster& cluster : *clusters)
                {
                    write_cluster(out, cluster);
                }
            }
            write_paging(out, geometry.cluster_pages);
            out.put<uint8_t>(geometry.distance_field.has_value() ? 1 : 0);
            if (const std::optional<mesh_distance_field>& field = geometry.distance_field)
            {
                out.put(field->origin);
                out.put(field->voxel_size);
                for (const uint32_t bricks : field->bricks)
                {
                    out.put(bricks);
                }
                out.put(field->band);
                out.values(field->brick_table);
                out.values(field->samples);
            }
            out.put(static_cast<uint32_t>(geometry.surface_cards.size()));
            for (const surface_card& card : geometry.surface_cards)
            {
                out.put(card.face);
                out.put(card.min);
                out.put(card.max);
                out.put(card.width);
                out.put(card.height);
                out.put(card.coverage);
            }
        }

        cluster_paging read_paging(reader& in, const mesh_data& geometry)
        {
            cluster_paging paging;
            paging.groups.resize(in.count(sizeof(uint32_t) * 4));
            for (cluster_group& group : paging.groups)
            {
                group.first_member = in.get<uint32_t>();
                group.member_count = in.get<uint32_t>();
                group.page = in.get<uint32_t>();
                group.parents = in.values<uint32_t>();
            }
            paging.members = in.values<uint32_t>();
            paging.group = in.values<uint32_t>();
            paging.source = in.values<uint32_t>();
            paging.geometry = in.values<uint32_t>();
            paging.pages.resize(in.count(sizeof(uint32_t) * 5 + sizeof(uint64_t) + sizeof(uint32_t)));
            for (cluster_page& page : paging.pages)
            {
                page.first_group = in.get<uint32_t>();
                page.group_count = in.get<uint32_t>();
                page.vertex_count = in.get<uint32_t>();
                page.geometry_words = in.get<uint32_t>();
                page.dependencies = in.values<uint32_t>();
                page.offset = in.get<uint64_t>();
                page.size = in.get<uint32_t>();
            }
            if (paging.pages.empty())
            {
                return paging;
            }
            const std::size_t clusters = geometry.cluster_hierarchy.size();
            const bool fits = paging.group.size() == clusters && paging.source.size() == clusters &&
                              paging.geometry.size() == clusters && paging.members.size() == clusters;
            if (!fits)
            {
                throw std::runtime_error{"the cluster pages do not match the cluster hierarchy"};
            }
            for (std::size_t g = 0; g < paging.groups.size(); ++g)
            {
                const cluster_group& group = paging.groups[g];
                bool parents_fit = true;
                for (const uint32_t parent : group.parents)
                {
                    parents_fit = parents_fit && parent < paging.groups.size();
                }
                if (static_cast<std::size_t>(group.first_member) + group.member_count > clusters ||
                    group.page >= paging.pages.size() || !parents_fit)
                {
                    throw std::runtime_error{"a cluster group lies past the cluster pages"};
                }
            }
            for (std::size_t c = 0; c < clusters; ++c)
            {
                if (paging.members[c] >= clusters || paging.group[c] >= paging.groups.size() ||
                    (paging.source[c] != no_cluster_group && paging.source[c] >= paging.groups.size()))
                {
                    throw std::runtime_error{"a cluster lies past the cluster pages"};
                }
            }
            for (std::size_t p = 0; p < paging.pages.size(); ++p)
            {
                const cluster_page& page = paging.pages[p];
                bool dependencies_fit = true;
                for (const uint32_t dependency : page.dependencies)
                {
                    dependencies_fit = dependencies_fit && dependency < p;
                }
                const uint64_t needed = static_cast<uint64_t>(page.geometry_words) * sizeof(uint32_t) +
                                        static_cast<uint64_t>(page.vertex_count) * geometry.vertex_stride;
                if (static_cast<std::size_t>(page.first_group) + page.group_count > paging.groups.size() ||
                    !dependencies_fit || needed != page.size)
                {
                    throw std::runtime_error{"a cluster page does not fit its groups"};
                }
            }
            return paging;
        }

        gltf_primitive read_primitive(reader& in, const std::string& identity, uint32_t version)
        {
            gltf_primitive primitive;
            primitive.key = identity + "#" + in.text();
            mesh_data& geometry = primitive.geometry;
            geometry.vertex_bytes = in.values<std::byte>();
            geometry.indices = in.values<uint32_t>();
            geometry.vertex_stride = in.get<uint32_t>();
            geometry.format = static_cast<vertex_format>(in.get<uint8_t>());
            if (in.get<uint8_t>() != 0)
            {
                const auto min = in.get<core::math::vec3>();
                const auto max = in.get<core::math::vec3>();
                geometry.bounds = core::math::aabb{min, max};
            }
            primitive.skinned = in.get<uint8_t>() != 0;
            primitive.material = in.index();
            if (version >= 2)
            {
                geometry.lods.resize(in.count(sizeof(uint32_t) * 2 + sizeof(float)));
                for (mesh_lod& lod : geometry.lods)
                {
                    lod.first_index = in.get<uint32_t>();
                    lod.index_count = in.get<uint32_t>();
                    lod.error = in.get<float>();
                    if (static_cast<std::size_t>(lod.first_index) + lod.index_count > geometry.indices.size())
                    {
                        throw std::runtime_error{"a level of detail lies past the primitive's indices"};
                    }
                }
            }
            if (version >= 3)
            {
                const std::size_t vertex_count =
                    geometry.vertex_stride != 0 ? geometry.vertex_bytes.size() / geometry.vertex_stride : 0;
                geometry.morph_targets.resize(in.count(sizeof(uint32_t) * 4));
                for (morph_target& target : geometry.morph_targets)
                {
                    target.name = in.text();
                    target.positions = in.values<core::math::vec3>();
                    target.normals = in.values<core::math::vec3>();
                    target.tangents = in.values<core::math::vec3>();
                    for (const std::vector<core::math::vec3>* channel :
                         {&target.positions, &target.normals, &target.tangents})
                    {
                        if (!channel->empty() && channel->size() != vertex_count)
                        {
                            throw std::runtime_error{"a morph target does not match the primitive's vertices"};
                        }
                    }
                }
            }
            if (version >= 4)
            {
                geometry.lightmap_uvs = in.values<core::math::vec2>();
                const std::size_t vertex_count =
                    geometry.vertex_stride != 0 ? geometry.vertex_bytes.size() / geometry.vertex_stride : 0;
                if (!geometry.lightmap_uvs.empty() && geometry.lightmap_uvs.size() != vertex_count)
                {
                    throw std::runtime_error{"the lightmap UVs do not match the primitive's vertices"};
                }
            }
            if (version >= 7)
            {
                const std::size_t full_level =
                    geometry.lods.empty() ? geometry.indices.size() : geometry.lods.front().index_count;
                geometry.clusters.resize(in.count(cluster_bytes(version)));
                for (mesh_cluster& cluster : geometry.clusters)
                {
                    cluster = read_cluster(in, version);
                    if (static_cast<std::size_t>(cluster.first_index) + cluster.index_count > full_level)
                    {
                        throw std::runtime_error{"a cluster lies past the primitive's full level"};
                    }
                }
            }
            if (version >= 9)
            {
                geometry.cluster_hierarchy.resize(in.count(cluster_bytes(version)));
                for (mesh_cluster& cluster : geometry.cluster_hierarchy)
                {
                    cluster = read_cluster(in, version);
                    if (static_cast<std::size_t>(cluster.first_index) + cluster.index_count > geometry.indices.size())
                    {
                        throw std::runtime_error{"a cluster of the hierarchy lies past the primitive's indices"};
                    }
                }
            }
            if (version >= 11)
            {
                geometry.cluster_pages = read_paging(in, geometry);
            }
            if (version >= 12 && in.get<uint8_t>() != 0)
            {
                mesh_distance_field field;
                field.origin = in.get<core::math::vec3>();
                field.voxel_size = in.get<float>();
                for (uint32_t& bricks : field.bricks)
                {
                    bricks = in.get<uint32_t>();
                }
                field.band = in.get<float>();
                field.brick_table = in.values<uint32_t>();
                field.samples = in.values<uint8_t>();
                const uint64_t bricks = static_cast<uint64_t>(field.bricks[0]) * field.bricks[1] * field.bricks[2];
                if (bricks != field.brick_table.size() || field.samples.size() % distance_field_brick_size != 0)
                {
                    throw std::runtime_error{"the distance field's bricks do not match its grid"};
                }
                for (const uint32_t entry : field.brick_table)
                {
                    if ((entry & distance_field_uniform_brick) == 0 && entry >= field.kept_bricks())
                    {
                        throw std::runtime_error{"a distance field brick lies past its samples"};
                    }
                }
                geometry.distance_field = std::move(field);
            }
            if (version >= 13)
            {
                geometry.surface_cards.resize(
                    in.count(sizeof(uint32_t) * 3 + sizeof(core::math::vec3) * 2 + sizeof(float)));
                for (surface_card& card : geometry.surface_cards)
                {
                    card.face = in.get<uint32_t>();
                    card.min = in.get<core::math::vec3>();
                    card.max = in.get<core::math::vec3>();
                    card.width = in.get<uint32_t>();
                    card.height = in.get<uint32_t>();
                    card.coverage = in.get<float>();
                    if (card.face >= surface_card_faces || card.width == 0 || card.height == 0)
                    {
                        throw std::runtime_error{"a surface card names no face or has no texels"};
                    }
                }
            }
            return primitive;
        }
    } // namespace

    std::vector<std::byte> write_cooked_model(const gltf_document& document,
                                              const std::filesystem::path& content_root,
                                              std::string_view path_prefix,
                                              std::span<const std::optional<compressed_animation>> compressed)
    {
        static_assert(
            std::is_trivially_copyable_v<core::math::vec3> && std::is_trivially_copyable_v<core::math::vec4> &&
                std::is_trivially_copyable_v<core::math::quat> && std::is_trivially_copyable_v<core::math::mat4>,
            "the math types are written as their bytes");
        writer out;
        out.raw(k_magic.data(), k_magic.size());
        out.put<uint32_t>(cooked_model_version);

        out.put<uint32_t>(static_cast<uint32_t>(document.nodes.size()));
        for (const gltf_node& node : document.nodes)
        {
            out.text(node.name);
            out.index(node.parent);
            out.indices(node.children);
            out.put(node.translation);
            out.put(node.rotation);
            out.put(node.scale);
            out.indices(node.primitives);
            out.index(node.skin);
            out.values(node.weights);
        }
        out.indices(document.root_nodes);

        out.put<uint32_t>(static_cast<uint32_t>(document.primitives.size()));
        for (const gltf_primitive& primitive : document.primitives)
        {
            write_primitive(out, primitive, document.identity);
        }

        out.put<uint32_t>(static_cast<uint32_t>(document.materials.size()));
        for (const gltf_material& material : document.materials)
        {
            write_material(out, material);
        }

        out.put<uint32_t>(static_cast<uint32_t>(document.textures.size()));
        for (const gltf_texture& texture : document.textures)
        {
            out.index(texture.image);
            out.put<uint8_t>(static_cast<uint8_t>(texture.space));
            write_sampler(out, texture.sampler);
        }

        out.put<uint32_t>(static_cast<uint32_t>(document.images.size()));
        for (const gltf_image& source : document.images)
        {
            if (!source.file.empty())
            {
                out.put(image_kind::file);
                const std::filesystem::path relative =
                    source.file.lexically_normal().lexically_relative(content_root.lexically_normal());
                const bool inside = !relative.empty() && *relative.begin() != "..";
                if (inside && !path_prefix.empty())
                {
                    out.text(std::string{path_prefix} + ":/" + core::os::generic_path_to_utf8(relative));
                }
                else
                {
                    out.text(core::os::generic_path_to_utf8(inside ? relative : source.file));
                }
            }
            else if (source.pixels.has_value() && source.pixels->get_pixels() != nullptr)
            {
                out.put(image_kind::embedded);
                out.text(key_suffix(source.key, document.identity));
                const image& pixels = *source.pixels;
                out.put(pixels.get_width());
                out.put(pixels.get_height());
                out.raw(pixels.get_pixels(), static_cast<std::size_t>(pixels.get_width()) * pixels.get_height() * 4u);
            }
            else
            {
                out.put(image_kind::none);
                out.text(key_suffix(source.key, document.identity));
            }
        }

        out.put<uint32_t>(static_cast<uint32_t>(document.skins.size()));
        for (const gltf_skin& skin : document.skins)
        {
            out.text(skin.name);
            out.indices(skin.joints);
            out.values(skin.inverse_bind_matrices);
        }

        out.put<uint32_t>(static_cast<uint32_t>(document.animations.size()));
        for (std::size_t a = 0; a < document.animations.size(); ++a)
        {
            const gltf_animation& animation = document.animations[a];
            out.text(animation.name);
            const compressed_animation* packed =
                a < compressed.size() && compressed[a].has_value() ? &*compressed[a] : nullptr;
            if (packed != nullptr)
            {
                out.put(animation_encoding::compressed);
                out.put<uint32_t>(static_cast<uint32_t>(packed->tracks.size()));
                for (const compressed_track& track : packed->tracks)
                {
                    out.index(track.node);
                    out.channel(track.translation);
                    out.channel(track.rotation);
                    out.channel(track.scale);
                    out.put<uint32_t>(static_cast<uint32_t>(track.weights.size()));
                    for (const core::math::curve<float>& weights : track.weights)
                    {
                        out.curve(weights);
                    }
                }
            }
            else
            {
                out.put(animation_encoding::curves);
                out.put<uint32_t>(static_cast<uint32_t>(animation.tracks.size()));
                for (const gltf_node_track& track : animation.tracks)
                {
                    out.index(track.node);
                    out.curve(track.translation);
                    out.curve(track.rotation);
                    out.curve(track.scale);
                    out.put<uint32_t>(static_cast<uint32_t>(track.weights.size()));
                    for (const core::math::curve<float>& weights : track.weights)
                    {
                        out.curve(weights);
                    }
                }
            }
            out.put<uint32_t>(static_cast<uint32_t>(animation.events.size()));
            for (const gltf_animation_event& event : animation.events)
            {
                out.put(event.time);
                out.text(event.name);
                out.text(event.data);
            }
        }

        // The humanoid rig: each bone the document maps, with its node.
        uint32_t mapped = 0;
        for (const std::size_t node : document.humanoid.joints)
        {
            mapped += node != humanoid_map::npos ? 1u : 0u;
        }
        out.put<uint32_t>(mapped);
        for (std::size_t bone = 0; bone < humanoid_bone_count; ++bone)
        {
            if (document.humanoid.joints[bone] != humanoid_map::npos)
            {
                out.put<uint8_t>(static_cast<uint8_t>(bone));
                out.index(document.humanoid.joints[bone]);
            }
        }

        // The face rig: whether there is one, each shape's target name and
        // the jaw's and eyes' joints.
        out.put<uint8_t>(document.face.present ? 1 : 0);
        if (document.face.present)
        {
            for (const std::string& target : document.face.targets)
            {
                out.text(target);
            }
            for (const face_joint* joint : {&document.face.jaw, &document.face.left_eye, &document.face.right_eye})
            {
                out.text(joint->joint);
                out.put(joint->pitch_axis);
                out.put(joint->yaw_axis);
                out.put(joint->angle);
            }
        }
        // The strands: each mesh's key, scalp, points, radii, offsets and roots,
        // then each node's strands.
        out.put<uint32_t>(static_cast<uint32_t>(document.strands.size()));
        for (const gltf_strands& strands : document.strands)
        {
            out.text(key_suffix(strands.key, document.identity));
            out.index(strands.scalp);
            out.values(strands.strands.points);
            out.values(strands.strands.radii);
            out.values(strands.strands.offsets);
            out.values(strands.strands.roots);
        }
        for (const gltf_node& node : document.nodes)
        {
            out.index(node.strands);
        }
        if (!out.pages.empty())
        {
            // The page section: every page's payload, back to back, then
            // where the section starts and the magic that marks it.
            const auto section = static_cast<uint64_t>(out.bytes.size());
            for (const cluster_page* page : out.pages)
            {
                out.raw(page->bytes.data(), page->bytes.size());
            }
            out.put(section);
            out.raw(k_pages_magic.data(), k_pages_magic.size());
        }
        return std::move(out.bytes);
    }

    std::optional<uint64_t> cooked_model_page_section(std::span<const std::byte> trailer) noexcept
    {
        if (trailer.size() < cooked_model_trailer_size)
        {
            return std::nullopt;
        }
        const std::span<const std::byte> tail = trailer.last(cooked_model_trailer_size);
        if (std::memcmp(tail.data() + sizeof(uint64_t), k_pages_magic.data(), k_pages_magic.size()) != 0)
        {
            return std::nullopt;
        }
        uint64_t section = 0;
        std::memcpy(&section, tail.data(), sizeof(section));
        return section;
    }

    gltf_document read_cooked_model(std::string_view bytes,
                                    const std::filesystem::path& source,
                                    const cooked_image_loader& load_image)
    {
        const std::string label = core::os::path_to_utf8(source);
        try
        {
            // A model with cluster pages ends in its page section, which the
            // document does not read: a renderer streams it.
            if (const std::optional<uint64_t> section = cooked_model_page_section(
                    std::span{reinterpret_cast<const std::byte*>(bytes.data()), bytes.size()}))
            {
                if (*section > bytes.size() - cooked_model_trailer_size)
                {
                    throw std::runtime_error{"its page section lies past its end"};
                }
                bytes = bytes.substr(0, static_cast<std::size_t>(*section));
            }
            reader in{bytes};
            std::array<char, 8> magic{};
            in.raw(magic.data(), magic.size());
            if (magic != k_magic)
            {
                throw std::runtime_error{"it is not a cooked model"};
            }
            const auto version = in.get<uint32_t>();
            if (version < 1 || version > cooked_model_version)
            {
                throw std::runtime_error{"it is cooked model version " + std::to_string(version) +
                                         ", this build reads " + std::to_string(cooked_model_version)};
            }

            gltf_document document;
            document.path = source;
            document.identity = "gltf:" + core::default_vfs().canonical_key(source);

            document.nodes.resize(in.count(1));
            for (gltf_node& node : document.nodes)
            {
                node.name = in.text();
                node.parent = in.index();
                node.children = in.indices();
                node.translation = in.get<core::math::vec3>();
                node.rotation = in.get<core::math::quat>();
                node.scale = in.get<core::math::vec3>();
                node.primitives = in.indices();
                node.skin = in.index();
                if (version >= 3)
                {
                    node.weights = in.values<float>();
                }
            }
            document.root_nodes = in.indices();

            document.primitives.resize(in.count(1));
            for (gltf_primitive& primitive : document.primitives)
            {
                primitive = read_primitive(in, document.identity, version);
            }

            document.materials.resize(in.count(1));
            for (gltf_material& material : document.materials)
            {
                material = read_material(in, version);
            }

            document.textures.resize(in.count(1));
            for (gltf_texture& texture : document.textures)
            {
                texture.image = in.index();
                texture.space = static_cast<color_space>(in.get<uint8_t>());
                if (version >= 6)
                {
                    texture.sampler = read_sampler(in);
                }
            }

            document.images.resize(in.count(1));
            for (gltf_image& target : document.images)
            {
                const auto kind = in.get<image_kind>();
                if (kind == image_kind::file)
                {
                    const std::string path = in.text();
                    target.file = core::os::utf8_path(path);
                    target.pixels = load_image ? load_image(path) : std::nullopt;
                    if (!target.pixels.has_value())
                    {
                        LOG_WRN("cooked model %s: image %s could not be decoded", label.c_str(), path.c_str());
                    }
                }
                else if (kind == image_kind::embedded)
                {
                    target.key = document.identity + "#" + in.text();
                    const auto width = in.get<uint32_t>();
                    const auto height = in.get<uint32_t>();
                    const std::size_t texels = static_cast<std::size_t>(width) * height;
                    if (texels > (bytes.size() - in.at) / 4u)
                    {
                        throw std::runtime_error{"the cooked model ends early"};
                    }
                    auto data = std::make_unique<color[]>(texels);
                    in.raw(data.get(), texels * 4u);
                    target.pixels = image{width, height, data.release()};
                }
                else if (kind == image_kind::none)
                {
                    target.key = document.identity + "#" + in.text();
                }
                else
                {
                    throw std::runtime_error{"an image entry has an unknown kind"};
                }
            }

            document.skins.resize(in.count(1));
            for (gltf_skin& skin : document.skins)
            {
                skin.name = in.text();
                skin.joints = in.indices();
                skin.inverse_bind_matrices = in.values<core::math::mat4>();
            }

            document.animations.resize(in.count(1));
            for (gltf_animation& animation : document.animations)
            {
                animation.name = in.text();
                const auto encoding = version >= 8 ? in.get<animation_encoding>() : animation_encoding::curves;
                if (encoding != animation_encoding::curves && encoding != animation_encoding::compressed)
                {
                    throw std::runtime_error{"an animation has an unknown encoding"};
                }
                animation.tracks.resize(in.count(1));
                for (gltf_node_track& track : animation.tracks)
                {
                    track.node = in.index();
                    if (encoding == animation_encoding::compressed)
                    {
                        track.translation = decode_vec3(in.channel(3));
                        track.rotation = decode_quat(in.channel(4));
                        track.scale = decode_vec3(in.channel(3));
                    }
                    else
                    {
                        track.translation = in.curve<core::math::vec3>();
                        track.rotation = in.curve<core::math::quat>();
                        track.scale = in.curve<core::math::vec3>();
                    }
                    if (version >= 3)
                    {
                        track.weights.resize(in.count(sizeof(uint8_t) + sizeof(uint32_t)));
                        for (core::math::curve<float>& weights : track.weights)
                        {
                            weights = in.curve<float>();
                        }
                    }
                }
                if (version >= 8)
                {
                    animation.events.resize(in.count(sizeof(float) + 2 * sizeof(uint32_t)));
                    for (gltf_animation_event& event : animation.events)
                    {
                        event.time = in.get<float>();
                        event.name = in.text();
                        event.data = in.text();
                    }
                }
            }
            if (version >= 10)
            {
                const std::size_t mapped = in.count(sizeof(uint8_t) + sizeof(uint64_t));
                for (std::size_t m = 0; m < mapped; ++m)
                {
                    const auto bone = in.get<uint8_t>();
                    const std::size_t node = in.index();
                    if (bone >= humanoid_bone_count || node >= document.nodes.size())
                    {
                        throw std::runtime_error{"its humanoid rig names a bone or a node it does not have"};
                    }
                    document.humanoid.joints[bone] = node;
                }
            }
            if (version >= 14 && in.get<uint8_t>() != 0)
            {
                document.face.present = true;
                for (std::string& target : document.face.targets)
                {
                    target = in.text();
                }
                for (face_joint* joint : {&document.face.jaw, &document.face.left_eye, &document.face.right_eye})
                {
                    joint->joint = in.text();
                    joint->pitch_axis = in.get<core::math::vec3>();
                    joint->yaw_axis = in.get<core::math::vec3>();
                    joint->angle = in.get<float>();
                }
            }
            if (version >= 15)
            {
                document.strands.resize(in.count(1));
                for (gltf_strands& strands : document.strands)
                {
                    strands.key = document.identity + "#" + in.text();
                    strands.scalp = in.index();
                    strands.strands.points = in.values<core::math::vec3>();
                    strands.strands.radii = in.values<float>();
                    strands.strands.offsets = in.values<uint32_t>();
                    strands.strands.roots = in.values<strand_root>();
                    std::string error;
                    if (!validate_strands(strands.strands, error))
                    {
                        throw std::runtime_error{"its strands are not whole: " + error};
                    }
                    if (strands.scalp != gltf_npos && strands.scalp >= document.primitives.size())
                    {
                        throw std::runtime_error{"its strands name a scalp it does not have"};
                    }
                }
                for (gltf_node& node : document.nodes)
                {
                    node.strands = in.index();
                    if (node.strands != gltf_npos && node.strands >= document.strands.size())
                    {
                        throw std::runtime_error{"a node names strands it does not have"};
                    }
                }
            }
            if (in.at != bytes.size())
            {
                throw std::runtime_error{"it has bytes after its end"};
            }
            return document;
        }
        catch (const std::runtime_error& error)
        {
            LOG_ERR("cooked model %s: %s", label.c_str(), error.what());
            throw std::runtime_error{"could not read the cooked model " + label + ": " + error.what()};
        }
    }
} // namespace assets
