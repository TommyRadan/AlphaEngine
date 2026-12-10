// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "animation"

#include <runtime/animation/motion_matching.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <assets/asset_database.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/humanoid_rig.hpp>
#include <assets/model_animation.hpp>
#include <core/guid.hpp>
#include <core/job_pool.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

namespace math = core::math;

namespace runtime::animation
{
    namespace
    {
        constexpr float pi = 3.14159265358979f;

        struct database_cache
        {
            std::mutex mutex;
            std::unordered_map<std::string, std::weak_ptr<motion_database_asset>> loaded;
        };

        database_cache& loaded_databases()
        {
            static database_cache cache;
            return cache;
        }

        // The angle @p to, unwrapped to within half a turn of @p from.
        float nearest_angle(float from, float to) noexcept
        {
            const float difference = std::remainder(to - from, 2.0f * pi);
            return from + difference;
        }

        // The database the source at @p path describes, built from the model it names.
        std::shared_ptr<const assets::motion_database> build_from_source(const std::string& path,
                                                                         const assets::asset_database* database)
        {
            std::string text;
            std::string error;
            if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &error))
            {
                LOG_ERR("motion database: could not read '%s': %s", path.c_str(), error.c_str());
                return nullptr;
            }
            const std::optional<assets::motion_database_source> source =
                assets::parse_motion_database_source(text, path, &error);
            if (!source)
            {
                LOG_ERR("motion database: '%s' is not a motion database: %s", path.c_str(), error.c_str());
                return nullptr;
            }
            const assets::asset_record* model = nullptr;
            if (database != nullptr)
            {
                const std::optional<core::guid> id = core::guid::parse(source->model);
                model = id.has_value() ? database->find(*id) : database->find(std::string_view{source->model});
            }
            std::string model_path = source->model;
            std::optional<assets::model_animation_settings> settings = assets::model_animation_settings{};
            if (model != nullptr)
            {
                model_path = model->path;
                settings = assets::read_model_animation_settings(model->settings, error);
                if (!settings)
                {
                    LOG_ERR("motion database: '%s': the animation settings of '%s' are malformed: %s",
                            path.c_str(),
                            model_path.c_str(),
                            error.c_str());
                    return nullptr;
                }
            }
            assets::gltf_document document = assets::import_gltf(core::os::utf8_path(model_path));
            assets::apply_humanoid_rig(document, *settings);
            std::optional<assets::motion_database> built = assets::build_motion_database(*source, document, &error);
            if (!built)
            {
                LOG_ERR("motion database: '%s' could not be built: %s", path.c_str(), error.c_str());
                return nullptr;
            }
            LOG_INF("motion database: built '%s', %zu frames", path.c_str(), built->frame_count());
            return std::make_shared<const assets::motion_database>(std::move(*built));
        }

        // The joint on the other side of @p name in @p skeleton, by the marks
        // a side's joints carry; no_joint when none names it.
        std::size_t named_counterpart(const skeleton& skeleton, const std::string& name)
        {
            static constexpr std::array<std::pair<std::string_view, std::string_view>, 6> suffixes{{
                {".L", ".R"},
                {"_L", "_R"},
                {".l", ".r"},
                {"_l", "_r"},
                {"Left", "Right"},
                {"left", "right"},
            }};
            const auto try_name = [&skeleton](const std::string& candidate)
            { return candidate.empty() ? no_joint : skeleton.find_joint(candidate); };
            for (const auto& [left, right] : suffixes)
            {
                for (const auto& [from, to] : {std::pair{left, right}, std::pair{right, left}})
                {
                    if (name.size() > from.size() && name.ends_with(from))
                    {
                        const std::size_t found = try_name(name.substr(0, name.size() - from.size()) + std::string{to});
                        if (found != no_joint)
                        {
                            return found;
                        }
                    }
                }
            }
            for (const auto& [from, to] : {std::pair<std::string_view, std::string_view>{"Left", "Right"},
                                           std::pair<std::string_view, std::string_view>{"Right", "Left"},
                                           std::pair<std::string_view, std::string_view>{"left", "right"},
                                           std::pair<std::string_view, std::string_view>{"right", "left"}})
            {
                if (const std::size_t at = name.find(from); at != std::string::npos)
                {
                    std::string candidate = name;
                    candidate.replace(at, from.size(), to);
                    if (const std::size_t found = try_name(candidate); found != no_joint)
                    {
                        return found;
                    }
                }
            }
            return no_joint;
        }
    } // namespace

    bool motion_database_asset::done() const
    {
        const std::lock_guard lock{m_mutex};
        return m_done;
    }

    std::shared_ptr<const assets::motion_database> motion_database_asset::database() const
    {
        const std::lock_guard lock{m_mutex};
        return m_database;
    }

    void motion_database_asset::finish(std::shared_ptr<const assets::motion_database> database)
    {
        const std::lock_guard lock{m_mutex};
        m_database = std::move(database);
        m_done = true;
    }

    std::shared_ptr<const motion_database_asset>
    load_motion_database(const std::string& reference, const assets::asset_database* database, core::job_pool* jobs)
    {
        database_cache& cache = loaded_databases();
        {
            const std::lock_guard lock{cache.mutex};
            std::erase_if(cache.loaded, [](const auto& entry) { return entry.second.expired(); });
            if (const auto found = cache.loaded.find(reference); found != cache.loaded.end())
            {
                if (std::shared_ptr<motion_database_asset> held = found->second.lock())
                {
                    return held;
                }
            }
        }
        auto asset = std::make_shared<motion_database_asset>();
        asset->reference = reference;
        {
            const std::lock_guard lock{cache.mutex};
            cache.loaded[reference] = asset;
        }

        std::string path = reference;
        if (const std::optional<core::guid> id = core::guid::parse(reference); id.has_value())
        {
            const assets::asset_record* record = database != nullptr ? database->find(*id) : nullptr;
            if (record == nullptr)
            {
                LOG_ERR("motion database: no asset has the GUID %s", reference.c_str());
                asset->finish(nullptr);
                return asset;
            }
            path = record->path;
        }

        // In cooked content the source is gone and its cooked table stands in.
        const std::optional<std::string> cooked = database != nullptr ? database->cooked_path_of(path) : std::nullopt;
        if (cooked.has_value())
        {
            std::vector<std::byte> bytes;
            std::string error;
            std::optional<assets::motion_database> table;
            if (core::default_vfs().read_file(core::os::utf8_path(*cooked), bytes, &error))
            {
                table = assets::read_motion_database(bytes, &error);
            }
            if (!table)
            {
                LOG_ERR("motion database: could not read '%s': %s", cooked->c_str(), error.c_str());
                asset->finish(nullptr);
                return asset;
            }
            asset->finish(std::make_shared<const assets::motion_database>(std::move(*table)));
            return asset;
        }

        // A loose source is built from its model: on the job pool, where there is one.
        auto build = [asset, path, database] { asset->finish(build_from_source(path, database)); };
        if (jobs != nullptr)
        {
            jobs->dispatch(std::move(build));
        }
        else
        {
            build();
        }
        return asset;
    }

    motion_trajectory_point sample_trajectory(std::span<const motion_trajectory_point> points, float time)
    {
        motion_trajectory_point out;
        out.time = time;
        if (points.empty())
        {
            return out;
        }
        motion_trajectory_point before;
        const motion_trajectory_point* after = nullptr;
        for (const motion_trajectory_point& point : points)
        {
            if (point.time >= time)
            {
                after = &point;
                break;
            }
            before = point;
        }
        if (after == nullptr)
        {
            out.position = points.back().position;
            out.facing = points.back().facing;
            return out;
        }
        const float span = after->time - before.time;
        const float t = span > 1e-6f ? std::clamp((time - before.time) / span, 0.0f, 1.0f) : 1.0f;
        out.position = before.position + (after->position - before.position) * t;
        const math::vec2 facing = before.facing + (after->facing - before.facing) * t;
        const float length = std::sqrt(facing.x * facing.x + facing.y * facing.y);
        out.facing = length > 1e-6f ? facing / length : after->facing;
        return out;
    }

    float halflife_to_damping(float halflife) noexcept
    {
        // ln 2 * 4: half the gap closed in halflife seconds.
        constexpr float ln2_times_4 = 2.7725887f;
        return ln2_times_4 / std::max(halflife, 1e-5f);
    }

    void trajectory_spring::reset(const math::vec2& start_velocity, float start_yaw) noexcept
    {
        velocity = start_velocity;
        acceleration = math::vec2{0.0f, 0.0f};
        yaw = start_yaw;
        yaw_rate = 0.0f;
    }

    void trajectory_spring::update(const math::vec2& goal_velocity, float goal_yaw, float dt) noexcept
    {
        math::vec2 offset;
        float next_yaw = yaw;
        // The state at dt, the velocity and acceleration with it.
        const float y = halflife_to_damping(halflife) * 0.5f;
        const math::vec2 j0 = velocity - goal_velocity;
        const math::vec2 j1 = acceleration + j0 * y;
        const float eydt = std::exp(-y * dt);
        predict(goal_velocity, goal_yaw, dt, offset, next_yaw);
        velocity = (j0 + j1 * dt) * eydt + goal_velocity;
        acceleration = (acceleration - j1 * (y * dt)) * eydt;

        const float facing_y = halflife_to_damping(facing_halflife) * 0.5f;
        const float goal = nearest_angle(yaw, goal_yaw);
        const float k0 = yaw - goal;
        const float k1 = yaw_rate + k0 * facing_y;
        const float fydt = std::exp(-facing_y * dt);
        yaw_rate = (yaw_rate - k1 * facing_y * dt) * fydt;
        yaw = std::remainder(next_yaw, 2.0f * pi);
    }

    void trajectory_spring::predict(const math::vec2& goal_velocity,
                                    float goal_yaw,
                                    float time,
                                    math::vec2& offset,
                                    float& predicted_yaw) const noexcept
    {
        const float t = std::max(time, 0.0f);
        const float y = halflife_to_damping(halflife) * 0.5f;
        const math::vec2 j0 = velocity - goal_velocity;
        const math::vec2 j1 = acceleration + j0 * y;
        const float eydt = std::exp(-y * t);
        // The integral of the velocity's critically damped approach.
        offset = (j1 * (-1.0f / (y * y)) + (j0 * -1.0f - j1 * t) * (1.0f / y)) * eydt + j1 * (1.0f / (y * y)) +
                 j0 * (1.0f / y) + goal_velocity * t;

        const float facing_y = halflife_to_damping(facing_halflife) * 0.5f;
        const float goal = nearest_angle(yaw, goal_yaw);
        const float k0 = yaw - goal;
        const float k1 = yaw_rate + k0 * facing_y;
        predicted_yaw = (k0 + k1 * t) * std::exp(-facing_y * t) + goal;
    }

    math::quat mirror_rotation(const math::quat& q, const math::vec3& normal) noexcept
    {
        // A reflection turns the axis with it and the angle the other way.
        const math::vec3 v{q.x, q.y, q.z};
        const math::vec3 reflected = v - normal * (2.0f * math::dot(v, normal));
        return math::quat{q.w, -reflected.x, -reflected.y, -reflected.z};
    }

    pose_mirror::pose_mirror(const skeleton& skeleton, const math::vec3& across) : m_across{math::normalize(across)}
    {
        const std::vector<skeleton_joint>& joints = skeleton.joints();
        const std::size_t count = joints.size();
        m_counterparts.resize(count);
        m_parents.resize(count);
        for (std::size_t j = 0; j < count; ++j)
        {
            m_counterparts[j] = j;
            m_parents[j] = joints[j].parent;
        }
        // The humanoid rig's sides first, then the joints' names.
        const assets::humanoid_map& humanoid = skeleton.humanoid();
        for (std::size_t b = 0; b < assets::humanoid_bone_count; ++b)
        {
            const auto bone = static_cast<assets::humanoid_bone>(b);
            const std::string name{assets::humanoid_bone_name(bone)};
            std::string other;
            if (name.starts_with("left_"))
            {
                other = "right_" + name.substr(5);
            }
            else if (name.starts_with("right_"))
            {
                other = "left_" + name.substr(6);
            }
            const std::optional<assets::humanoid_bone> other_bone = assets::find_humanoid_bone(other);
            if (!other_bone.has_value())
            {
                continue;
            }
            const std::size_t joint = humanoid[bone];
            const std::size_t partner = humanoid[*other_bone];
            if (joint < count && partner < count)
            {
                m_counterparts[joint] = partner;
            }
        }
        for (std::size_t j = 0; j < count; ++j)
        {
            if (m_counterparts[j] != j)
            {
                continue;
            }
            if (const std::size_t partner = named_counterpart(skeleton, joints[j].name); partner != no_joint)
            {
                m_counterparts[j] = partner;
            }
        }
        m_order = skeleton.evaluation_order();
        m_bind_model.assign(count, math::quat{});
        for (const std::size_t j : m_order)
        {
            const std::size_t parent = m_parents[j];
            m_bind_model[j] = parent < count ? math::normalize(m_bind_model[parent] * joints[j].bind_pose.rotation)
                                             : joints[j].bind_pose.rotation;
        }
    }

    bool pose_mirror::is_valid() const noexcept
    {
        return !m_counterparts.empty();
    }

    const std::vector<std::size_t>& pose_mirror::counterparts() const noexcept
    {
        return m_counterparts;
    }

    void pose_mirror::apply(std::vector<math::trs>& pose) const
    {
        const std::size_t count = m_counterparts.size();
        if (pose.size() != count)
        {
            return;
        }
        // The pose in model space.
        m_rotation.assign(count, math::quat{});
        m_position.assign(count, math::vec3{0.0f, 0.0f, 0.0f});
        m_scale.assign(count, math::vec3{1.0f, 1.0f, 1.0f});
        for (const std::size_t j : m_order)
        {
            const std::size_t parent = m_parents[j];
            if (parent < count)
            {
                m_position[j] = m_position[parent] + m_rotation[parent] * (m_scale[parent] * pose[j].translation);
                m_rotation[j] = math::normalize(m_rotation[parent] * pose[j].rotation);
                m_scale[j] = m_scale[parent] * pose[j].scale;
            }
            else
            {
                m_position[j] = pose[j].translation;
                m_rotation[j] = pose[j].rotation;
                m_scale[j] = pose[j].scale;
            }
        }
        // Each joint as its counterpart, reflected: its turn from its bind
        // pose the reflection of the counterpart's.
        std::vector<math::quat> rotation(count);
        std::vector<math::vec3> position(count);
        for (std::size_t j = 0; j < count; ++j)
        {
            const std::size_t c = m_counterparts[j];
            const math::quat turn = m_rotation[c] * math::inverse(m_bind_model[c]);
            rotation[j] = math::normalize(mirror_rotation(turn, m_across) * m_bind_model[j]);
            position[j] = m_position[c] - m_across * (2.0f * math::dot(m_position[c], m_across));
        }
        // Back to local poses under the mirrored parents.
        std::vector<math::vec3> scale(count);
        for (std::size_t j = 0; j < count; ++j)
        {
            scale[j] = pose[m_counterparts[j]].scale;
        }
        for (const std::size_t j : m_order)
        {
            const std::size_t parent = m_parents[j];
            math::trs& local = pose[j];
            local.scale = scale[j];
            if (parent < count)
            {
                const math::quat to_parent = math::inverse(rotation[parent]);
                const math::vec3 parent_scale = m_scale[m_counterparts[parent]];
                const math::vec3 offset = to_parent * (position[j] - position[parent]);
                local.translation = math::vec3{parent_scale.x != 0.0f ? offset.x / parent_scale.x : 0.0f,
                                               parent_scale.y != 0.0f ? offset.y / parent_scale.y : 0.0f,
                                               parent_scale.z != 0.0f ? offset.z / parent_scale.z : 0.0f};
                local.rotation = math::normalize(to_parent * rotation[j]);
            }
            else
            {
                local.translation = position[j];
                local.rotation = rotation[j];
            }
        }
    }
} // namespace runtime::animation
