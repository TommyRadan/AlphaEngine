// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/motion_database.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

#include <nlohmann/json.hpp>

#include <assets/gltf_importer.hpp>
#include <assets/humanoid_rig.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>

namespace assets
{
    namespace
    {
        namespace math = core::math;
        using json = nlohmann::json;

        constexpr std::size_t k_max_tags = 32;
        constexpr std::uint32_t k_format_version = 2;
        constexpr std::array<char, 4> k_magic{'A', 'M', 'D', 'B'};

        struct named_kind
        {
            std::string_view name;
            motion_feature_kind kind;
        };

        constexpr std::array<named_kind, 4> k_kinds{{
            {"joint_position", motion_feature_kind::joint_position},
            {"joint_velocity", motion_feature_kind::joint_velocity},
            {"trajectory_position", motion_feature_kind::trajectory_position},
            {"trajectory_facing", motion_feature_kind::trajectory_facing},
        }};

        bool fail(std::string* error, std::string message)
        {
            if (error != nullptr)
            {
                *error = std::move(message);
            }
            return false;
        }

        void warn_unknown(const json& object,
                          std::initializer_list<std::string_view> known,
                          std::string_view label,
                          const std::string& where)
        {
            for (const auto& item : object.items())
            {
                if (std::find(known.begin(), known.end(), item.key()) == known.end())
                {
                    LOG_WRN("motion database %.*s: %signoring unknown key '%s'",
                            static_cast<int>(label.size()),
                            label.data(),
                            where.c_str(),
                            item.key().c_str());
                }
            }
        }

        bool read_number(const json& object, const char* key, float& out, const std::string& where, std::string* error)
        {
            const auto it = object.find(key);
            if (it == object.end())
            {
                return true;
            }
            if (!it->is_number() || !std::isfinite(it->get<double>()))
            {
                return fail(error, where + "'" + key + "' is not a number");
            }
            out = it->get<float>();
            return true;
        }

        bool read_direction(
            const json& object, const char* key, math::vec3& out, const std::string& where, std::string* error)
        {
            const auto it = object.find(key);
            if (it == object.end())
            {
                return true;
            }
            if (!it->is_array() || it->size() != 3 ||
                !std::all_of(it->begin(),
                             it->end(),
                             [](const json& value) { return value.is_number() && std::isfinite(value.get<double>()); }))
            {
                return fail(error, where + "'" + key + "' is not three numbers");
            }
            const math::vec3 value{(*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>()};
            if (math::length(value) <= 1e-6f)
            {
                return fail(error, where + "'" + key + "' is no direction");
            }
            out = math::normalize(value);
            return true;
        }

        // ---------------------------------------------------------------
        // Sampling: the character's place on the ground, in model space,
        // as a turn about up and a point across the ground.

        // A rigid motion across the ground: a point (x across, z forward)
        // and a turn (radians, from forward towards across).
        struct ground_pose
        {
            double x{0.0};
            double z{0.0};
            double yaw{0.0};
        };

        ground_pose compose(const ground_pose& a, const ground_pose& b)
        {
            const double c = std::cos(a.yaw);
            const double s = std::sin(a.yaw);
            // The forward axis turned by yaw is (sin yaw) across + (cos yaw) forward.
            return ground_pose{a.x + c * b.x + s * b.z, a.z - s * b.x + c * b.z, a.yaw + b.yaw};
        }

        ground_pose inverse(const ground_pose& a)
        {
            const double c = std::cos(a.yaw);
            const double s = std::sin(a.yaw);
            return ground_pose{-(c * a.x - s * a.z), -(s * a.x + c * a.z), -a.yaw};
        }

        // The model's axes: up, forward across the ground, and across.
        struct model_axes
        {
            math::vec3 up;
            math::vec3 forward;
            math::vec3 across;
        };

        struct transform
        {
            math::vec3 translation{0.0f, 0.0f, 0.0f};
            math::quat rotation{};
            math::vec3 scale{1.0f, 1.0f, 1.0f};
        };

        transform compose(const transform& parent, const transform& local)
        {
            transform out;
            out.translation = parent.translation + parent.rotation * (parent.scale * local.translation);
            out.rotation = math::normalize(parent.rotation * local.rotation);
            out.scale = parent.scale * local.scale;
            return out;
        }

        // One clip of one animation, sampled in model space.
        struct clip_sampler
        {
            const gltf_document* document{nullptr};
            const gltf_animation* animation{nullptr};
            // Per node, its track in the animation, or null.
            std::vector<const gltf_node_track*> tracks;
            model_axes axes;
            std::size_t root{gltf_npos};
            float start{0.0f};
            float end{0.0f};
            bool loop{false};

            transform local(std::size_t node, float time) const
            {
                const gltf_node& rest = document->nodes[node];
                transform out{rest.translation, rest.rotation, rest.scale};
                if (const gltf_node_track* track = tracks[node]; track != nullptr)
                {
                    if (!track->translation.keys.empty())
                    {
                        out.translation = track->translation.sample(time);
                    }
                    if (!track->rotation.keys.empty())
                    {
                        out.rotation = math::normalize(track->rotation.sample(time));
                    }
                    if (!track->scale.keys.empty())
                    {
                        out.scale = track->scale.sample(time);
                    }
                }
                return out;
            }

            // The node's model-space transform at a time within the clip.
            transform model(std::size_t node, float time) const
            {
                transform out = local(node, time);
                std::size_t at = document->nodes[node].parent;
                for (std::size_t depth = 0; at != gltf_npos && depth < document->nodes.size(); ++depth)
                {
                    out = compose(local(at, time), out);
                    at = document->nodes[at].parent;
                }
                return out;
            }

            // The root's place and facing on the ground at a time within the clip.
            ground_pose ground(float time) const
            {
                const transform root_model = model(root, time);
                math::vec3 facing = root_model.rotation * axes.forward;
                facing = facing - axes.up * math::dot(facing, axes.up);
                double yaw = 0.0;
                if (math::length(facing) > 1e-5f)
                {
                    yaw = std::atan2(static_cast<double>(math::dot(facing, axes.across)),
                                     static_cast<double>(math::dot(facing, axes.forward)));
                }
                return ground_pose{math::dot(root_model.translation, axes.across),
                                   math::dot(root_model.translation, axes.forward),
                                   yaw};
            }

            // A time of the clip's timeline, which runs on past its end for a
            // looping clip, as a time within it and the passes made.
            std::pair<float, int> wrap(double time) const
            {
                const double length = static_cast<double>(end - start);
                if (!loop || length <= 1e-6 || time <= static_cast<double>(end))
                {
                    return {static_cast<float>(std::min(time, static_cast<double>(end))), 0};
                }
                const double passes = std::floor((time - static_cast<double>(start)) / length);
                const double within = time - passes * length;
                return {static_cast<float>(within), static_cast<int>(passes)};
            }

            // What a pass of a looping clip moves the character by.
            ground_pose pass_motion() const
            {
                return compose(ground(end), inverse(ground(start)));
            }

            ground_pose carried(int passes) const
            {
                ground_pose out;
                const ground_pose step = pass_motion();
                for (int i = 0; i < passes; ++i)
                {
                    out = compose(out, step);
                }
                return out;
            }

            // The character's place on the ground at a time of the timeline.
            ground_pose ground_at(double time) const
            {
                const auto [within, passes] = wrap(time);
                return compose(carried(passes), ground(within));
            }

            // A joint's model-space position at a time of the timeline, a
            // later pass carried on by the passes before it.
            math::vec3 joint_at(std::size_t node, double time) const
            {
                const auto [within, passes] = wrap(time);
                const math::vec3 p = model(node, within).translation;
                if (passes == 0)
                {
                    return p;
                }
                const ground_pose carry = carried(passes);
                const double x = math::dot(p, axes.across);
                const double z = math::dot(p, axes.forward);
                const double c = std::cos(carry.yaw);
                const double s = std::sin(carry.yaw);
                const double moved_x = carry.x + c * x + s * z;
                const double moved_z = carry.z - s * x + c * z;
                return axes.across * static_cast<float>(moved_x) + axes.forward * static_cast<float>(moved_z) +
                       axes.up * math::dot(p, axes.up);
            }
        };

        // A model-space vector seen from a ground pose: across, up, forward.
        std::array<float, 3> in_frame(const model_axes& axes, const ground_pose& frame, const math::vec3& v)
        {
            const double x = math::dot(v, axes.across);
            const double z = math::dot(v, axes.forward);
            const double c = std::cos(frame.yaw);
            const double s = std::sin(frame.yaw);
            return {static_cast<float>(c * x - s * z), math::dot(v, axes.up), static_cast<float>(s * x + c * z)};
        }

        // The node a joint name stands for: a humanoid bone the model maps, else a node of that name.
        std::size_t find_joint(const gltf_document& document, std::string_view name)
        {
            if (const std::optional<humanoid_bone> bone = find_humanoid_bone(name); bone.has_value())
            {
                const std::size_t node = document.humanoid[*bone];
                if (node != humanoid_map::npos && node < document.nodes.size())
                {
                    return node;
                }
            }
            for (std::size_t i = 0; i < document.nodes.size(); ++i)
            {
                if (document.nodes[i].name == name)
                {
                    return i;
                }
            }
            return gltf_npos;
        }

        // The humanoid bone on the other side of @p name ("left_foot" for "right_foot"), or @p name itself.
        std::string counterpart(const std::string& name)
        {
            if (name.rfind("left_", 0) == 0)
            {
                return "right_" + name.substr(5);
            }
            if (name.rfind("right_", 0) == 0)
            {
                return "left_" + name.substr(6);
            }
            return name;
        }

        // ---------------------------------------------------------------
        // The binary form.

        struct byte_writer
        {
            std::vector<std::byte> bytes;

            void raw(const void* data, std::size_t size)
            {
                const auto* begin = static_cast<const std::byte*>(data);
                bytes.insert(bytes.end(), begin, begin + size);
            }

            void u32(std::uint32_t value)
            {
                std::array<std::byte, 4> out{};
                for (std::size_t i = 0; i < 4; ++i)
                {
                    out[i] = static_cast<std::byte>((value >> (8 * i)) & 0xffu);
                }
                raw(out.data(), out.size());
            }

            void f32(float value)
            {
                std::uint32_t bits = 0;
                std::memcpy(&bits, &value, sizeof(bits));
                u32(bits);
            }

            void text(const std::string& value)
            {
                u32(static_cast<std::uint32_t>(value.size()));
                raw(value.data(), value.size());
            }

            void floats(const std::vector<float>& values)
            {
                u32(static_cast<std::uint32_t>(values.size()));
                for (const float value : values)
                {
                    f32(value);
                }
            }

            void words(const std::vector<std::uint32_t>& values)
            {
                u32(static_cast<std::uint32_t>(values.size()));
                for (const std::uint32_t value : values)
                {
                    u32(value);
                }
            }
        };

        struct byte_reader
        {
            std::span<const std::byte> bytes;
            std::size_t at{0};
            bool ok{true};

            bool take(void* out, std::size_t size)
            {
                if (!ok || bytes.size() - at < size)
                {
                    ok = false;
                    return false;
                }
                std::memcpy(out, bytes.data() + at, size);
                at += size;
                return true;
            }

            std::uint32_t u32()
            {
                std::array<std::uint8_t, 4> in{};
                if (!take(in.data(), in.size()))
                {
                    return 0;
                }
                return static_cast<std::uint32_t>(in[0]) | (static_cast<std::uint32_t>(in[1]) << 8) |
                       (static_cast<std::uint32_t>(in[2]) << 16) | (static_cast<std::uint32_t>(in[3]) << 24);
            }

            float f32()
            {
                const std::uint32_t bits = u32();
                float value = 0.0f;
                std::memcpy(&value, &bits, sizeof(value));
                return value;
            }

            // A count of items of at least @p item_size bytes each that the bytes left can hold.
            std::size_t count(std::size_t item_size)
            {
                const std::uint32_t n = u32();
                if (!ok || (item_size > 0 && n > (bytes.size() - at) / item_size))
                {
                    ok = false;
                    return 0;
                }
                return n;
            }

            std::string text()
            {
                const std::size_t n = count(1);
                std::string out(n, '\0');
                take(out.data(), n);
                return out;
            }

            std::vector<float> floats()
            {
                const std::size_t n = count(4);
                std::vector<float> out(n);
                for (float& value : out)
                {
                    value = f32();
                }
                return out;
            }

            std::vector<std::uint32_t> words()
            {
                const std::size_t n = count(4);
                std::vector<std::uint32_t> out(n);
                for (std::uint32_t& value : out)
                {
                    value = u32();
                }
                return out;
            }
        };

        // ---------------------------------------------------------------
        // The search.

        bool tags_pass(const motion_database& database, std::size_t clip, const motion_search& search)
        {
            const std::uint32_t tags = database.clips[clip].tags;
            return (tags & search.required_tags) == search.required_tags && (tags & search.excluded_tags) == 0;
        }

        // Frame @p frame's cost, or a value no less than @p limit once its sum reaches it.
        float frame_cost(const motion_database& database, const motion_search& search, std::size_t frame, float limit)
        {
            float cost = frame == search.continuing ? 0.0f : search.switch_cost;
            const float* values = database.values.data() + frame * database.dimensions;
            for (std::size_t d = 0; d < database.dimensions && cost < limit; ++d)
            {
                const float difference = search.query[d] - values[d];
                cost += difference * difference;
            }
            return cost;
        }

        bool query_fits(const motion_database& database, const motion_search& search)
        {
            return search.query.size() == database.dimensions && database.dimensions > 0;
        }
    } // namespace

    std::size_t motion_feature_dimensions(motion_feature_kind kind) noexcept
    {
        return kind == motion_feature_kind::joint_position || kind == motion_feature_kind::joint_velocity ? 3 : 2;
    }

    std::string_view motion_feature_name(motion_feature_kind kind) noexcept
    {
        for (const named_kind& entry : k_kinds)
        {
            if (entry.kind == kind)
            {
                return entry.name;
            }
        }
        return {};
    }

    std::size_t motion_database_frame(const motion_database& database, std::size_t clip, float time) noexcept
    {
        if (clip >= database.clips.size() || database.clips[clip].frame_count == 0)
        {
            return motion_database::npos;
        }
        const motion_database_clip& range = database.clips[clip];
        const float offset = std::round((time - range.start) * database.sample_rate);
        const float last = static_cast<float>(range.frame_count - 1);
        return range.first_frame + static_cast<std::size_t>(std::clamp(offset, 0.0f, last));
    }

    std::uint32_t motion_database::tag_mask(std::string_view name) const noexcept
    {
        for (std::size_t i = 0; i < tags.size(); ++i)
        {
            if (tags[i] == name)
            {
                return 1u << i;
            }
        }
        return 0;
    }

    std::optional<motion_database_source>
    parse_motion_database_source(std::string_view text, std::string_view label, std::string* error)
    {
        const json document = json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            fail(error, "not a JSON object");
            return std::nullopt;
        }
        motion_database_source source;
        const std::string top;
        const auto model = document.find("model");
        if (model == document.end() || !model->is_string() || model->get<std::string>().empty())
        {
            fail(error, "'model' is not the path or GUID of a model");
            return std::nullopt;
        }
        source.model = model->get<std::string>();
        if (const auto root = document.find("root"); root != document.end())
        {
            if (!root->is_string() || root->get<std::string>().empty())
            {
                fail(error, "'root' is not a joint's name");
                return std::nullopt;
            }
            source.root = root->get<std::string>();
        }
        if (!read_number(document, "sample_rate", source.sample_rate, top, error) ||
            !read_direction(document, "up", source.up, top, error) ||
            !read_direction(document, "forward", source.forward, top, error))
        {
            return std::nullopt;
        }
        if (!(source.sample_rate > 0.0f) || source.sample_rate > 1000.0f)
        {
            fail(error, "'sample_rate' is not above 0 (and at most 1000)");
            return std::nullopt;
        }
        if (std::abs(math::dot(source.up, source.forward)) > 0.99f)
        {
            fail(error, "'forward' lies along 'up'");
            return std::nullopt;
        }
        if (const auto mirror = document.find("mirror"); mirror != document.end())
        {
            if (!mirror->is_boolean())
            {
                fail(error, "'mirror' is not true or false");
                return std::nullopt;
            }
            source.mirror = mirror->get<bool>();
        }

        const auto clips = document.find("clips");
        if (clips == document.end() || !clips->is_array() || clips->empty())
        {
            fail(error, "'clips' is not a list of one clip or more");
            return std::nullopt;
        }
        std::vector<std::string> tags;
        for (std::size_t index = 0; index < clips->size(); ++index)
        {
            const json& entry = (*clips)[index];
            const std::string where = "clip " + std::to_string(index) + ": ";
            if (!entry.is_object() || !entry.contains("animation") || !entry["animation"].is_string())
            {
                fail(error, where + "names no 'animation'");
                return std::nullopt;
            }
            motion_clip_range clip;
            clip.animation = entry["animation"].get<std::string>();
            float end = -1.0f;
            if (!read_number(entry, "start", clip.start, where, error) || !read_number(entry, "end", end, where, error))
            {
                return std::nullopt;
            }
            if (entry.contains("end"))
            {
                if (!(end > clip.start))
                {
                    fail(error, where + "'end' is not after 'start'");
                    return std::nullopt;
                }
                clip.end = end;
            }
            if (clip.start < 0.0f)
            {
                fail(error, where + "'start' is below 0");
                return std::nullopt;
            }
            if (const auto loop = entry.find("loop"); loop != entry.end())
            {
                if (!loop->is_boolean())
                {
                    fail(error, where + "'loop' is not true or false");
                    return std::nullopt;
                }
                clip.loop = loop->get<bool>();
            }
            if (const auto clip_tags = entry.find("tags"); clip_tags != entry.end())
            {
                if (!clip_tags->is_array())
                {
                    fail(error, where + "'tags' is not a list of names");
                    return std::nullopt;
                }
                for (const json& tag : *clip_tags)
                {
                    if (!tag.is_string() || tag.get<std::string>().empty())
                    {
                        fail(error, where + "a tag is not a name");
                        return std::nullopt;
                    }
                    clip.tags.push_back(tag.get<std::string>());
                    if (std::find(tags.begin(), tags.end(), clip.tags.back()) == tags.end())
                    {
                        tags.push_back(clip.tags.back());
                    }
                }
            }
            warn_unknown(entry, {"animation", "start", "end", "loop", "tags"}, label, where);
            source.clips.push_back(std::move(clip));
        }
        if (tags.size() > k_max_tags)
        {
            fail(error, "more than 32 tags");
            return std::nullopt;
        }

        const auto features = document.find("features");
        if (features == document.end() || !features->is_array() || features->empty())
        {
            fail(error, "'features' is not a list of one feature or more");
            return std::nullopt;
        }
        for (std::size_t index = 0; index < features->size(); ++index)
        {
            const json& entry = (*features)[index];
            const std::string where = "feature " + std::to_string(index) + ": ";
            if (!entry.is_object() || !entry.contains("type") || !entry["type"].is_string())
            {
                fail(error, where + "has no 'type'");
                return std::nullopt;
            }
            motion_feature feature;
            const std::string type = entry["type"].get<std::string>();
            const auto kind = std::find_if(
                k_kinds.begin(), k_kinds.end(), [&type](const named_kind& named) { return named.name == type; });
            if (kind == k_kinds.end())
            {
                std::string message = where;
                message.append("has the unknown type '").append(type).append("'");
                fail(error, message);
                return std::nullopt;
            }
            feature.kind = kind->kind;
            if (!read_number(entry, "weight", feature.weight, where, error) ||
                !read_number(entry, "time", feature.time, where, error))
            {
                return std::nullopt;
            }
            if (feature.weight < 0.0f)
            {
                fail(error, where + "'weight' is below 0");
                return std::nullopt;
            }
            const bool joint_feature = feature.kind == motion_feature_kind::joint_position ||
                                       feature.kind == motion_feature_kind::joint_velocity;
            if (joint_feature)
            {
                if (!entry.contains("joint") || !entry["joint"].is_string() ||
                    entry["joint"].get<std::string>().empty())
                {
                    fail(error, where + "names no 'joint'");
                    return std::nullopt;
                }
                feature.joint = entry["joint"].get<std::string>();
            }
            else if (!(feature.time > 0.0f))
            {
                fail(error, where + "'time' is not above 0");
                return std::nullopt;
            }
            warn_unknown(entry, {"type", "joint", "time", "weight"}, label, where);
            source.features.push_back(std::move(feature));
        }
        warn_unknown(
            document, {"model", "sample_rate", "root", "up", "forward", "mirror", "clips", "features"}, label, top);
        return source;
    }

    std::optional<motion_database>
    build_motion_database(const motion_database_source& source, const gltf_document& model, std::string* error)
    {
        motion_database database;
        database.features = source.features;
        database.sample_rate = source.sample_rate;
        database.root = source.root;
        for (const motion_clip_range& clip : source.clips)
        {
            for (const std::string& tag : clip.tags)
            {
                if (std::find(database.tags.begin(), database.tags.end(), tag) == database.tags.end())
                {
                    database.tags.push_back(tag);
                }
            }
        }
        if (database.tags.size() > k_max_tags)
        {
            fail(error, "more than 32 tags");
            return std::nullopt;
        }

        model_axes axes;
        axes.up = math::normalize(source.up);
        axes.forward = math::normalize(source.forward - axes.up * math::dot(source.forward, axes.up));
        axes.across = math::cross(axes.up, axes.forward);
        database.up = axes.up;
        database.forward = axes.forward;

        const std::size_t root = find_joint(model, source.root);
        if (root == gltf_npos)
        {
            fail(error, "the root '" + source.root + "' is neither a bone the model maps nor one of its nodes");
            return std::nullopt;
        }
        // Each feature's joint, and, mirrored, its counterpart's.
        std::vector<std::size_t> joints(source.features.size(), gltf_npos);
        std::vector<std::size_t> mirrored_joints(source.features.size(), gltf_npos);
        for (std::size_t f = 0; f < source.features.size(); ++f)
        {
            const motion_feature& feature = source.features[f];
            if (feature.joint.empty())
            {
                continue;
            }
            joints[f] = find_joint(model, feature.joint);
            if (joints[f] == gltf_npos)
            {
                fail(error, "the joint '" + feature.joint + "' is neither a bone the model maps nor one of its nodes");
                return std::nullopt;
            }
            if (source.mirror)
            {
                const std::string other = counterpart(feature.joint);
                if (other != feature.joint && !find_humanoid_bone(other).has_value())
                {
                    fail(error, "the joint '" + feature.joint + "' has no counterpart to mirror it by");
                    return std::nullopt;
                }
                mirrored_joints[f] = find_joint(model, other);
                if (mirrored_joints[f] == gltf_npos)
                {
                    fail(error,
                         "the joint '" + feature.joint + "' is mirrored by '" + other + "', which the model lacks");
                    return std::nullopt;
                }
            }
        }
        for (const motion_feature& feature : source.features)
        {
            database.dimensions += motion_feature_dimensions(feature.kind);
        }
        float horizon = 0.0f;
        for (const motion_feature& feature : source.features)
        {
            horizon = std::max(horizon, feature.time);
        }

        std::vector<float> raw;
        const double step = 1.0 / static_cast<double>(source.sample_rate);
        for (int pass = 0; pass < (source.mirror ? 2 : 1); ++pass)
        {
            const bool mirrored = pass == 1;
            for (const motion_clip_range& range : source.clips)
            {
                const auto animation = std::find_if(model.animations.begin(),
                                                    model.animations.end(),
                                                    [&range](const gltf_animation& candidate)
                                                    { return candidate.name == range.animation; });
                if (animation == model.animations.end())
                {
                    fail(error, "the model has no animation named '" + range.animation + "'");
                    return std::nullopt;
                }
                float duration = 0.0f;
                clip_sampler sampler;
                sampler.document = &model;
                sampler.animation = &*animation;
                sampler.tracks.assign(model.nodes.size(), nullptr);
                for (const gltf_node_track& track : animation->tracks)
                {
                    if (track.node < model.nodes.size())
                    {
                        sampler.tracks[track.node] = &track;
                    }
                    for (const float time : {track.translation.keys.empty() ? 0.0f : track.translation.keys.back().time,
                                             track.rotation.keys.empty() ? 0.0f : track.rotation.keys.back().time,
                                             track.scale.keys.empty() ? 0.0f : track.scale.keys.back().time})
                    {
                        duration = std::max(duration, time);
                    }
                }
                sampler.axes = axes;
                sampler.root = root;
                sampler.start = range.start;
                sampler.end = range.end.value_or(duration);
                sampler.loop = range.loop;
                if (sampler.end > duration + 1e-4f || !(sampler.end > sampler.start))
                {
                    fail(error, "the clip of '" + range.animation + "' reaches past the animation's end");
                    return std::nullopt;
                }

                motion_database_clip clip;
                clip.animation = range.animation;
                clip.start = sampler.start;
                clip.end = sampler.end;
                clip.loop = range.loop;
                clip.mirrored = mirrored;
                for (const std::string& tag : range.tags)
                {
                    clip.tags |= database.tag_mask(tag);
                }
                clip.first_frame = static_cast<std::uint32_t>(database.frame_times.size());
                const auto clip_index = static_cast<std::uint32_t>(database.clips.size());

                const double length = static_cast<double>(sampler.end - sampler.start);
                // A frame that does not loop must see its whole trajectory within the clip.
                const double last = range.loop ? length : length - static_cast<double>(horizon);
                for (std::size_t i = 0;; ++i)
                {
                    const double offset = static_cast<double>(i) * step;
                    if (offset > last + 1e-6 || (range.loop && offset >= length - 1e-6 && i > 0))
                    {
                        break;
                    }
                    const double time = static_cast<double>(sampler.start) + offset;
                    const ground_pose here = sampler.ground_at(time);
                    const ground_pose to_frame = inverse(here);
                    const math::vec3 here_point =
                        axes.across * static_cast<float>(here.x) + axes.forward * static_cast<float>(here.z);
                    for (std::size_t f = 0; f < source.features.size(); ++f)
                    {
                        const motion_feature& feature = source.features[f];
                        const std::size_t joint = mirrored ? mirrored_joints[f] : joints[f];
                        std::array<float, 3> value{};
                        switch (feature.kind)
                        {
                        case motion_feature_kind::joint_position:
                        {
                            const math::vec3 at = sampler.joint_at(joint, time) - here_point;
                            value = in_frame(axes, here, at);
                            break;
                        }
                        case motion_feature_kind::joint_velocity:
                        {
                            // Forward over a step, else backward at the end of a clip that does not loop.
                            const bool forward = range.loop || offset + step <= length + 1e-6;
                            const double from = forward ? time : time - step;
                            const math::vec3 moved =
                                sampler.joint_at(joint, from + step) - sampler.joint_at(joint, from);
                            value = in_frame(axes, here, moved * static_cast<float>(1.0 / step));
                            break;
                        }
                        case motion_feature_kind::trajectory_position:
                        {
                            const ground_pose ahead =
                                compose(to_frame, sampler.ground_at(time + static_cast<double>(feature.time)));
                            value = {static_cast<float>(ahead.x), 0.0f, static_cast<float>(ahead.z)};
                            break;
                        }
                        case motion_feature_kind::trajectory_facing:
                        {
                            const ground_pose ahead =
                                compose(to_frame, sampler.ground_at(time + static_cast<double>(feature.time)));
                            value = {
                                static_cast<float>(std::sin(ahead.yaw)), 0.0f, static_cast<float>(std::cos(ahead.yaw))};
                            break;
                        }
                        }
                        // Mirrored across the sagittal plane: across turns the other way.
                        if (mirrored)
                        {
                            value[0] = -value[0];
                        }
                        if (motion_feature_dimensions(feature.kind) == 3)
                        {
                            raw.insert(raw.end(), value.begin(), value.end());
                        }
                        else
                        {
                            raw.push_back(value[0]);
                            raw.push_back(value[2]);
                        }
                    }
                    database.frame_clips.push_back(clip_index);
                    database.frame_times.push_back(static_cast<float>(time));
                }
                clip.frame_count = static_cast<std::uint32_t>(database.frame_times.size()) - clip.first_frame;
                database.clips.push_back(std::move(clip));
            }
        }
        const std::size_t frames = database.frame_times.size();
        if (frames == 0)
        {
            fail(error, "no frame is left: every clip is shorter than the trajectory looks ahead");
            return std::nullopt;
        }

        // Each feature normalised by its spread over the database, then weighted.
        const std::size_t dimensions = database.dimensions;
        database.offsets.assign(dimensions, 0.0f);
        database.scales.assign(dimensions, 1.0f);
        std::size_t first = 0;
        for (const motion_feature& feature : source.features)
        {
            const std::size_t count = motion_feature_dimensions(feature.kind);
            double variance = 0.0;
            for (std::size_t d = first; d < first + count; ++d)
            {
                double mean = 0.0;
                for (std::size_t frame = 0; frame < frames; ++frame)
                {
                    mean += static_cast<double>(raw[frame * dimensions + d]);
                }
                mean /= static_cast<double>(frames);
                double spread = 0.0;
                for (std::size_t frame = 0; frame < frames; ++frame)
                {
                    const double difference = static_cast<double>(raw[frame * dimensions + d]) - mean;
                    spread += difference * difference;
                }
                variance += spread / static_cast<double>(frames);
                database.offsets[d] = static_cast<float>(mean);
            }
            const double deviation = std::sqrt(variance / static_cast<double>(count));
            const float scale = feature.weight / static_cast<float>(std::max(deviation, 1e-6));
            for (std::size_t d = first; d < first + count; ++d)
            {
                database.scales[d] = scale;
            }
            first += count;
        }
        database.values.resize(raw.size());
        for (std::size_t i = 0; i < raw.size(); ++i)
        {
            const std::size_t d = i % dimensions;
            database.values[i] = (raw[i] - database.offsets[d]) * database.scales[d];
        }

        // Runs within each clip, and their boxes.
        for (const motion_database_clip& clip : database.clips)
        {
            for (std::uint32_t start = 0; start < clip.frame_count; start += motion_database::run_length)
            {
                const std::uint32_t count = std::min(motion_database::run_length, clip.frame_count - start);
                const std::size_t first_frame = clip.first_frame + start;
                database.run_starts.push_back(static_cast<std::uint32_t>(first_frame));
                database.run_counts.push_back(count);
                for (std::size_t d = 0; d < dimensions; ++d)
                {
                    float low = std::numeric_limits<float>::max();
                    float high = std::numeric_limits<float>::lowest();
                    for (std::size_t frame = first_frame; frame < first_frame + count; ++frame)
                    {
                        low = std::min(low, database.values[frame * dimensions + d]);
                        high = std::max(high, database.values[frame * dimensions + d]);
                    }
                    database.run_min.push_back(low);
                    database.run_max.push_back(high);
                }
            }
        }
        return database;
    }

    std::vector<std::byte> write_motion_database(const motion_database& database)
    {
        byte_writer out;
        out.raw(k_magic.data(), k_magic.size());
        out.u32(k_format_version);
        out.f32(database.sample_rate);
        out.text(database.root);
        for (const math::vec3& axis : {database.up, database.forward})
        {
            out.f32(axis.x);
            out.f32(axis.y);
            out.f32(axis.z);
        }
        out.u32(static_cast<std::uint32_t>(database.dimensions));
        out.u32(static_cast<std::uint32_t>(database.features.size()));
        for (const motion_feature& feature : database.features)
        {
            out.u32(static_cast<std::uint32_t>(feature.kind));
            out.text(feature.joint);
            out.f32(feature.time);
            out.f32(feature.weight);
        }
        out.u32(static_cast<std::uint32_t>(database.tags.size()));
        for (const std::string& tag : database.tags)
        {
            out.text(tag);
        }
        out.floats(database.offsets);
        out.floats(database.scales);
        out.u32(static_cast<std::uint32_t>(database.clips.size()));
        for (const motion_database_clip& clip : database.clips)
        {
            out.text(clip.animation);
            out.f32(clip.start);
            out.f32(clip.end);
            out.u32((clip.loop ? 1u : 0u) | (clip.mirrored ? 2u : 0u));
            out.u32(clip.tags);
            out.u32(clip.first_frame);
            out.u32(clip.frame_count);
        }
        out.words(database.frame_clips);
        out.floats(database.frame_times);
        out.floats(database.values);
        out.words(database.run_starts);
        out.words(database.run_counts);
        out.floats(database.run_min);
        out.floats(database.run_max);
        return std::move(out.bytes);
    }

    std::optional<motion_database> read_motion_database(std::span<const std::byte> bytes, std::string* error)
    {
        byte_reader in{bytes};
        std::array<char, 4> magic{};
        if (!in.take(magic.data(), magic.size()) || magic != k_magic)
        {
            fail(error, "not a motion database");
            return std::nullopt;
        }
        if (in.u32() != k_format_version)
        {
            fail(error, "a motion database of another format version");
            return std::nullopt;
        }
        motion_database database;
        database.sample_rate = in.f32();
        database.root = in.text();
        for (math::vec3* axis : {&database.up, &database.forward})
        {
            axis->x = in.f32();
            axis->y = in.f32();
            axis->z = in.f32();
        }
        database.dimensions = in.u32();
        database.features.resize(in.count(16));
        for (motion_feature& feature : database.features)
        {
            const std::uint32_t kind = in.u32();
            if (kind > static_cast<std::uint32_t>(motion_feature_kind::trajectory_facing))
            {
                in.ok = false;
                break;
            }
            feature.kind = static_cast<motion_feature_kind>(kind);
            feature.joint = in.text();
            feature.time = in.f32();
            feature.weight = in.f32();
        }
        database.tags.resize(in.count(4));
        for (std::string& tag : database.tags)
        {
            tag = in.text();
        }
        database.offsets = in.floats();
        database.scales = in.floats();
        database.clips.resize(in.count(28));
        for (motion_database_clip& clip : database.clips)
        {
            clip.animation = in.text();
            clip.start = in.f32();
            clip.end = in.f32();
            const std::uint32_t flags = in.u32();
            clip.loop = (flags & 1u) != 0;
            clip.mirrored = (flags & 2u) != 0;
            clip.tags = in.u32();
            clip.first_frame = in.u32();
            clip.frame_count = in.u32();
        }
        database.frame_clips = in.words();
        database.frame_times = in.floats();
        database.values = in.floats();
        database.run_starts = in.words();
        database.run_counts = in.words();
        database.run_min = in.floats();
        database.run_max = in.floats();

        // Every size must agree with the others, and every index stay in range.
        const std::size_t frames = database.frame_times.size();
        const std::size_t runs = database.run_starts.size();
        bool consistent = in.ok && in.at == bytes.size() && database.offsets.size() == database.dimensions &&
                          database.scales.size() == database.dimensions && database.frame_clips.size() == frames &&
                          database.values.size() == frames * database.dimensions &&
                          database.run_counts.size() == runs && database.run_min.size() == runs * database.dimensions &&
                          database.run_max.size() == runs * database.dimensions;
        std::size_t dimensions = 0;
        for (const motion_feature& feature : database.features)
        {
            dimensions += motion_feature_dimensions(feature.kind);
        }
        consistent = consistent && dimensions == database.dimensions;
        for (std::size_t frame = 0; consistent && frame < frames; ++frame)
        {
            consistent = database.frame_clips[frame] < database.clips.size();
        }
        for (std::size_t run = 0; consistent && run < runs; ++run)
        {
            consistent = database.run_starts[run] + static_cast<std::size_t>(database.run_counts[run]) <= frames;
        }
        for (const motion_database_clip& clip : database.clips)
        {
            consistent = consistent && clip.first_frame + static_cast<std::size_t>(clip.frame_count) <= frames;
        }
        if (!consistent)
        {
            fail(error, "a motion database cut short or of sizes that do not agree");
            return std::nullopt;
        }
        return database;
    }

    void normalize_motion_query(const motion_database& database, std::span<const float> raw, std::vector<float>& out)
    {
        out.assign(database.dimensions, 0.0f);
        for (std::size_t d = 0; d < database.dimensions && d < raw.size(); ++d)
        {
            out[d] = (raw[d] - database.offsets[d]) * database.scales[d];
        }
    }

    void motion_frame_features(const motion_database& database, std::size_t frame, std::vector<float>& out)
    {
        out.assign(database.dimensions, 0.0f);
        if (frame >= database.frame_count())
        {
            return;
        }
        const float* values = database.values.data() + frame * database.dimensions;
        for (std::size_t d = 0; d < database.dimensions; ++d)
        {
            out[d] =
                database.scales[d] != 0.0f ? values[d] / database.scales[d] + database.offsets[d] : database.offsets[d];
        }
    }

    motion_match search_motion_database(const motion_database& database, const motion_search& search)
    {
        motion_match best;
        if (!query_fits(database, search))
        {
            return best;
        }
        float best_cost = std::numeric_limits<float>::infinity();
        const std::size_t dimensions = database.dimensions;
        for (std::size_t run = 0; run < database.run_starts.size(); ++run)
        {
            const std::size_t start = database.run_starts[run];
            const std::size_t count = database.run_counts[run];
            if (!tags_pass(database, database.frame_clips[start], search))
            {
                continue;
            }
            // The least any frame of the run can cost: its box's distance from the query.
            const bool holds_continuing = search.continuing >= start && search.continuing < start + count;
            float bound = holds_continuing ? 0.0f : search.switch_cost;
            const float* low = database.run_min.data() + run * dimensions;
            const float* high = database.run_max.data() + run * dimensions;
            for (std::size_t d = 0; d < dimensions && bound < best_cost; ++d)
            {
                const float q = search.query[d];
                const float outside = q < low[d] ? low[d] - q : (q > high[d] ? q - high[d] : 0.0f);
                bound += outside * outside;
            }
            if (bound >= best_cost)
            {
                continue;
            }
            for (std::size_t frame = start; frame < start + count; ++frame)
            {
                const float cost = frame_cost(database, search, frame, best_cost);
                if (cost < best_cost)
                {
                    best_cost = cost;
                    best.frame = frame;
                    best.cost = cost;
                }
            }
        }
        return best;
    }

    motion_match scan_motion_database(const motion_database& database, const motion_search& search)
    {
        motion_match best;
        if (!query_fits(database, search))
        {
            return best;
        }
        float best_cost = std::numeric_limits<float>::infinity();
        for (std::size_t frame = 0; frame < database.frame_count(); ++frame)
        {
            if (!tags_pass(database, database.frame_clips[frame], search))
            {
                continue;
            }
            const float cost = frame_cost(database, search, frame, std::numeric_limits<float>::infinity());
            if (cost < best_cost)
            {
                best_cost = cost;
                best.frame = frame;
                best.cost = cost;
            }
        }
        return best;
    }
} // namespace assets
