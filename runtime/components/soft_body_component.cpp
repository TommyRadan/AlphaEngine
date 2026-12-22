// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "physics"

#include <runtime/components/soft_body_component.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <assets/mesh_data.hpp>
#include <assets/mesh_generators.hpp>
#include <assets/tangent.hpp>
#include <assets/vertex.hpp>
#include <core/log.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <core/profiler.hpp>
#include <core/time.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_world.hpp>
#include <runtime/wind.hpp>

namespace runtime
{
    namespace
    {
        namespace math = core::math;

        // The drawn mesh's records, as the soft body was made from them: a
        // position, UV and normal per vertex, and the triangles.
        struct drawn_shape
        {
            std::vector<assets::vertex_position_uv_normal> vertices;
            std::vector<std::uint32_t> indices;
        };

        // The records of @p data as positions, UVs and normals, for the
        // formats that lead with them; nothing for any other.
        std::optional<drawn_shape> read_shape(const assets::mesh_data& data)
        {
            if (data.format != assets::vertex_format::position_uv_normal &&
                data.format != assets::vertex_format::position_uv_normal_tangent)
            {
                return std::nullopt;
            }
            const std::size_t stride = data.vertex_stride;
            if (stride < sizeof(assets::vertex_position_uv_normal) || data.indices.empty())
            {
                return std::nullopt;
            }
            drawn_shape shape;
            const std::size_t count = data.vertex_bytes.size() / stride;
            shape.vertices.resize(count);
            for (std::size_t i = 0; i < count; ++i)
            {
                // Both formats lay a position, a UV and a normal out first.
                std::memcpy(&shape.vertices[i], data.vertex_bytes.data() + i * stride, sizeof(shape.vertices[i]));
            }
            shape.indices = data.indices;
            return shape;
        }

        float axis_value(const math::vec3& v, physics::soft_body_pin pin)
        {
            switch (pin)
            {
            case physics::soft_body_pin::min_x:
            case physics::soft_body_pin::max_x:
                return v.x;
            case physics::soft_body_pin::min_y:
            case physics::soft_body_pin::max_y:
                return v.y;
            case physics::soft_body_pin::min_z:
            case physics::soft_body_pin::max_z:
            case physics::soft_body_pin::none:
                return v.z;
            }
            return v.z;
        }

        // Skins every particle of @p mesh wholly to joint 0: the pinned ones
        // held on it, the rest free to move up to @p reach metres from it,
        // in proportion to how far they lie from the pinned side towards the
        // other (all of them, with nothing pinned).
        void skin_to_one_joint(physics::soft_body_mesh& mesh, physics::soft_body_pin pin, float reach)
        {
            const std::size_t count = mesh.positions.size();
            mesh.skin_joints.assign(count, std::array<std::uint32_t, 4>{0, 0, 0, 0});
            mesh.skin_weights.assign(count, std::array<float, 4>{1.0f, 0.0f, 0.0f, 0.0f});
            mesh.max_distances.assign(count, reach);
            if (pin == physics::soft_body_pin::none || count == 0)
            {
                return;
            }
            float low = axis_value(mesh.positions.front(), pin);
            float high = low;
            for (const math::vec3& p : mesh.positions)
            {
                low = std::min(low, axis_value(p, pin));
                high = std::max(high, axis_value(p, pin));
            }
            const bool highest = pin == physics::soft_body_pin::max_x || pin == physics::soft_body_pin::max_y ||
                                 pin == physics::soft_body_pin::max_z;
            const float span = high - low;
            for (std::size_t i = 0; i < count; ++i)
            {
                const bool pinned = i < mesh.pinned.size() && mesh.pinned[i] != 0;
                const float from_pin =
                    highest ? high - axis_value(mesh.positions[i], pin) : axis_value(mesh.positions[i], pin) - low;
                mesh.max_distances[i] =
                    pinned || !(span > 0.0f) ? 0.0f : reach * std::clamp(from_pin / span, 0.0f, 1.0f);
            }
        }

        float pin_tolerance(const physics::soft_body_mesh& mesh)
        {
            if (mesh.positions.empty())
            {
                return 0.0f;
            }
            math::vec3 low = mesh.positions.front();
            math::vec3 high = low;
            for (const math::vec3& p : mesh.positions)
            {
                low = math::vec3{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
                high = math::vec3{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
            }
            return std::max(1.0e-5f, math::length(high - low) * 1.0e-3f);
        }
    } // namespace

    struct soft_body_component::impl
    {
        physics::soft_body_state state;
        physics::soft_body_pin pin{physics::soft_body_pin::none};

        // What the soft body was made from: the mesh component's geometry
        // key, its records and, for each record, the particle it became.
        std::string source_key;
        bool source_warned{false};
        drawn_shape shape;
        std::vector<std::uint32_t> particle_of;
        // The welded mesh before any side was pinned, kept so a new pin
        // re-pins it without welding again.
        std::shared_ptr<const physics::soft_body_mesh> unpinned;

        // A shape handed over in code, which the mesh component's does not
        // replace.
        bool from_code{false};

        // Skinning: the joint the body follows, how far its free edge may
        // swing, and, once bound, the joint's world matrix inverted and the
        // node's world matrix when it was bound, which take the mesh at rest
        // to the joint.
        std::string skin_joint;
        float skin_reach{0.5f};
        bool skin_bound{false};
        bool skin_warned{false};
        math::dmat4 joint_at_bind_inverse{};
        math::dmat4 owner_at_bind{};
        std::vector<math::mat4> pose;

        // The step and blend last drawn, to skip a sleeping body.
        std::uint64_t drawn_steps{0};
        bool drawn{false};

        // Makes the simulation mesh from the welded shape: the pinned side
        // pinned and, once bound to its joint, skinned to it.
        void apply_pin()
        {
            if (unpinned == nullptr)
            {
                return;
            }
            auto mesh = std::make_shared<physics::soft_body_mesh>(*unpinned);
            physics::pin_side(*mesh, pin, pin_tolerance(*mesh));
            if (skin_bound)
            {
                skin_to_one_joint(*mesh, pin, std::max(0.0f, skin_reach));
            }
            state.mesh = std::move(mesh);
        }

        // Welds @p shape into the particles of the simulation mesh.
        void take_shape(drawn_shape shape_in)
        {
            shape = std::move(shape_in);
            std::vector<math::vec3> positions(shape.vertices.size());
            std::transform(shape.vertices.begin(),
                           shape.vertices.end(),
                           positions.begin(),
                           [](const assets::vertex_position_uv_normal& v) { return v.pos; });
            physics::welded_mesh welded = physics::weld(positions, shape.indices);
            particle_of = std::move(welded.particle_of);
            unpinned = std::make_shared<physics::soft_body_mesh>(std::move(welded.mesh));
            apply_pin();
            drawn = false;
        }

        // The animator whose skeleton has the joint named @ref skin_joint
        // nearest above @p owner: on it or an ancestor, or on a child of one
        // of those (a model spawned from a glTF file keeps its animator on
        // its root joint's node, a child of the model's node), with that
        // joint; null when there is none.
        animator_component* find_animator(node& owner, std::size_t& joint) const
        {
            const auto with_joint = [this, &joint](node& candidate) -> animator_component*
            {
                animator_component* animator = candidate.get_component<animator_component>();
                if (animator == nullptr || animator->skeleton() == nullptr)
                {
                    return nullptr;
                }
                joint = animator->skeleton()->find_joint(skin_joint);
                return joint != animation::no_joint ? animator : nullptr;
            };
            for (node* at = &owner; at != nullptr; at = at->parent())
            {
                if (animator_component* animator = with_joint(*at))
                {
                    return animator;
                }
                for (node* child : at->children())
                {
                    if (animator_component* animator = with_joint(*child))
                    {
                        return animator;
                    }
                }
            }
            return nullptr;
        }

        // Before a step: hands the body its joint's matrix, binding it to
        // the joint where both are the first time.
        void skin(node& owner)
        {
            if (skin_joint.empty())
            {
                if (skin_bound)
                {
                    skin_bound = false;
                    state.joint_matrices.clear();
                    apply_pin();
                }
                return;
            }
            std::size_t joint = animation::no_joint;
            animator_component* animator = find_animator(owner, joint);
            if (animator == nullptr)
            {
                if (!skin_warned)
                {
                    LOG_WRN("runtime::soft_body_component: no animator on node '%s' or above it has a joint named "
                            "'%s'; the soft body is not skinned",
                            owner.name().c_str(),
                            skin_joint.c_str());
                    skin_warned = true;
                }
                return;
            }
            animator->animated_model_pose(pose);
            if (joint >= pose.size())
            {
                return;
            }
            const math::dmat4 joint_world = animator->model_to_world(joint) * pose[joint];
            if (!skin_bound)
            {
                joint_at_bind_inverse = math::inverse(joint_world);
                owner_at_bind = owner.world_matrix();
                skin_bound = true;
                skin_warned = false;
                apply_pin();
            }
            state.joint_matrices.assign(1, joint_world * joint_at_bind_inverse * owner_at_bind);
        }

        // Makes the simulation mesh from @p component's geometry when it is
        // a procedural shape the soft body has not been made from yet.
        void take_mesh(const mesh_component& component, const node& owner)
        {
            if (from_code)
            {
                return;
            }
            const std::shared_ptr<rendering_engine::mesh_asset>& asset = component.mesh();
            const std::string key = asset != nullptr ? asset->key : std::string{};
            if (key == source_key && (state.mesh != nullptr || source_warned))
            {
                return;
            }
            source_key = key;
            state.mesh = nullptr;
            unpinned = nullptr;
            particle_of.clear();
            std::optional<assets::mesh_data> data =
                key.empty() ? std::nullopt : assets::mesh_generators::generate_from_cache_key(key);
            std::optional<drawn_shape> read = data.has_value() ? read_shape(*data) : std::nullopt;
            if (!read.has_value())
            {
                if (!source_warned)
                {
                    LOG_WRN("runtime::soft_body_component: the mesh of node '%s' is not a procedural shape with "
                            "positions, UVs and normals; it is not simulated",
                            owner.name().c_str());
                }
                source_warned = true;
                return;
            }
            source_warned = false;
            take_shape(std::move(*read));
        }

        // The deformed geometry: every record at its particle's position in
        // the node's space, with a normal and tangent from the particles
        // around it; with @p double_sided, a copy facing the other way.
        assets::mesh_data deformed(std::span<const math::vec3> local, bool double_sided) const
        {
            const physics::soft_body_mesh& mesh = *state.mesh;
            std::vector<math::vec3> normals(local.size(), math::vec3{});
            for (std::size_t t = 0; t + 2 < mesh.triangles.size(); t += 3)
            {
                const std::uint32_t a = mesh.triangles[t];
                const std::uint32_t b = mesh.triangles[t + 1];
                const std::uint32_t c = mesh.triangles[t + 2];
                if (a >= local.size() || b >= local.size() || c >= local.size())
                {
                    continue;
                }
                // Weighted by the triangle's area.
                const math::vec3 n = math::cross(local[b] - local[a], local[c] - local[a]);
                normals[a] += n;
                normals[b] += n;
                normals[c] += n;
            }
            const std::size_t count = shape.vertices.size();
            std::vector<assets::vertex_position_uv_normal> vertices;
            vertices.reserve(double_sided ? count * 2 : count);
            for (std::size_t i = 0; i < count; ++i)
            {
                assets::vertex_position_uv_normal v = shape.vertices[i];
                const std::uint32_t particle = particle_of[i];
                if (particle < local.size())
                {
                    v.pos = local[particle];
                    const float length = math::length(normals[particle]);
                    v.normal = length > 0.0f ? normals[particle] / length : v.normal;
                }
                vertices.push_back(v);
            }
            std::vector<std::uint32_t> indices = shape.indices;
            if (double_sided)
            {
                for (std::size_t i = 0; i < count; ++i)
                {
                    assets::vertex_position_uv_normal back = vertices[i];
                    back.normal = -back.normal;
                    vertices.push_back(back);
                }
                const std::size_t front = indices.size();
                indices.reserve(front * 2);
                for (std::size_t t = 0; t + 2 < front; t += 3)
                {
                    const auto offset = static_cast<std::uint32_t>(count);
                    indices.insert(indices.end(),
                                   {indices[t] + offset, indices[t + 2] + offset, indices[t + 1] + offset});
                }
            }
            std::vector<assets::vertex_position_uv_normal_tangent> records =
                assets::generate_tangents(vertices, indices);
            return assets::mesh_data::from_vertices(records, std::move(indices));
        }
    };

    soft_body_component::soft_body_component() = default;

    soft_body_component::soft_body_component(const physics::soft_body_settings& settings, physics::soft_body_pin pin)
    {
        state().state.settings = settings;
        state().pin = pin;
    }

    soft_body_component::~soft_body_component()
    {
        release();
    }

    soft_body_component::soft_body_component(soft_body_component&& other) noexcept = default;

    soft_body_component& soft_body_component::operator=(soft_body_component&& other) noexcept
    {
        if (this != &other)
        {
            release();
            m_impl = std::move(other.m_impl);
        }
        return *this;
    }

    void soft_body_component::release()
    {
        if (m_impl != nullptr && m_impl->state.attached != nullptr)
        {
            m_impl->state.attached->detach(m_impl->state);
        }
    }

    soft_body_component::impl& soft_body_component::state()
    {
        if (m_impl == nullptr)
        {
            m_impl = std::make_unique<impl>();
        }
        return *m_impl;
    }

    const soft_body_component::impl* soft_body_component::state_or_null() const
    {
        return m_impl.get();
    }

    void soft_body_component::on_attach(node& owner)
    {
        impl& self = state();
        if (const mesh_component* component = owner.get_component<mesh_component>())
        {
            self.take_mesh(*component, owner);
        }
        const engine_services* services = services_of(owner);
        physics::world* world = services != nullptr ? services->physics : nullptr;
        if (world == nullptr)
        {
            LOG_WRN("runtime::soft_body_component: the engine has no physics world; the soft body is not built");
            return;
        }
        world->attach(owner, self.state);
    }

    void soft_body_component::on_destroy()
    {
        release();
        if (m_impl != nullptr && m_impl->state.owner != nullptr)
        {
            if (mesh_component* component = m_impl->state.owner->get_component<mesh_component>())
            {
                component->clear_deformed_mesh();
            }
        }
    }

    void soft_body_component::on_active_changed(node& /*owner*/, bool active)
    {
        physics::soft_body_state& current = state().state;
        current.active = active;
        if (current.attached != nullptr)
        {
            current.attached->refresh_active(current);
        }
    }

    void soft_body_component::on_fixed_update(node& owner)
    {
        impl& self = state();
        if (const mesh_component* component = owner.get_component<mesh_component>())
        {
            self.take_mesh(*component, owner);
        }
        self.skin(owner);
        const engine_services* services = services_of(owner);
        const wind_system* wind = services != nullptr ? services->wind : nullptr;
        self.state.scene_wind = wind != nullptr && wind->active()
                                    ? wind->at(self.state.simulated ? self.state.origin : owner.world_position())
                                    : core::math::vec3{};
    }

    void soft_body_component::on_update(node& owner)
    {
        PROFILE_SCOPE("soft_body.draw");
        impl& self = state();
        mesh_component* component = owner.get_component<mesh_component>();
        if (component == nullptr)
        {
            return;
        }
        self.take_mesh(*component, owner);
        const physics::soft_body_state& body = self.state;
        if (body.mesh == nullptr || !body.simulated || body.current.size() != body.mesh->positions.size())
        {
            return;
        }
        const engine_services* services = services_of(owner);
        if (services == nullptr || services->gpu == nullptr)
        {
            return;
        }
        // A body at rest has nothing new to draw.
        if (self.drawn && body.sleeping && self.drawn_steps == body.steps)
        {
            return;
        }
        const float alpha = services->time != nullptr
                                ? std::clamp(static_cast<float>(services->time->interpolation_alpha()), 0.0f, 1.0f)
                                : 1.0f;
        // The particles relative to the latest step's origin, the previous
        // step's moved by the step between the two origins, then into the
        // node's frame in doubles.
        const math::dmat4 to_local = math::inverse(owner.world_matrix());
        const math::vec3 origin_step = math::relative_to(body.previous_origin, body.origin);
        std::vector<math::vec3> local(body.current.size());
        for (std::size_t i = 0; i < local.size(); ++i)
        {
            const math::vec3 from = i < body.previous.size() ? body.previous[i] + origin_step : body.current[i];
            local[i] = math::transform_point(to_local, body.origin + math::lerp(from, body.current[i], alpha));
        }
        component->set_deformed_mesh(*services->gpu, self.deformed(local, body.settings.double_sided));
        self.drawn = true;
        self.drawn_steps = body.steps;
    }

    physics::soft_body_settings soft_body_component::settings() const
    {
        const impl* current = state_or_null();
        return current != nullptr ? current->state.settings : physics::soft_body_settings{};
    }

    void soft_body_component::set_settings(const physics::soft_body_settings& settings)
    {
        state().state.settings = settings;
        // A sleeping body is drawn again, double-sided or not.
        state().drawn = false;
        state().state.wake_requested = true;
    }

    physics::soft_body_pin soft_body_component::pin() const
    {
        const impl* current = state_or_null();
        return current != nullptr ? current->pin : physics::soft_body_pin::none;
    }

    void soft_body_component::set_pin(physics::soft_body_pin pin)
    {
        impl& self = state();
        if (self.pin == pin)
        {
            return;
        }
        self.pin = pin;
        self.apply_pin();
    }

    core::math::vec3 soft_body_component::wind() const
    {
        return settings().wind;
    }

    void soft_body_component::set_wind(const core::math::vec3& wind)
    {
        state().state.settings.wind = wind;
        state().state.wake_requested = true;
    }

    void soft_body_component::add_velocity(const core::math::vec3& velocity)
    {
        state().state.velocity_change += velocity;
    }

    void soft_body_component::wake()
    {
        state().state.wake_requested = true;
    }

    void soft_body_component::rebuild()
    {
        impl& self = state();
        self.state.rebuild_requested = true;
        // A skinned body binds to its joint again where both are next.
        if (self.skin_bound)
        {
            self.skin_bound = false;
            self.apply_pin();
        }
    }

    bool soft_body_component::set_mesh_data(const assets::mesh_data& data)
    {
        std::optional<drawn_shape> read = read_shape(data);
        if (!read.has_value())
        {
            return false;
        }
        impl& self = state();
        self.from_code = true;
        self.take_shape(std::move(*read));
        return true;
    }

    std::string soft_body_component::skin_joint() const
    {
        const impl* current = state_or_null();
        return current != nullptr ? current->skin_joint : std::string{};
    }

    void soft_body_component::set_skin_joint(std::string joint)
    {
        impl& self = state();
        if (self.skin_joint == joint)
        {
            return;
        }
        self.skin_joint = std::move(joint);
        self.skin_warned = false;
        if (self.skin_bound)
        {
            self.skin_bound = false;
            self.state.joint_matrices.clear();
            self.apply_pin();
        }
    }

    float soft_body_component::skin_max_distance() const
    {
        const impl* current = state_or_null();
        return current != nullptr ? current->skin_reach : 0.5f;
    }

    void soft_body_component::set_skin_max_distance(float distance)
    {
        impl& self = state();
        if (self.skin_reach == distance)
        {
            return;
        }
        self.skin_reach = distance;
        self.apply_pin();
    }

    bool soft_body_component::is_skinned() const
    {
        const impl* current = state_or_null();
        return current != nullptr && current->skin_bound;
    }

    bool soft_body_component::is_simulated() const
    {
        const impl* current = state_or_null();
        return current != nullptr && current->state.simulated;
    }

    bool soft_body_component::is_sleeping() const
    {
        const impl* current = state_or_null();
        return current != nullptr && current->state.sleeping;
    }

    std::size_t soft_body_component::particle_count() const
    {
        const impl* current = state_or_null();
        return current != nullptr && current->state.mesh != nullptr ? current->state.mesh->positions.size() : 0;
    }

    core::math::dvec3 soft_body_component::particle_position(std::size_t index) const
    {
        const impl* current = state_or_null();
        if (current == nullptr || index >= current->state.current.size())
        {
            return core::math::dvec3{};
        }
        return current->state.origin + current->state.current[index];
    }

    std::shared_ptr<const physics::soft_body_mesh> soft_body_component::mesh() const
    {
        const impl* current = state_or_null();
        return current != nullptr ? current->state.mesh : nullptr;
    }
} // namespace runtime
