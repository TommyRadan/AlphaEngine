// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/strands.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>

#include <nlohmann/json.hpp>

#include <assets/mesh_distance_field.hpp>

namespace assets
{
    namespace math = core::math;

    namespace
    {
        // A well-mixed 64-bit hash of @p value (SplitMix64's finaliser).
        uint64_t mix(uint64_t value) noexcept
        {
            value += 0x9e3779b97f4a7c15ull;
            value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
            value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
            return value ^ (value >> 31);
        }

        // The draws of one stream of a groom's choices, from its seed alone.
        struct groom_random
        {
            uint64_t state;

            groom_random(uint32_t seed, uint32_t stream) noexcept
                : state{mix(mix(static_cast<uint64_t>(seed)) ^ static_cast<uint64_t>(stream))}
            {
            }

            // A float in [0, 1).
            float next() noexcept
            {
                state = mix(state);
                // The top 24 bits, which a float holds exactly.
                return static_cast<float>(state >> 40) * (1.0f / 16777216.0f);
            }
        };

        bool finite(const math::vec3& v) noexcept
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        // The barycentrics of the point of triangle (@p a, @p b, @p c)
        // nearest @p p (Ericson, Real-Time Collision Detection, 5.1.5).
        math::vec3
        closest_barycentric(const math::vec3& p, const math::vec3& a, const math::vec3& b, const math::vec3& c)
        {
            const math::vec3 ab = b - a;
            const math::vec3 ac = c - a;
            const math::vec3 ap = p - a;
            const float d1 = math::dot(ab, ap);
            const float d2 = math::dot(ac, ap);
            if (d1 <= 0.0f && d2 <= 0.0f)
            {
                return {1.0f, 0.0f, 0.0f};
            }
            const math::vec3 bp = p - b;
            const float d3 = math::dot(ab, bp);
            const float d4 = math::dot(ac, bp);
            if (d3 >= 0.0f && d4 <= d3)
            {
                return {0.0f, 1.0f, 0.0f};
            }
            const float vc = d1 * d4 - d3 * d2;
            if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
            {
                const float v = d1 / (d1 - d3);
                return {1.0f - v, v, 0.0f};
            }
            const math::vec3 cp = p - c;
            const float d5 = math::dot(ab, cp);
            const float d6 = math::dot(ac, cp);
            if (d6 >= 0.0f && d5 <= d6)
            {
                return {0.0f, 0.0f, 1.0f};
            }
            const float vb = d5 * d2 - d1 * d6;
            if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
            {
                const float w = d2 / (d2 - d6);
                return {1.0f - w, 0.0f, w};
            }
            const float va = d3 * d6 - d5 * d4;
            if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f)
            {
                const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
                return {0.0f, 1.0f - w, w};
            }
            const float denominator = 1.0f / (va + vb + vc);
            const float v = vb * denominator;
            const float w = vc * denominator;
            return {1.0f - v - w, v, w};
        }

        math::vec3 blend(const math::vec3& barycentric, const math::vec3& a, const math::vec3& b, const math::vec3& c)
        {
            return a * barycentric.x + b * barycentric.y + c * barycentric.z;
        }

        // A unit vector across @p axis.
        math::vec3 any_perpendicular(const math::vec3& axis)
        {
            const math::vec3 other =
                std::abs(axis.x) < 0.9f ? math::vec3{1.0f, 0.0f, 0.0f} : math::vec3{0.0f, 1.0f, 0.0f};
            return math::normalize(math::cross(axis, other));
        }

        // Reads number @p key of @p document into @p out when it is there,
        // refusing one outside [@p min, @p max].
        bool read_float(
            const nlohmann::json& document, const char* key, float min, float max, float& out, std::string& error)
        {
            const auto it = document.find(key);
            if (it == document.end())
            {
                return true;
            }
            if (!it->is_number())
            {
                error = std::string{"'"} + key + "' is not a number";
                return false;
            }
            const double value = it->get<double>();
            if (!std::isfinite(value) || value < min || value > max)
            {
                error = std::string{"'"} + key + "' is outside its range";
                return false;
            }
            out = static_cast<float>(value);
            return true;
        }

        bool read_count(const nlohmann::json& document,
                        const char* key,
                        uint32_t min,
                        uint32_t max,
                        uint32_t& out,
                        std::string& error)
        {
            const auto it = document.find(key);
            if (it == document.end())
            {
                return true;
            }
            if (!it->is_number_integer() || it->get<int64_t>() < min || it->get<int64_t>() > max)
            {
                error = std::string{"'"} + key + "' is not a whole number in its range";
                return false;
            }
            out = static_cast<uint32_t>(it->get<int64_t>());
            return true;
        }
    } // namespace

    void strand_set::add(std::span<const math::vec3> strand_points, std::span<const float> strand_radii)
    {
        if (offsets.empty())
        {
            offsets.push_back(0);
        }
        if (!strand_radii.empty() && radii.size() < points.size())
        {
            radii.resize(points.size(), 0.0f);
        }
        points.insert(points.end(), strand_points.begin(), strand_points.end());
        if (!strand_radii.empty())
        {
            radii.insert(radii.end(), strand_radii.begin(), strand_radii.end());
            radii.resize(points.size(), 0.0f);
        }
        else if (!radii.empty())
        {
            radii.resize(points.size(), 0.0f);
        }
        offsets.push_back(static_cast<uint32_t>(points.size()));
    }

    bool validate_strands(const strand_set& strands, std::string& error)
    {
        if (strands.offsets.empty())
        {
            if (!strands.points.empty())
            {
                error = "points without strands";
                return false;
            }
            return true;
        }
        if (strands.offsets.front() != 0 || strands.offsets.back() != strands.points.size())
        {
            error = "the offsets do not span the points";
            return false;
        }
        for (std::size_t i = 0; i + 1 < strands.offsets.size(); ++i)
        {
            if (strands.offsets[i + 1] < strands.offsets[i] || strands.offsets[i + 1] - strands.offsets[i] < 2)
            {
                error = "strand " + std::to_string(i) + " has fewer than two points";
                return false;
            }
        }
        if (!strands.radii.empty() && strands.radii.size() != strands.points.size())
        {
            error = "the radii are not one per point";
            return false;
        }
        for (const float radius : strands.radii)
        {
            if (!std::isfinite(radius) || radius < 0.0f)
            {
                error = "a radius is negative or not finite";
                return false;
            }
        }
        for (const math::vec3& point : strands.points)
        {
            if (!finite(point))
            {
                error = "a point is not finite";
                return false;
            }
        }
        if (!strands.roots.empty() && strands.roots.size() != strands.count())
        {
            error = "the roots are not one per strand";
            return false;
        }
        return true;
    }

    void
    bind_strand_roots(strand_set& strands, std::span<const math::vec3> positions, std::span<const uint32_t> indices)
    {
        const std::size_t triangles = indices.size() / 3;
        std::vector<strand_root> roots(strands.count());
        bool any = false;
        for (std::size_t s = 0; s < strands.count(); ++s)
        {
            const math::vec3 root = strands.points[strands.offsets[s]];
            float best = std::numeric_limits<float>::infinity();
            for (std::size_t t = 0; t < triangles; ++t)
            {
                const uint32_t i0 = indices[t * 3];
                const uint32_t i1 = indices[t * 3 + 1];
                const uint32_t i2 = indices[t * 3 + 2];
                if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size())
                {
                    continue;
                }
                const math::vec3& a = positions[i0];
                const math::vec3& b = positions[i1];
                const math::vec3& c = positions[i2];
                if (math::length(math::cross(b - a, c - a)) <= 0.0f)
                {
                    continue;
                }
                const math::vec3 barycentric = closest_barycentric(root, a, b, c);
                const math::vec3 offset = blend(barycentric, a, b, c) - root;
                const float distance = math::dot(offset, offset);
                if (distance < best)
                {
                    best = distance;
                    roots[s] = strand_root{static_cast<uint32_t>(t), barycentric};
                    any = true;
                }
            }
        }
        if (any)
        {
            strands.roots = std::move(roots);
        }
    }

    void bind_strand_roots(strand_set& strands, const mesh_data& mesh)
    {
        std::vector<math::vec3> positions;
        if (mesh.vertex_stride >= sizeof(math::vec3))
        {
            positions.resize(mesh.vertex_bytes.size() / mesh.vertex_stride);
            for (std::size_t v = 0; v < positions.size(); ++v)
            {
                std::memcpy(&positions[v], mesh.vertex_bytes.data() + v * mesh.vertex_stride, sizeof(math::vec3));
            }
        }
        const std::size_t full = full_level_index_count(mesh);
        bind_strand_roots(strands, positions, std::span<const uint32_t>(mesh.indices).first(full));
    }

    math::vec3 strand_root_position(const strand_root& root,
                                    std::span<const math::vec3> positions,
                                    std::span<const uint32_t> indices)
    {
        const std::size_t first = static_cast<std::size_t>(root.triangle) * 3;
        if (root.triangle == no_strand_triangle || first + 3 > indices.size())
        {
            return {0.0f, 0.0f, 0.0f};
        }
        const uint32_t i0 = indices[first];
        const uint32_t i1 = indices[first + 1];
        const uint32_t i2 = indices[first + 2];
        if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size())
        {
            return {0.0f, 0.0f, 0.0f};
        }
        return blend(root.barycentric, positions[i0], positions[i1], positions[i2]);
    }

    strand_asset make_strand_asset(strand_set render, std::size_t guide_count)
    {
        strand_asset asset;
        const std::size_t count = render.count();
        asset.render = std::move(render);
        if (count == 0)
        {
            return asset;
        }
        guide_count = std::clamp<std::size_t>(guide_count, 1, count);

        // Farthest-point sampling over the roots: each guide the strand
        // farthest from every guide picked before it, the lowest index on a
        // tie, so the pick is the same wherever it runs.
        std::vector<math::vec3> roots(count);
        for (std::size_t s = 0; s < count; ++s)
        {
            roots[s] = asset.render.points[asset.render.offsets[s]];
        }
        std::vector<float> nearest(count, std::numeric_limits<float>::infinity());
        std::size_t next = 0;
        for (std::size_t g = 0; g < guide_count; ++g)
        {
            asset.guide_strands.push_back(static_cast<uint32_t>(next));
            float farthest = -1.0f;
            std::size_t pick = 0;
            for (std::size_t s = 0; s < count; ++s)
            {
                const math::vec3 offset = roots[s] - roots[next];
                nearest[s] = std::min(nearest[s], math::dot(offset, offset));
                if (nearest[s] > farthest)
                {
                    farthest = nearest[s];
                    pick = s;
                }
            }
            next = pick;
        }

        for (const uint32_t strand : asset.guide_strands)
        {
            const std::span<const math::vec3> points = asset.render.strand(strand);
            std::span<const float> radii;
            if (!asset.render.radii.empty())
            {
                radii = std::span<const float>(asset.render.radii).subspan(asset.render.offsets[strand], points.size());
            }
            asset.guides.add(points, radii);
            if (!asset.render.roots.empty())
            {
                asset.guides.roots.push_back(asset.render.roots[strand]);
            }
        }

        // Each strand's three nearest guides by root, weighted by inverse
        // distance; a guide, at distance 0, follows itself alone.
        asset.interpolation.resize(count);
        for (std::size_t s = 0; s < count; ++s)
        {
            std::array<uint32_t, 3> best{0, 0, 0};
            std::array<float, 3> distance{std::numeric_limits<float>::infinity(),
                                          std::numeric_limits<float>::infinity(),
                                          std::numeric_limits<float>::infinity()};
            for (std::size_t g = 0; g < asset.guide_strands.size(); ++g)
            {
                const math::vec3 offset = roots[asset.guide_strands[g]] - roots[s];
                const float d = math::length(offset);
                for (std::size_t slot = 0; slot < 3; ++slot)
                {
                    if (d < distance[slot])
                    {
                        for (std::size_t move = 2; move > slot; --move)
                        {
                            distance[move] = distance[move - 1];
                            best[move] = best[move - 1];
                        }
                        distance[slot] = d;
                        best[slot] = static_cast<uint32_t>(g);
                        break;
                    }
                }
            }
            strand_guide_weights& weights = asset.interpolation[s];
            weights.guides = best;
            if (distance[0] <= 1e-9f)
            {
                weights.weights = {1.0f, 0.0f, 0.0f};
                weights.guides = {best[0], best[0], best[0]};
                continue;
            }
            float total = 0.0f;
            for (std::size_t slot = 0; slot < 3; ++slot)
            {
                weights.weights[slot] = std::isfinite(distance[slot]) ? 1.0f / distance[slot] : 0.0f;
                if (!std::isfinite(distance[slot]))
                {
                    weights.guides[slot] = best[0];
                }
                total += weights.weights[slot];
            }
            for (float& weight : weights.weights)
            {
                weight /= total;
            }
        }
        return asset;
    }

    std::optional<groom_description> parse_groom(std::string_view text, std::string& error)
    {
        const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            error = "not a JSON object";
            return std::nullopt;
        }
        const auto version = document.find("version");
        if (version == document.end() || !version->is_number_integer() || version->get<int>() != 1)
        {
            error = "'version' is not 1";
            return std::nullopt;
        }
        groom_description groom;
        if (const auto scalp = document.find("scalp"); scalp != document.end())
        {
            if (!scalp->is_object())
            {
                error = "'scalp' is not an object";
                return std::nullopt;
            }
            if (const auto model = scalp->find("model"); model != scalp->end())
            {
                if (!model->is_string())
                {
                    error = "'scalp.model' is not a string";
                    return std::nullopt;
                }
                groom.scalp_model = model->get<std::string>();
            }
            if (const auto node = scalp->find("node"); node != scalp->end())
            {
                if (!node->is_string())
                {
                    error = "'scalp.node' is not a string";
                    return std::nullopt;
                }
                groom.scalp_node = node->get<std::string>();
            }
        }
        constexpr float big = 1e9f;
        if (!read_float(document, "length", 0.0f, big, groom.length, error) ||
            !read_float(document, "length_variation", 0.0f, 1.0f, groom.length_variation, error) ||
            !read_float(document, "density", 0.0f, big, groom.density, error) ||
            !read_count(document, "max_strands", 0, 10'000'000, groom.max_strands, error) ||
            !read_count(document, "segments", 1, 64, groom.segments, error) ||
            !read_float(document, "root_radius", 0.0f, big, groom.root_radius, error) ||
            !read_float(document, "tip_radius", 0.0f, big, groom.tip_radius, error) ||
            !read_float(document, "comb_strength", 0.0f, 1.0f, groom.comb_strength, error) ||
            !read_count(document, "clumps", 0, 10'000'000, groom.clumps, error) ||
            !read_float(document, "clump_strength", 0.0f, 1.0f, groom.clump_strength, error) ||
            !read_float(document, "curl_radius", 0.0f, big, groom.curl_radius, error) ||
            !read_float(document, "curl_turns", 0.0f, big, groom.curl_turns, error) ||
            !read_count(document, "guides", 1, 1'000'000, groom.guides, error) ||
            !read_count(document, "seed", 0, std::numeric_limits<uint32_t>::max(), groom.seed, error))
        {
            return std::nullopt;
        }
        if (const auto comb = document.find("comb"); comb != document.end())
        {
            if (!comb->is_array() || comb->size() != 3 || !(*comb)[0].is_number() || !(*comb)[1].is_number() ||
                !(*comb)[2].is_number())
            {
                error = "'comb' is not three numbers";
                return std::nullopt;
            }
            groom.comb = {(*comb)[0].get<float>(), (*comb)[1].get<float>(), (*comb)[2].get<float>()};
            if (!finite(groom.comb))
            {
                error = "'comb' is not finite";
                return std::nullopt;
            }
        }
        return groom;
    }

    strand_asset grow_groom(const groom_description& groom,
                            std::span<const math::vec3> positions,
                            std::span<const uint32_t> indices,
                            std::span<const math::vec3> normals)
    {
        // The area of each usable triangle, summed into a table a uniform
        // draw picks a triangle from by area.
        // Each usable triangle with its corners turned to start at the
        // smallest by position (its winding kept), in an order of its
        // corners' positions alone, so the strands grown do not depend on
        // the order the triangles or their corners are listed in (the cook
        // reorders them for the GPU).
        struct scalp_triangle
        {
            uint32_t index;
            // Which listed corner each canonical corner is.
            std::array<uint32_t, 3> corner;
            std::array<math::vec3, 3> points;
            math::vec3 normal;
            double area;
        };
        const auto before = [](const math::vec3& a, const math::vec3& b)
        {
            if (a.x != b.x)
            {
                return a.x < b.x;
            }
            if (a.y != b.y)
            {
                return a.y < b.y;
            }
            return a.z < b.z;
        };
        std::vector<scalp_triangle> triangles;
        for (std::size_t t = 0; t + 2 < indices.size(); t += 3)
        {
            const uint32_t i0 = indices[t];
            const uint32_t i1 = indices[t + 1];
            const uint32_t i2 = indices[t + 2];
            if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size())
            {
                continue;
            }
            const math::vec3 across = math::cross(positions[i1] - positions[i0], positions[i2] - positions[i0]);
            const float twice = math::length(across);
            if (!(twice > 0.0f) || !std::isfinite(twice))
            {
                continue;
            }
            const std::array<math::vec3, 3> listed{positions[i0], positions[i1], positions[i2]};
            uint32_t first = 0;
            for (uint32_t c = 1; c < 3; ++c)
            {
                if (before(listed[c], listed[first]))
                {
                    first = c;
                }
            }
            scalp_triangle triangle{};
            triangle.index = static_cast<uint32_t>(t / 3);
            for (uint32_t c = 0; c < 3; ++c)
            {
                triangle.corner[c] = (first + c) % 3;
                triangle.points[c] = listed[triangle.corner[c]];
            }
            triangle.normal = across * (1.0f / twice);
            triangle.area = 0.5 * static_cast<double>(twice);
            triangles.push_back(triangle);
        }
        std::sort(triangles.begin(),
                  triangles.end(),
                  [&before](const scalp_triangle& a, const scalp_triangle& b)
                  {
                      for (std::size_t c = 0; c < 3; ++c)
                      {
                          if (before(a.points[c], b.points[c]))
                          {
                              return true;
                          }
                          if (before(b.points[c], a.points[c]))
                          {
                              return false;
                          }
                      }
                      return false;
                  });
        std::vector<double> cumulative;
        double area = 0.0;
        for (const scalp_triangle& triangle : triangles)
        {
            area += triangle.area;
            cumulative.push_back(area);
        }

        strand_set strands;
        const double wanted = std::floor(area * static_cast<double>(groom.density));
        const std::size_t count =
            triangles.empty()
                ? 0
                : static_cast<std::size_t>(std::min<double>(wanted, static_cast<double>(groom.max_strands)));
        if (count == 0)
        {
            return make_strand_asset(std::move(strands), groom.guides);
        }

        const bool use_normals = normals.size() == positions.size();
        const float comb_length = math::length(groom.comb);
        const math::vec3 comb = comb_length > 0.0f ? groom.comb * (1.0f / comb_length) : math::vec3{0.0f, 0.0f, 0.0f};
        const uint32_t segments = std::max<uint32_t>(groom.segments, 1);
        const float two_pi = 2.0f * std::numbers::pi_v<float>;

        groom_random random{groom.seed, 0};
        std::vector<strand_root> roots;
        roots.reserve(count);
        std::vector<math::vec3> points(segments + 1);
        std::vector<float> radii(segments + 1);
        for (std::size_t s = 0; s < count; ++s)
        {
            const double pick = static_cast<double>(random.next()) * area;
            const std::size_t slot = std::min<std::size_t>(
                static_cast<std::size_t>(std::upper_bound(cumulative.begin(), cumulative.end(), pick) -
                                         cumulative.begin()),
                triangles.size() - 1);
            const scalp_triangle& triangle = triangles[slot];

            // A uniform point of the triangle, drawn over its canonical
            // corners and given back over its listed ones.
            const float r1 = std::sqrt(random.next());
            const float r2 = random.next();
            const std::array<float, 3> canonical{1.0f - r1, r1 * (1.0f - r2), r1 * r2};
            std::array<float, 3> listed{};
            for (std::size_t c = 0; c < 3; ++c)
            {
                listed[triangle.corner[c]] = canonical[c];
            }
            const math::vec3 barycentric{listed[0], listed[1], listed[2]};
            const uint32_t i0 = indices[static_cast<std::size_t>(triangle.index) * 3];
            const uint32_t i1 = indices[static_cast<std::size_t>(triangle.index) * 3 + 1];
            const uint32_t i2 = indices[static_cast<std::size_t>(triangle.index) * 3 + 2];
            const math::vec3 root = blend(barycentric, positions[i0], positions[i1], positions[i2]);
            math::vec3 normal = triangle.normal;
            if (use_normals)
            {
                const math::vec3 blended = blend(barycentric, normals[i0], normals[i1], normals[i2]);
                if (math::length(blended) > 0.0f)
                {
                    normal = math::normalize(blended);
                }
            }

            const float length = groom.length * (1.0f - groom.length_variation * random.next());
            const float phase = two_pi * random.next();
            const math::vec3 across = any_perpendicular(normal);
            const math::vec3 along = math::cross(normal, across);

            // Walk from the root along the normal bent toward the comb,
            // then curl about that path, growing with the distance along it.
            math::vec3 spine = root;
            for (uint32_t k = 0; k <= segments; ++k)
            {
                const float t = static_cast<float>(k) / static_cast<float>(segments);
                if (k > 0)
                {
                    math::vec3 direction = math::lerp(normal, comb, groom.comb_strength * t);
                    const float direction_length = math::length(direction);
                    direction = direction_length > 0.0f ? direction * (1.0f / direction_length) : normal;
                    spine = spine + direction * (length / static_cast<float>(segments));
                }
                const float angle = phase + two_pi * groom.curl_turns * t;
                const float curl = groom.curl_radius * t;
                points[k] = spine + (across * std::cos(angle) + along * std::sin(angle)) * curl;
                radii[k] = groom.root_radius + (groom.tip_radius - groom.root_radius) * t;
            }
            strands.add(points, radii);
            roots.push_back(strand_root{triangle.index, barycentric});
        }
        strands.roots = std::move(roots);

        // Clumps: centres picked by farthest-point sampling over the roots,
        // each strand pulled toward its nearest centre's points, more so
        // toward the tip; the centres stay as they are.
        const std::size_t clumps = std::min<std::size_t>(groom.clumps, count);
        if (clumps > 0 && groom.clump_strength > 0.0f)
        {
            std::vector<uint32_t> centres;
            std::vector<float> nearest(count, std::numeric_limits<float>::infinity());
            std::size_t next = 0;
            for (std::size_t c = 0; c < clumps; ++c)
            {
                centres.push_back(static_cast<uint32_t>(next));
                float farthest = -1.0f;
                std::size_t pick = 0;
                const math::vec3 centre = strands.points[strands.offsets[next]];
                for (std::size_t s = 0; s < count; ++s)
                {
                    const math::vec3 offset = strands.points[strands.offsets[s]] - centre;
                    nearest[s] = std::min(nearest[s], math::dot(offset, offset));
                    if (nearest[s] > farthest)
                    {
                        farthest = nearest[s];
                        pick = s;
                    }
                }
                next = pick;
            }
            std::vector<bool> is_centre(count, false);
            for (const uint32_t centre : centres)
            {
                is_centre[centre] = true;
            }
            const std::vector<math::vec3> grown = strands.points;
            for (std::size_t s = 0; s < count; ++s)
            {
                if (is_centre[s])
                {
                    continue;
                }
                const math::vec3 root = grown[strands.offsets[s]];
                uint32_t owner = centres[0];
                float best = std::numeric_limits<float>::infinity();
                for (const uint32_t centre : centres)
                {
                    const math::vec3 offset = grown[strands.offsets[centre]] - root;
                    const float d = math::dot(offset, offset);
                    if (d < best)
                    {
                        best = d;
                        owner = centre;
                    }
                }
                const math::vec3 shift = root - grown[strands.offsets[owner]];
                for (uint32_t k = 1; k <= segments; ++k)
                {
                    const float t = static_cast<float>(k) / static_cast<float>(segments);
                    const math::vec3 target = grown[strands.offsets[owner] + k] + shift * (1.0f - t);
                    math::vec3& point = strands.points[strands.offsets[s] + k];
                    point = math::lerp(point, target, groom.clump_strength * t);
                }
            }
        }
        return make_strand_asset(std::move(strands), groom.guides);
    }
} // namespace assets
