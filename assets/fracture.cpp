// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/fracture.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <utility>

#include <nlohmann/json.hpp>

#include <assets/mesh_generators.hpp>
#include <assets/tangent.hpp>
#include <core/log.hpp>

namespace assets
{
    namespace
    {
        using json = nlohmann::json;

        bool fail(std::string* error, std::string message)
        {
            if (error != nullptr)
            {
                *error = std::move(message);
            }
            return false;
        }

        // The fracture works in doubles, so the cuts of a few hundred
        // sites stay watertight; the pieces are stored in floats.
        struct dvec3
        {
            double x{0.0};
            double y{0.0};
            double z{0.0};
        };

        dvec3 operator+(const dvec3& a, const dvec3& b)
        {
            return {a.x + b.x, a.y + b.y, a.z + b.z};
        }

        dvec3 operator-(const dvec3& a, const dvec3& b)
        {
            return {a.x - b.x, a.y - b.y, a.z - b.z};
        }

        dvec3 operator*(const dvec3& a, double s)
        {
            return {a.x * s, a.y * s, a.z * s};
        }

        double dot(const dvec3& a, const dvec3& b)
        {
            return a.x * b.x + a.y * b.y + a.z * b.z;
        }

        dvec3 cross(const dvec3& a, const dvec3& b)
        {
            return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
        }

        double length(const dvec3& a)
        {
            return std::sqrt(dot(a, a));
        }

        dvec3 widen(const core::math::vec3& v)
        {
            return {v.x, v.y, v.z};
        }

        core::math::vec3 narrow(const dvec3& v)
        {
            return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
        }

        // A plane: the points p with dot(normal, p) == distance; the kept
        // side is where dot(normal, p) <= distance, so the normal points out.
        struct plane
        {
            dvec3 normal;
            double distance{0.0};
        };

        struct face
        {
            // Corners counter-clockwise seen from outside.
            std::vector<dvec3> points;
            dvec3 normal;
            bool inside{false};
        };

        struct polyhedron
        {
            std::vector<face> faces;
        };

        // SplitMix64: a scatter every platform draws the same, unlike the
        // standard library's distributions.
        struct random_stream
        {
            std::uint64_t state;

            std::uint64_t next()
            {
                state += 0x9e3779b97f4a7c15ull;
                std::uint64_t z = state;
                z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
                z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
                return z ^ (z >> 31);
            }

            // Uniform in [0, 1), from the top 53 bits.
            double unit()
            {
                return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0);
            }
        };

        polyhedron make_box(const dvec3& low, const dvec3& high)
        {
            const auto corner = [&](int i) -> dvec3
            { return {(i & 1) != 0 ? high.x : low.x, (i & 2) != 0 ? high.y : low.y, (i & 4) != 0 ? high.z : low.z}; };
            // Each face's corners counter-clockwise seen from outside.
            constexpr std::array<std::array<int, 4>, 6> k_faces = {{
                {0, 4, 6, 2}, // -X
                {1, 3, 7, 5}, // +X
                {0, 1, 5, 4}, // -Y
                {2, 6, 7, 3}, // +Y
                {0, 2, 3, 1}, // -Z
                {4, 5, 7, 6}, // +Z
            }};
            constexpr std::array<dvec3, 6> k_normals = {{
                {-1.0, 0.0, 0.0},
                {1.0, 0.0, 0.0},
                {0.0, -1.0, 0.0},
                {0.0, 1.0, 0.0},
                {0.0, 0.0, -1.0},
                {0.0, 0.0, 1.0},
            }};
            polyhedron box;
            for (std::size_t index = 0; index < k_faces.size(); ++index)
            {
                face side;
                for (const int i : k_faces[index])
                {
                    side.points.push_back(corner(i));
                }
                side.normal = k_normals[index];
                box.faces.push_back(std::move(side));
            }
            return box;
        }

        // Cuts away what lies above @p cut, closing the hole with a face on
        // it marked @p inside. @p epsilon is the distance within which a
        // corner counts as on the plane.
        void clip(polyhedron& shape, const plane& cut, bool inside, double epsilon)
        {
            bool above = false;
            for (const face& side : shape.faces)
            {
                for (const dvec3& point : side.points)
                {
                    if (dot(cut.normal, point) - cut.distance > epsilon)
                    {
                        above = true;
                        break;
                    }
                }
                if (above)
                {
                    break;
                }
            }
            if (!above)
            {
                return;
            }

            std::vector<dvec3> on_plane;
            std::vector<face> kept;
            kept.reserve(shape.faces.size() + 1);
            for (face& side : shape.faces)
            {
                std::vector<dvec3> out;
                const std::size_t count = side.points.size();
                for (std::size_t i = 0; i < count; ++i)
                {
                    const dvec3& a = side.points[i];
                    const dvec3& b = side.points[(i + 1) % count];
                    const double da = dot(cut.normal, a) - cut.distance;
                    const double db = dot(cut.normal, b) - cut.distance;
                    const bool a_in = da <= epsilon;
                    const bool b_in = db <= epsilon;
                    if (a_in)
                    {
                        out.push_back(a);
                        if (std::abs(da) <= epsilon)
                        {
                            on_plane.push_back(a);
                        }
                    }
                    if (a_in != b_in && std::abs(da) > epsilon && std::abs(db) > epsilon)
                    {
                        const double t = da / (da - db);
                        const dvec3 crossing = a + (b - a) * t;
                        out.push_back(crossing);
                        on_plane.push_back(crossing);
                    }
                }
                if (out.size() >= 3)
                {
                    side.points = std::move(out);
                    kept.push_back(std::move(side));
                }
            }

            // The cap: the corners on the plane, each once, in order about
            // the plane's normal.
            std::vector<dvec3> unique;
            for (const dvec3& point : on_plane)
            {
                const bool seen = std::any_of(
                    unique.begin(), unique.end(), [&](const dvec3& other) { return length(other - point) <= epsilon; });
                if (!seen)
                {
                    unique.push_back(point);
                }
            }
            if (unique.size() >= 3)
            {
                dvec3 middle;
                for (const dvec3& point : unique)
                {
                    middle = middle + point;
                }
                middle = middle * (1.0 / static_cast<double>(unique.size()));
                dvec3 axis_u = unique[0] - middle;
                axis_u = axis_u * (1.0 / std::max(length(axis_u), 1.0e-300));
                const dvec3 axis_v = cross(cut.normal, axis_u);
                std::vector<std::pair<double, std::size_t>> order;
                order.reserve(unique.size());
                for (std::size_t i = 0; i < unique.size(); ++i)
                {
                    const dvec3 offset = unique[i] - middle;
                    order.emplace_back(std::atan2(dot(offset, axis_v), dot(offset, axis_u)), i);
                }
                std::sort(order.begin(), order.end());
                face cap;
                cap.normal = cut.normal;
                cap.inside = inside;
                for (const auto& entry : order)
                {
                    cap.points.push_back(unique[entry.second]);
                }
                kept.push_back(std::move(cap));
            }
            shape.faces = std::move(kept);
        }

        bool contains(const std::vector<plane>& planes, const dvec3& point, double margin)
        {
            return std::all_of(planes.begin(),
                               planes.end(),
                               [&](const plane& p) { return dot(p.normal, point) - p.distance < -margin; });
        }

        // The volume and centre of mass of @p shape, from the tetrahedra its
        // faces' fans make with a point inside it.
        std::pair<double, dvec3> mass_properties(const polyhedron& shape)
        {
            dvec3 inner;
            std::size_t corners = 0;
            for (const face& side : shape.faces)
            {
                for (const dvec3& point : side.points)
                {
                    inner = inner + point;
                    ++corners;
                }
            }
            if (corners == 0)
            {
                return {0.0, {}};
            }
            inner = inner * (1.0 / static_cast<double>(corners));
            double volume = 0.0;
            dvec3 moment;
            for (const face& side : shape.faces)
            {
                for (std::size_t i = 1; i + 1 < side.points.size(); ++i)
                {
                    const dvec3& a = side.points[0];
                    const dvec3& b = side.points[i];
                    const dvec3& c = side.points[i + 1];
                    const double tetra = dot(a - inner, cross(b - inner, c - inner)) / 6.0;
                    volume += tetra;
                    moment = moment + (inner + a + b + c) * (tetra * 0.25);
                }
            }
            if (volume <= 0.0)
            {
                return {0.0, inner};
            }
            return {volume, moment * (1.0 / volume)};
        }

        // The texture coordinates of @p point on a face of @p normal:
        // projected along the axis the normal is closest to.
        core::math::vec2 project_uv(const dvec3& point, const dvec3& normal, double scale)
        {
            const double ax = std::abs(normal.x);
            const double ay = std::abs(normal.y);
            const double az = std::abs(normal.z);
            double u = 0.0;
            double v = 0.0;
            if (ax >= ay && ax >= az)
            {
                u = normal.x >= 0.0 ? point.y : -point.y;
                v = point.z;
            }
            else if (ay >= az)
            {
                u = normal.y >= 0.0 ? -point.x : point.x;
                v = point.z;
            }
            else
            {
                u = point.x;
                v = normal.z >= 0.0 ? point.y : -point.y;
            }
            return {static_cast<float>(u * scale), static_cast<float>(-v * scale)};
        }

        fracture_piece make_piece(const polyhedron& shape, const dvec3& center, double volume, double scale, double eps)
        {
            fracture_piece piece;
            piece.center = narrow(center);
            piece.volume = static_cast<float>(volume);
            std::vector<dvec3> corners;
            for (const face& side : shape.faces)
            {
                const auto first = static_cast<std::uint32_t>(piece.vertices.size());
                for (const dvec3& point : side.points)
                {
                    vertex_position_uv_normal vertex;
                    vertex.pos = narrow(point - center);
                    vertex.normal = narrow(side.normal);
                    vertex.uv = project_uv(point, side.normal, scale);
                    piece.vertices.push_back(vertex);
                    const bool seen = std::any_of(corners.begin(),
                                                  corners.end(),
                                                  [&](const dvec3& other) { return length(other - point) <= eps; });
                    if (!seen)
                    {
                        corners.push_back(point);
                    }
                }
                for (std::uint32_t i = 1; i + 1 < side.points.size(); ++i)
                {
                    piece.indices.push_back(first);
                    piece.indices.push_back(first + i);
                    piece.indices.push_back(first + i + 1);
                    piece.inside.push_back(side.inside ? 1 : 0);
                }
            }
            piece.hull.reserve(corners.size());
            for (const dvec3& corner : corners)
            {
                piece.hull.push_back(narrow(corner - center));
            }
            return piece;
        }

        // A little-endian byte writer and reader for the cooked form.
        struct writer
        {
            std::vector<std::byte> bytes;

            template<typename T>
            void put(const T& value)
            {
                static_assert(std::is_trivially_copyable_v<T>);
                const auto* raw = reinterpret_cast<const std::byte*>(&value);
                bytes.insert(bytes.end(), raw, raw + sizeof(T));
            }

            template<typename T>
            void put_all(const std::vector<T>& values)
            {
                put(static_cast<std::uint32_t>(values.size()));
                const auto* raw = reinterpret_cast<const std::byte*>(values.data());
                bytes.insert(bytes.end(), raw, raw + values.size() * sizeof(T));
            }
        };

        struct reader
        {
            std::span<const std::byte> bytes;
            std::size_t offset{0};

            template<typename T>
            bool get(T& value)
            {
                if (bytes.size() - offset < sizeof(T))
                {
                    return false;
                }
                std::memcpy(&value, bytes.data() + offset, sizeof(T));
                offset += sizeof(T);
                return true;
            }

            template<typename T>
            bool get_all(std::vector<T>& values)
            {
                std::uint32_t count = 0;
                if (!get(count) || (bytes.size() - offset) / sizeof(T) < count)
                {
                    return false;
                }
                values.resize(count);
                if (count > 0)
                {
                    std::memcpy(values.data(), bytes.data() + offset, count * sizeof(T));
                }
                offset += count * sizeof(T);
                return true;
            }
        };

        constexpr std::array<char, 4> k_magic = {'A', 'F', 'R', 'C'};
    } // namespace

    std::optional<fracture_settings>
    parse_fracture_settings(std::string_view text, std::string_view label, std::string* error)
    {
        json document;
        try
        {
            document = json::parse(text);
        }
        catch (const json::parse_error& parse_error)
        {
            fail(error, std::string{"not valid JSON: "} + parse_error.what());
            return std::nullopt;
        }
        if (!document.is_object())
        {
            fail(error, "not a JSON object");
            return std::nullopt;
        }
        fracture_settings settings;
        const auto mesh = document.find("mesh");
        if (mesh == document.end() || !mesh->is_string() || mesh->get<std::string>().empty())
        {
            fail(error, "'mesh' is not the key of a procedural mesh");
            return std::nullopt;
        }
        settings.mesh = mesh->get<std::string>();
        if (const auto pieces = document.find("pieces"); pieces != document.end())
        {
            if (!pieces->is_number_integer() || pieces->get<long long>() < 2 ||
                pieces->get<long long>() > static_cast<long long>(max_fracture_pieces))
            {
                fail(error,
                     "'pieces' is " + pieces->dump() + ", not a whole number from 2 to " +
                         std::to_string(max_fracture_pieces));
                return std::nullopt;
            }
            settings.pieces = pieces->get<unsigned int>();
        }
        if (const auto seed = document.find("seed"); seed != document.end())
        {
            if (!seed->is_number_integer() || seed->get<long long>() < 0 ||
                seed->get<long long>() > static_cast<long long>(std::numeric_limits<std::uint32_t>::max()))
            {
                fail(error, "'seed' is " + seed->dump() + ", not a whole number from 0 to 4294967295");
                return std::nullopt;
            }
            settings.seed = seed->get<std::uint32_t>();
        }
        if (const auto uv_scale = document.find("uv_scale"); uv_scale != document.end())
        {
            if (!uv_scale->is_number() || !(uv_scale->get<double>() > 0.0) || uv_scale->get<double>() > 1.0e4)
            {
                fail(error, "'uv_scale' is " + uv_scale->dump() + ", not a number above 0");
                return std::nullopt;
            }
            settings.uv_scale = uv_scale->get<float>();
        }
        for (const auto& item : document.items())
        {
            if (item.key() != "mesh" && item.key() != "pieces" && item.key() != "seed" && item.key() != "uv_scale")
            {
                LOG_WRN("fracture %.*s: ignoring unknown key '%s'",
                        static_cast<int>(label.size()),
                        label.data(),
                        item.key().c_str());
            }
        }
        return settings;
    }

    fractured_mesh fracture_mesh(std::span<const core::math::vec3> positions,
                                 std::span<const std::uint32_t> indices,
                                 const fracture_settings& settings)
    {
        fractured_mesh result;
        if (positions.empty() || indices.size() < 3)
        {
            return result;
        }
        dvec3 low = widen(positions[0]);
        dvec3 high = low;
        for (const core::math::vec3& position : positions)
        {
            low = {std::min(low.x, double{position.x}),
                   std::min(low.y, double{position.y}),
                   std::min(low.z, double{position.z})};
            high = {std::max(high.x, double{position.x}),
                    std::max(high.y, double{position.y}),
                    std::max(high.z, double{position.z})};
        }
        const double size = length(high - low);
        if (!(size > 0.0) || !std::isfinite(size))
        {
            return result;
        }
        const double epsilon = size * 1.0e-9;

        // The planes of the shape's triangles, each once.
        std::vector<plane> planes;
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3)
        {
            if (indices[i] >= positions.size() || indices[i + 1] >= positions.size() ||
                indices[i + 2] >= positions.size())
            {
                continue;
            }
            const dvec3 a = widen(positions[indices[i]]);
            const dvec3 b = widen(positions[indices[i + 1]]);
            const dvec3 c = widen(positions[indices[i + 2]]);
            const dvec3 normal = cross(b - a, c - a);
            const double area = length(normal);
            if (!(area > size * size * 1.0e-12))
            {
                continue;
            }
            const plane candidate{normal * (1.0 / area), dot(normal * (1.0 / area), a)};
            const bool seen = std::any_of(planes.begin(),
                                          planes.end(),
                                          [&](const plane& other)
                                          {
                                              return length(other.normal - candidate.normal) < 1.0e-6 &&
                                                     std::abs(other.distance - candidate.distance) < size * 1.0e-6;
                                          });
            if (!seen)
            {
                planes.push_back(candidate);
            }
        }
        polyhedron whole = make_box(low, high);
        for (const plane& side : planes)
        {
            clip(whole, side, false, epsilon);
        }
        const auto [whole_volume, whole_center] = mass_properties(whole);
        if (!(whole_volume > size * size * size * 1.0e-9))
        {
            return result;
        }

        // The sites, scattered uniformly through the shape.
        random_stream random{std::uint64_t{settings.seed} * 0x2545f4914f6cdd1dull + 1};
        std::vector<dvec3> sites;
        const unsigned int wanted = std::clamp(settings.pieces, 2u, max_fracture_pieces);
        const std::size_t attempts = std::size_t{wanted} * 1000;
        for (std::size_t attempt = 0; attempt < attempts && sites.size() < wanted; ++attempt)
        {
            const dvec3 point{low.x + (high.x - low.x) * random.unit(),
                              low.y + (high.y - low.y) * random.unit(),
                              low.z + (high.z - low.z) * random.unit()};
            if (contains(planes, point, size * 1.0e-6))
            {
                sites.push_back(point);
            }
        }

        // Each site's cell, cut out of the whole.
        const double smallest = whole_volume * 1.0e-5;
        for (std::size_t i = 0; i < sites.size(); ++i)
        {
            polyhedron cell = whole;
            for (std::size_t j = 0; j < sites.size() && !cell.faces.empty(); ++j)
            {
                const dvec3 between = sites[j] - sites[i];
                const double apart = length(between);
                if (j == i || !(apart > epsilon))
                {
                    continue;
                }
                const dvec3 normal = between * (1.0 / apart);
                clip(cell, plane{normal, dot(normal, (sites[i] + sites[j]) * 0.5)}, true, epsilon);
            }
            const auto [volume, center] = mass_properties(cell);
            if (!(volume > smallest))
            {
                continue;
            }
            result.pieces.push_back(make_piece(cell, center, volume, settings.uv_scale, epsilon * 10.0));
            result.volume += static_cast<float>(volume);
        }
        return result;
    }

    std::optional<fractured_mesh> build_fracture(const fracture_settings& settings, std::string* error)
    {
        const std::optional<mesh_data> shape = mesh_generators::generate_from_cache_key(settings.mesh);
        if (!shape.has_value() || shape->vertex_stride < sizeof(core::math::vec3))
        {
            fail(error, "'" + settings.mesh + "' is not the key of a procedural mesh");
            return std::nullopt;
        }
        const std::size_t count = shape->vertex_bytes.size() / shape->vertex_stride;
        std::vector<core::math::vec3> positions(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            std::memcpy(&positions[i], shape->vertex_bytes.data() + i * shape->vertex_stride, sizeof(core::math::vec3));
        }
        std::vector<std::uint32_t> indices = shape->indices;
        if (indices.empty())
        {
            indices.resize(count);
            std::iota(indices.begin(), indices.end(), 0u);
        }
        fractured_mesh fracture = fracture_mesh(positions, indices, settings);
        if (fracture.pieces.empty())
        {
            fail(error, "'" + settings.mesh + "' has no volume to fracture");
            return std::nullopt;
        }
        return fracture;
    }

    std::vector<std::byte> write_cooked_fracture(const fractured_mesh& fracture)
    {
        writer out;
        out.put(k_magic);
        out.put(cooked_fracture_version);
        out.put(fracture.volume);
        out.put(static_cast<std::uint32_t>(fracture.pieces.size()));
        for (const fracture_piece& piece : fracture.pieces)
        {
            out.put(piece.center);
            out.put(piece.volume);
            out.put_all(piece.vertices);
            out.put_all(piece.indices);
            out.put_all(piece.inside);
            out.put_all(piece.hull);
        }
        return std::move(out.bytes);
    }

    std::optional<fractured_mesh> read_cooked_fracture(std::span<const std::byte> bytes, std::string* error)
    {
        reader in{bytes};
        std::array<char, 4> magic{};
        std::uint32_t version = 0;
        if (!in.get(magic) || magic != k_magic)
        {
            fail(error, "not a cooked fracture");
            return std::nullopt;
        }
        if (!in.get(version) || version != cooked_fracture_version)
        {
            fail(error,
                 "a cooked fracture of version " + std::to_string(version) + ", not " +
                     std::to_string(cooked_fracture_version));
            return std::nullopt;
        }
        fractured_mesh fracture;
        std::uint32_t count = 0;
        if (!in.get(fracture.volume) || !in.get(count) || count > max_fracture_pieces)
        {
            fail(error, "a cooked fracture cut short");
            return std::nullopt;
        }
        fracture.pieces.resize(count);
        for (fracture_piece& piece : fracture.pieces)
        {
            if (!in.get(piece.center) || !in.get(piece.volume) || !in.get_all(piece.vertices) ||
                !in.get_all(piece.indices) || !in.get_all(piece.inside) || !in.get_all(piece.hull))
            {
                fail(error, "a cooked fracture cut short");
                return std::nullopt;
            }
            const bool bad_index = std::any_of(piece.indices.begin(),
                                               piece.indices.end(),
                                               [&](std::uint32_t index) { return index >= piece.vertices.size(); });
            if (bad_index || piece.indices.size() % 3 != 0 || piece.inside.size() * 3 != piece.indices.size() ||
                piece.hull.size() < 4)
            {
                fail(error, "a cooked fracture with a malformed piece");
                return std::nullopt;
            }
        }
        if (in.offset != bytes.size())
        {
            fail(error, "a cooked fracture with bytes past its end");
            return std::nullopt;
        }
        return fracture;
    }

    mesh_data fracture_piece_mesh(const fracture_piece& piece)
    {
        mesh_data data = mesh_data::from_vertices(generate_tangents(piece.vertices, piece.indices), piece.indices);
        return data;
    }
} // namespace assets
