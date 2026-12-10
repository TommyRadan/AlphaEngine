// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "physics"

#include <runtime/components/ragdoll_component.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include <core/log.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace runtime
{
    namespace math = core::math;

    struct ragdoll_component::impl
    {
        physics::ragdoll_state state;
        std::shared_ptr<const physics::ragdoll_asset> asset;

        // What the definition was resolved from; a change of either
        // resolves it again.
        const physics::ragdoll_asset* resolved_asset{nullptr};
        const animation::skeleton* resolved_skeleton{nullptr};

        // A blend back to the animation: the parts' world poses it starts
        // from, its weight after the latest step and the one before, and
        // how long it lasts.
        std::vector<physics::ragdoll_part_pose> snapshot;
        float weight{0.0f};
        float previous_weight{0.0f};
        float blend_seconds{0.0f};

        // Scratch, kept to avoid allocating every step.
        std::vector<math::mat4> model;
        std::vector<std::size_t> joints;
        std::vector<math::trs> poses;

        bool has_bodies() const noexcept
        {
            return state.simulated && state.definition != nullptr &&
                   state.current.size() == state.definition->parts.size() &&
                   state.previous.size() == state.current.size();
        }
    };

    namespace
    {
        // The uniform scale of @p matrix: the length of its first axis.
        float scale_of(const math::mat4& matrix) noexcept
        {
            const float scale = math::length(math::vec3{matrix.m[0], matrix.m[1], matrix.m[2]});
            return std::isfinite(scale) && scale > 0.0f ? scale : 1.0f;
        }

        // The world pose of @p model (a joint's model-space matrix) under @p model_to_world, without its scale:
        // the position in doubles, the rotation from the matrix about it.
        physics::ragdoll_part_pose world_pose(const math::dmat4& model_to_world, const math::mat4& model)
        {
            const math::dmat4 world = model_to_world * model;
            const math::dvec3 position = math::get_translation(world);
            const math::trs pose = math::to_trs(math::relative_to(world, position));
            return physics::ragdoll_part_pose{position, math::normalize(pose.rotation)};
        }

        // The model-space pose under @p world_to_model of a body at @p pose.
        math::trs model_pose(const math::dmat4& world_to_model, const physics::ragdoll_part_pose& pose)
        {
            const math::dmat4 world = math::translate(pose.position) * math::to_mat4(pose.rotation);
            math::trs local = math::to_trs(math::mat4{world_to_model * world});
            local.rotation = math::normalize(local.rotation);
            return local;
        }

        physics::ragdoll_part_pose
        mix_poses(const physics::ragdoll_part_pose& from, const physics::ragdoll_part_pose& to, float t)
        {
            return physics::ragdoll_part_pose{math::lerp(from.position, to.position, static_cast<double>(t)),
                                              math::nlerp(from.rotation, to.rotation, t)};
        }

        // @p v across the ground: without its world-up (+Z) part.
        math::vec3 across_ground(const math::vec3& v) noexcept
        {
            return math::vec3{v.x, v.y, 0.0f};
        }

        // The rotation taking the orthonormal basis (forward, up) to (to_forward, to_up).
        math::quat basis_rotation(const math::vec3& forward,
                                  const math::vec3& up,
                                  const math::vec3& to_forward,
                                  const math::vec3& to_up)
        {
            const math::quat from = math::quat_from_basis(forward, up, math::cross(forward, up));
            const math::quat to = math::quat_from_basis(to_forward, to_up, math::cross(to_forward, to_up));
            return math::normalize(to * math::inverse(from));
        }

        // The model's forward axis made perpendicular to its up axis, or any perpendicular when they are parallel.
        math::vec3 forward_across(const math::vec3& forward, const math::vec3& up) noexcept
        {
            const math::vec3 across = forward - up * math::dot(forward, up);
            const float length = math::length(across);
            if (length > 1.0e-4f)
            {
                return across / length;
            }
            const math::vec3 other =
                std::abs(up.x) < 0.9f ? math::vec3{1.0f, 0.0f, 0.0f} : math::vec3{0.0f, 1.0f, 0.0f};
            return math::normalize(math::cross(up, math::cross(other, up)));
        }
    } // namespace

    ragdoll_component::ragdoll_component() : m_impl{std::make_unique<impl>()} {}

    ragdoll_component::ragdoll_component(std::shared_ptr<const physics::ragdoll_asset> asset) : ragdoll_component()
    {
        m_impl->asset = std::move(asset);
    }

    ragdoll_component::~ragdoll_component()
    {
        release();
    }

    ragdoll_component::ragdoll_component(ragdoll_component&& other) noexcept = default;

    ragdoll_component& ragdoll_component::operator=(ragdoll_component&& other) noexcept
    {
        if (this != &other)
        {
            release();
            m_impl = std::move(other.m_impl);
        }
        return *this;
    }

    void ragdoll_component::release()
    {
        // on_destroy has normally unregistered already; this covers a
        // component dropped without it.
        if (m_impl != nullptr && m_impl->state.attached != nullptr)
        {
            m_impl->state.attached->detach(m_impl->state);
        }
    }

    ragdoll_component::impl& ragdoll_component::state()
    {
        if (m_impl == nullptr)
        {
            m_impl = std::make_unique<impl>();
        }
        return *m_impl;
    }

    const ragdoll_component::impl* ragdoll_component::state_or_null() const
    {
        return m_impl.get();
    }

    void ragdoll_component::on_attach(node& owner)
    {
        const engine_services* services = services_of(owner);
        physics::world* world = services != nullptr ? services->physics : nullptr;
        if (world == nullptr)
        {
            LOG_WRN("runtime::ragdoll_component: the engine has no physics world; the ragdoll is not built");
            return;
        }
        world->attach(owner, state().state);
    }

    void ragdoll_component::on_destroy()
    {
        release();
    }

    void ragdoll_component::on_active_changed(node& /*owner*/, bool active)
    {
        physics::ragdoll_state& current = state().state;
        current.active = active;
        if (current.attached != nullptr)
        {
            current.attached->refresh_active(current);
        }
    }

    std::shared_ptr<const physics::ragdoll_asset> ragdoll_component::ragdoll() const
    {
        const impl* current = state_or_null();
        return current != nullptr ? current->asset : nullptr;
    }

    void ragdoll_component::set_ragdoll(std::shared_ptr<const physics::ragdoll_asset> asset)
    {
        state().asset = std::move(asset);
    }

    physics::ragdoll_settings ragdoll_component::settings() const
    {
        const impl* current = state_or_null();
        return current != nullptr ? current->state.settings : physics::ragdoll_settings{};
    }

    void ragdoll_component::set_settings(const physics::ragdoll_settings& settings)
    {
        set_mode(settings.mode);
        state().state.settings = settings;
    }

    physics::ragdoll_mode ragdoll_component::mode() const
    {
        return settings().mode;
    }

    void ragdoll_component::set_mode(physics::ragdoll_mode mode, float blend_seconds)
    {
        impl& current = state();
        physics::ragdoll_state& ragdoll = current.state;
        const physics::ragdoll_mode before = ragdoll.settings.mode;
        ragdoll.settings.mode = mode;
        if (mode != physics::ragdoll_mode::kinematic)
        {
            // Limp or powered, the bodies pose the model; they start where
            // the blend had put them, so nothing jumps.
            current.weight = 0.0f;
            current.previous_weight = 0.0f;
            current.snapshot.clear();
            return;
        }
        if (before == physics::ragdoll_mode::kinematic || !current.has_bodies())
        {
            return;
        }
        if (blend_seconds > 0.0f && std::isfinite(blend_seconds))
        {
            current.snapshot = ragdoll.current;
            current.weight = 1.0f;
            current.previous_weight = 1.0f;
            current.blend_seconds = blend_seconds;
        }
        else
        {
            current.snapshot.clear();
            current.weight = 0.0f;
            current.previous_weight = 0.0f;
            ragdoll.teleport_requested = true;
        }
    }

    bool ragdoll_component::pinned() const
    {
        return settings().pinned;
    }

    void ragdoll_component::set_pinned(bool pinned)
    {
        state().state.settings.pinned = pinned;
    }

    float ragdoll_component::motor_frequency() const
    {
        return settings().motor_frequency;
    }

    void ragdoll_component::set_motor_frequency(float frequency)
    {
        state().state.settings.motor_frequency = frequency;
    }

    float ragdoll_component::motor_damping() const
    {
        return settings().motor_damping;
    }

    void ragdoll_component::set_motor_damping(float damping)
    {
        state().state.settings.motor_damping = damping;
    }

    float ragdoll_component::motor_max_torque() const
    {
        return settings().motor_max_torque;
    }

    void ragdoll_component::set_motor_max_torque(float torque)
    {
        state().state.settings.motor_max_torque = torque;
    }

    std::uint32_t ragdoll_component::layer() const
    {
        return settings().layer;
    }

    void ragdoll_component::set_layer(std::uint32_t layer)
    {
        state().state.settings.layer = layer;
    }

    void ragdoll_component::add_impulse(const core::math::vec3& impulse)
    {
        state().state.impulses.push_back(physics::ragdoll_impulse{impulse, {}, false});
    }

    void ragdoll_component::add_impulse_at(const core::math::vec3& impulse, const core::math::dvec3& point)
    {
        state().state.impulses.push_back(physics::ragdoll_impulse{impulse, point, true});
    }

    void ragdoll_component::set_velocity(const core::math::vec3& velocity)
    {
        physics::ragdoll_state& ragdoll = state().state;
        ragdoll.velocity_set = true;
        ragdoll.velocity = velocity;
    }

    bool ragdoll_component::recover(float blend_seconds)
    {
        impl* current = m_impl.get();
        if (current == nullptr || !current->has_bodies() ||
            current->state.settings.mode == physics::ragdoll_mode::kinematic)
        {
            return false;
        }
        physics::ragdoll_state& ragdoll = current->state;
        node* owner = ragdoll.owner;
        animator_component* animator = owner != nullptr ? owner->get_component<animator_component>() : nullptr;
        if (animator == nullptr)
        {
            return false;
        }
        const physics::ragdoll_definition& definition = *ragdoll.definition;
        const physics::ragdoll_part_definition& root = definition.parts.front();

        // The node the model's frame comes from (animator_component::model_to_world).
        std::size_t top = root.joint;
        if (const std::shared_ptr<const animation::skeleton>& skeleton = animator->skeleton(); skeleton != nullptr)
        {
            const std::vector<animation::skeleton_joint>& joints = skeleton->joints();
            for (std::size_t depth = 0;
                 top < joints.size() && joints[top].parent != animation::no_joint && depth < joints.size();
                 ++depth)
            {
                top = joints[top].parent;
            }
        }
        node* bound = animator->bound_node(top);
        node* frame = bound != nullptr ? bound->parent() : owner;
        if (frame == nullptr)
        {
            return false;
        }

        // The model's frame as the root part lies: turned the way the
        // part is from its bind pose.
        const physics::ragdoll_part_pose& lying = ragdoll.current.front();
        const math::quat lying_frame = math::normalize(lying.rotation * math::inverse(root.bind_rotation));
        const math::vec3 up = definition.up;
        const math::vec3 forward = forward_across(definition.forward, up);
        const math::vec3 lying_up = lying_frame * up;
        const math::vec3 lying_forward = lying_frame * forward;

        // Facing the way its front faces across the ground; lying on its
        // back the way its feet point, on its front the way its head does.
        math::vec3 facing = across_ground(lying_forward);
        if (math::length(facing) < 0.5f)
        {
            facing = across_ground(lying_up) * (lying_forward.z > 0.0f ? -1.0f : 1.0f);
        }
        if (math::length(facing) < 1.0e-4f)
        {
            facing = math::vec3{1.0f, 0.0f, 0.0f};
        }
        facing = math::normalize(facing);
        const math::vec3 world_up{0.0f, 0.0f, 1.0f};
        const math::quat standing = basis_rotation(forward, up, facing, world_up);

        // On the ground under the root part, its bind position over it.
        const math::dmat4 model_to_world = animator->model_to_world(root.joint);
        const float scale = scale_of(math::mat4{model_to_world});
        const math::vec3 bind_offset = standing * (root.bind_position * scale);
        math::dvec3 origin = lying.position - bind_offset;
        origin.z = math::get_translation(model_to_world).z;
        const engine_services* services = services_of(*owner);
        if (const physics::world* world = services != nullptr ? services->physics : nullptr; world != nullptr)
        {
            const runtime::node* ignore[] = {owner, frame};
            const float reach = 3.0f * scale;
            const std::optional<physics::raycast_hit> ground =
                world->raycast(math::dray{lying.position + world_up * (0.5f * scale), -world_up},
                               reach,
                               false,
                               physics::world::all_layers,
                               ignore);
            if (ground)
            {
                origin.z = ground->point.z;
            }
        }

        // The frame node's new world matrix, keeping what lies between it
        // and the model's frame (a binding's turn of the up axis).
        const math::dmat4 frame_world = frame->world_matrix();
        const math::dmat4 between = math::inverse(frame_world) * model_to_world;
        const math::dmat4 wanted =
            math::translate(origin) * math::to_mat4(standing) * math::scale(math::vec3{scale, scale, scale});
        const math::dmat4 frame_wanted = wanted * math::inverse(between);
        const node* frame_parent = frame->parent();
        const math::dmat4 local =
            frame_parent != nullptr ? math::inverse(frame_parent->world_matrix()) * frame_wanted : frame_wanted;
        const math::dvec3 placed_position = math::get_translation(local);
        const math::trs placed = math::to_trs(math::relative_to(local, placed_position));
        frame->transform.set_position(placed_position);
        frame->transform.set_quaternion(math::normalize(placed.rotation));

        set_mode(physics::ragdoll_mode::kinematic, blend_seconds);
        return true;
    }

    const physics::ragdoll_definition* ragdoll_component::definition() const
    {
        const impl* current = state_or_null();
        return current != nullptr ? current->state.definition.get() : nullptr;
    }

    bool ragdoll_component::is_simulated() const
    {
        const impl* current = state_or_null();
        return current != nullptr && current->state.simulated;
    }

    bool ragdoll_component::is_sleeping() const
    {
        const impl* current = state_or_null();
        return current != nullptr && current->state.sleeping;
    }

    float ragdoll_component::speed() const
    {
        const impl* current = state_or_null();
        return current != nullptr ? current->state.speed : 0.0f;
    }

    float ragdoll_component::blend() const
    {
        const impl* current = state_or_null();
        if (current == nullptr)
        {
            return 0.0f;
        }
        if (current->state.settings.mode != physics::ragdoll_mode::kinematic)
        {
            return current->has_bodies() ? 1.0f : 0.0f;
        }
        return current->weight;
    }

    std::optional<core::math::dvec3> ragdoll_component::part_position(std::string_view joint) const
    {
        const impl* current = state_or_null();
        if (current == nullptr || !current->has_bodies())
        {
            return std::nullopt;
        }
        const std::vector<physics::ragdoll_part_definition>& parts = current->state.definition->parts;
        for (std::size_t i = 0; i < parts.size(); ++i)
        {
            if (parts[i].joint_name == joint)
            {
                return current->state.current[i].position;
            }
        }
        return std::nullopt;
    }

    physics::listener_id ragdoll_component::on_collision(physics::collision_listener listener)
    {
        return state().state.listeners.add_collision(std::move(listener));
    }

    physics::listener_id ragdoll_component::on_trigger(physics::trigger_listener listener)
    {
        return state().state.listeners.add_trigger(std::move(listener));
    }

    bool ragdoll_component::remove_listener(physics::listener_id id)
    {
        return state().state.listeners.remove(id);
    }

    void ragdoll_component::drive(node& owner, float step_seconds)
    {
        impl& current = state();
        physics::ragdoll_state& ragdoll = current.state;
        animator_component* animator = owner.get_component<animator_component>();
        const std::shared_ptr<const animation::skeleton>* skeleton =
            animator != nullptr ? &animator->skeleton() : nullptr;
        if (current.asset == nullptr || skeleton == nullptr || *skeleton == nullptr)
        {
            ragdoll.definition.reset();
            ragdoll.targets.clear();
            current.resolved_asset = nullptr;
            current.resolved_skeleton = nullptr;
            return;
        }
        if (current.resolved_asset != current.asset.get() || current.resolved_skeleton != skeleton->get())
        {
            current.resolved_asset = current.asset.get();
            current.resolved_skeleton = skeleton->get();
            std::string error;
            std::optional<physics::ragdoll_definition> resolved =
                physics::resolve_ragdoll(current.asset->settings, **skeleton, &error);
            if (resolved)
            {
                ragdoll.definition = std::make_shared<const physics::ragdoll_definition>(std::move(*resolved));
            }
            else
            {
                LOG_ERR("runtime::ragdoll_component: ragdoll '%s' does not fit the skeleton of '%s': %s",
                        current.asset->key.empty() ? "(made in code)" : current.asset->key.c_str(),
                        owner.name().c_str(),
                        error.c_str());
                ragdoll.definition.reset();
            }
            current.snapshot.clear();
            current.weight = 0.0f;
            current.previous_weight = 0.0f;
        }
        if (ragdoll.definition == nullptr)
        {
            ragdoll.targets.clear();
            return;
        }
        const physics::ragdoll_definition& definition = *ragdoll.definition;
        const std::size_t count = definition.parts.size();

        animator->animated_model_pose(current.model);
        if (current.model.size() != definition.joint_count)
        {
            ragdoll.targets.clear();
            return;
        }
        const math::dmat4 model_to_world = animator->model_to_world(definition.parts.front().joint);
        ragdoll.scale = scale_of(math::mat4{model_to_world});

        // The blend back to the animation runs on game time, one step at a time.
        current.previous_weight = current.weight;
        if (current.weight > 0.0f)
        {
            current.weight = current.blend_seconds > 0.0f
                                 ? std::max(current.weight - step_seconds / current.blend_seconds, 0.0f)
                                 : 0.0f;
        }
        else if (current.previous_weight <= 0.0f)
        {
            current.snapshot.clear();
        }
        const bool blending = current.weight > 0.0f && current.snapshot.size() == count;

        ragdoll.targets.resize(count);
        ragdoll.part_nodes.resize(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            const std::size_t joint = definition.parts[i].joint;
            const physics::ragdoll_part_pose animated = world_pose(model_to_world, current.model[joint]);
            ragdoll.targets[i] = blending ? mix_poses(animated, current.snapshot[i], current.weight) : animated;
            node* part_node = animator->bound_node(joint);
            ragdoll.part_nodes[i] = part_node != nullptr ? part_node->handle() : node_handle{};
        }
    }

    void ragdoll_component::pose(node& owner, float alpha)
    {
        impl* current = m_impl.get();
        animator_component* animator = owner.get_component<animator_component>();
        if (current == nullptr || animator == nullptr)
        {
            return;
        }
        const physics::ragdoll_state& ragdoll = current->state;
        const physics::ragdoll_definition* definition = ragdoll.definition.get();
        const bool bodies = current->has_bodies() && ragdoll.settings.mode != physics::ragdoll_mode::kinematic;
        const bool blending = definition != nullptr && current->snapshot.size() == definition->parts.size() &&
                              (current->weight > 0.0f || current->previous_weight > 0.0f);
        if (!bodies && !blending)
        {
            if (animator->has_pose_override())
            {
                animator->clear_pose_override();
            }
            return;
        }
        const std::size_t count = definition->parts.size();
        const math::dmat4 world_to_model = math::inverse(animator->model_to_world(definition->parts.front().joint));
        current->joints.resize(count);
        current->poses.resize(count);
        const float t = std::clamp(alpha, 0.0f, 1.0f);
        for (std::size_t i = 0; i < count; ++i)
        {
            current->joints[i] = definition->parts[i].joint;
            const physics::ragdoll_part_pose pose =
                bodies ? mix_poses(ragdoll.previous[i], ragdoll.current[i], t) : current->snapshot[i];
            current->poses[i] = model_pose(world_to_model, pose);
        }
        const float weight =
            bodies ? 1.0f : current->previous_weight + (current->weight - current->previous_weight) * t;
        animator->set_pose_override(current->joints, current->poses, weight);
    }

    void drive_ragdolls(scene_manager& scenes, double step_seconds)
    {
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scenes.scene_at(index).each_visited<ragdoll_component>(
                [step_seconds](node& owner, ragdoll_component& ragdoll)
                { ragdoll.drive(owner, static_cast<float>(step_seconds)); });
        }
    }

    void pose_ragdolls(scene_manager& scenes, double alpha)
    {
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scenes.scene_at(index).each_visited<ragdoll_component>([alpha](node& owner, ragdoll_component& ragdoll)
                                                                   { ragdoll.pose(owner, static_cast<float>(alpha)); });
        }
    }
} // namespace runtime
