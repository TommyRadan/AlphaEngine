// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// One of the two translation units that include Jolt, with
// physics_world.cpp; the root CMakeLists.txt gives both Jolt's compile
// definitions, instruction-set flags and include path.

#define LOG_CATEGORY "physics"

#include <runtime/physics/soft_body_simulation.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

// clang-format off
#include <Jolt/Jolt.h>
// clang-format on

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/SoftBody/SoftBodyCreationSettings.h>
#include <Jolt/Physics/SoftBody/SoftBodyMotionProperties.h>
#include <Jolt/Physics/SoftBody/SoftBodySharedSettings.h>

#include <core/log.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <core/profiler.hpp>
#include <runtime/node.hpp>

namespace runtime::physics
{
    namespace
    {
        namespace math = core::math;

        // How far, in metres, an owner may move in one step before its soft
        // body is built again at rest where the owner went, rather than
        // dragged there by its pinned particles.
        constexpr float k_teleport_distance = 2.0f;

        JPH::Vec3 to_jolt(const math::vec3& v)
        {
            return JPH::Vec3{v.x, v.y, v.z};
        }

        math::vec3 from_jolt_position(JPH::RVec3Arg v)
        {
            return math::vec3{static_cast<float>(v.GetX()), static_cast<float>(v.GetY()), static_cast<float>(v.GetZ())};
        }

        math::vec3 transform_point(const math::mat4& m, const math::vec3& p)
        {
            const math::vec4 r = m * math::vec4{p.x, p.y, p.z, 1.0f};
            return math::vec3{r.x, r.y, r.z};
        }

        math::vec3 translation_of(const math::mat4& m)
        {
            return transform_point(m, math::vec3{});
        }

        // The settings a body is built with; a change to any of them builds
        // it again. The rest apply to the body in place.
        struct baked_settings
        {
            float mass{0.0f};
            float stretch_compliance{0.0f};
            float shear_compliance{0.0f};
            float bend_compliance{0.0f};
            soft_body_bend bend{soft_body_bend::none};
            std::uint32_t layer{0};

            bool operator==(const baked_settings&) const = default;
        };

        baked_settings baked_of(const soft_body_settings& settings)
        {
            return baked_settings{settings.mass,
                                  settings.stretch_compliance,
                                  settings.shear_compliance,
                                  settings.bend_compliance,
                                  settings.bend,
                                  settings.layer};
        }

        JPH::SoftBodySharedSettings::EBendType bend_type(soft_body_bend bend)
        {
            switch (bend)
            {
            case soft_body_bend::none:
                return JPH::SoftBodySharedSettings::EBendType::None;
            case soft_body_bend::distance:
                return JPH::SoftBodySharedSettings::EBendType::Distance;
            case soft_body_bend::dihedral:
                return JPH::SoftBodySharedSettings::EBendType::Dihedral;
            }
            return JPH::SoftBodySharedSettings::EBendType::Dihedral;
        }

        bool is_pinned(const soft_body_mesh& mesh, std::size_t particle)
        {
            return particle < mesh.pinned.size() && mesh.pinned[particle] != 0;
        }

        float finite_or(float value, float fallback)
        {
            return std::isfinite(value) ? value : fallback;
        }
    } // namespace

    struct soft_body_simulation::impl
    {
        struct record
        {
            runtime::node* owner{nullptr};
            soft_body_state* state{nullptr};
            JPH::BodyID body;
            std::shared_ptr<const soft_body_mesh> built_mesh;
            baked_settings built{};
            // The owner's world matrix at the previous step, which the
            // pinned particles were driven to.
            math::mat4 placed{};
            // Seconds simulated since it was built: the phase of the gusts.
            float time{0.0f};
            // Scratch of the wind: each particle's change of velocity and
            // the wind it met.
            std::vector<JPH::Vec3> wind_change;
            std::vector<JPH::Vec3> wind_at;
            bool warned{false};
        };

        std::vector<std::unique_ptr<record>> records;
        std::unordered_map<const soft_body_state*, record*> by_state;
        std::unordered_map<std::uint32_t, record*> by_body;

        static void destroy(JPH::PhysicsSystem& system, record& entry)
        {
            if (entry.body.IsInvalid())
            {
                return;
            }
            JPH::BodyInterface& bodies = system.GetBodyInterface();
            bodies.RemoveBody(entry.body);
            bodies.DestroyBody(entry.body);
            entry.body = JPH::BodyID{};
            entry.built_mesh = nullptr;
            if (entry.state != nullptr)
            {
                entry.state->simulated = false;
                entry.state->sleeping = false;
                entry.state->previous.clear();
                entry.state->current.clear();
            }
        }

        void forget_body(const record& entry)
        {
            if (!entry.body.IsInvalid())
            {
                by_body.erase(entry.body.GetIndexAndSequenceNumber());
            }
        }

        static void warn(record& entry, const char* reason)
        {
            if (!entry.warned)
            {
                entry.warned = true;
                LOG_WRN("Physics: the soft body on node '%s' is not built: %s", entry.owner->name().c_str(), reason);
            }
        }

        bool build(JPH::PhysicsSystem& system,
                   record& entry,
                   const math::mat4& placed,
                   soft_body_simulation::object_layer_fn object_layer)
        {
            soft_body_state& state = *entry.state;
            const std::shared_ptr<const soft_body_mesh>& mesh = state.mesh;
            const soft_body_settings& settings = state.settings;
            const std::size_t particles = mesh->positions.size();
            std::size_t moving = 0;
            for (std::size_t i = 0; i < particles; ++i)
            {
                moving += is_pinned(*mesh, i) ? 0 : 1;
            }
            const float mass = settings.mass > 0.0f && std::isfinite(settings.mass) ? settings.mass : 1.0f;
            const float inverse_mass = moving > 0 ? static_cast<float>(moving) / mass : 0.0f;

            // The particles are laid out relative to the owner's origin,
            // which is where the body starts.
            const math::vec3 origin = translation_of(placed);
            JPH::Ref<JPH::SoftBodySharedSettings> shared = new JPH::SoftBodySharedSettings();
            shared->mVertices.reserve(particles);
            std::vector<math::vec3> world_positions(particles);
            for (std::size_t i = 0; i < particles; ++i)
            {
                world_positions[i] = transform_point(placed, mesh->positions[i]);
                const math::vec3 local = world_positions[i] - origin;
                JPH::SoftBodySharedSettings::Vertex vertex;
                vertex.mPosition = JPH::Float3{local.x, local.y, local.z};
                vertex.mInvMass = is_pinned(*mesh, i) ? 0.0f : inverse_mass;
                shared->mVertices.push_back(vertex);
            }
            for (std::size_t t = 0; t + 2 < mesh->triangles.size(); t += 3)
            {
                const JPH::SoftBodySharedSettings::Face face{
                    mesh->triangles[t], mesh->triangles[t + 1], mesh->triangles[t + 2]};
                if (face.IsDegenerate() || face.mVertex[0] >= particles || face.mVertex[1] >= particles ||
                    face.mVertex[2] >= particles)
                {
                    continue;
                }
                shared->mFaces.push_back(face);
            }
            if (shared->mFaces.empty())
            {
                warn(entry, "its mesh has no triangles");
                return false;
            }
            // A body hung from pinned particles also keeps every particle
            // within its rest distance of the nearest pinned one, so a long
            // cloth does not stretch under its own weight however few
            // iterations it takes.
            const bool any_pinned = moving < particles;
            const float bend_compliance =
                settings.bend == soft_body_bend::none ? FLT_MAX : std::max(0.0f, settings.bend_compliance);
            const JPH::SoftBodySharedSettings::VertexAttributes attributes{
                std::max(0.0f, finite_or(settings.stretch_compliance, 0.0f)),
                std::max(0.0f, finite_or(settings.shear_compliance, 0.0f)),
                bend_compliance,
                any_pinned ? JPH::SoftBodySharedSettings::ELRAType::EuclideanDistance
                           : JPH::SoftBodySharedSettings::ELRAType::None,
                1.0f};
            shared->CreateConstraints(&attributes, 1, bend_type(settings.bend));
            if (settings.pressure > 0.0f)
            {
                shared->CalculateVolumeConstraintVolumes();
            }
            shared->Optimize();

            JPH::SoftBodyCreationSettings creation{shared,
                                                   JPH::RVec3{origin.x, origin.y, origin.z},
                                                   JPH::Quat::sIdentity(),
                                                   static_cast<JPH::ObjectLayer>(object_layer(settings.layer))};
            apply_live(creation, settings);
            JPH::BodyInterface& bodies = system.GetBodyInterface();
            JPH::Body* body = bodies.CreateSoftBody(creation);
            if (body == nullptr)
            {
                warn(entry, "the physics world's body limit is reached");
                return false;
            }
            entry.body = body->GetID();
            bodies.AddBody(entry.body, JPH::EActivation::Activate);
            by_body[entry.body.GetIndexAndSequenceNumber()] = &entry;
            entry.built_mesh = mesh;
            entry.built = baked_of(settings);
            entry.placed = placed;
            entry.time = 0.0f;
            entry.warned = false;
            state.previous = world_positions;
            state.current = std::move(world_positions);
            state.simulated = true;
            state.sleeping = false;
            state.rebuild_requested = false;
            return true;
        }

        static void apply_live(JPH::SoftBodyCreationSettings& creation, const soft_body_settings& settings)
        {
            creation.mNumIterations = std::max<std::uint32_t>(1, settings.iterations);
            creation.mLinearDamping = std::max(0.0f, finite_or(settings.linear_damping, 0.1f));
            creation.mPressure = std::max(0.0f, finite_or(settings.pressure, 0.0f));
            creation.mGravityFactor = finite_or(settings.gravity_factor, 1.0f);
            creation.mFriction = std::max(0.0f, finite_or(settings.friction, 0.2f));
            creation.mRestitution = std::clamp(finite_or(settings.restitution, 0.0f), 0.0f, 1.0f);
            creation.mVertexRadius = std::max(0.0f, finite_or(settings.vertex_radius, 0.0f));
            creation.mFacesDoubleSided = settings.double_sided;
            creation.mAllowSleeping = settings.allow_sleeping;
        }

        static float wind_speed(const soft_body_settings& settings)
        {
            return math::length(settings.wind);
        }

        // Applies the settings that change in place, drives the pinned
        // particles to where @p placed puts them over the step, and pushes
        // the others by the wind and the pending velocity change. Returns
        // whether the body has to be woken.
        static bool drive(JPH::Body& body, record& entry, const math::mat4& placed, float delta_seconds)
        {
            soft_body_state& state = *entry.state;
            const soft_body_settings& settings = state.settings;
            auto& motion = *static_cast<JPH::SoftBodyMotionProperties*>(body.GetMotionProperties());
            motion.SetNumIterations(std::max<std::uint32_t>(1, settings.iterations));
            motion.SetPressure(std::max(0.0f, finite_or(settings.pressure, 0.0f)));
            motion.SetLinearDamping(std::max(0.0f, finite_or(settings.linear_damping, 0.1f)));
            motion.SetGravityFactor(finite_or(settings.gravity_factor, 1.0f));
            motion.SetVertexRadius(std::max(0.0f, finite_or(settings.vertex_radius, 0.0f)));
            motion.SetFacesDoubleSided(settings.double_sided);
            body.SetFriction(std::max(0.0f, finite_or(settings.friction, 0.2f)));
            body.SetRestitution(std::clamp(finite_or(settings.restitution, 0.0f), 0.0f, 1.0f));
            const bool windy = wind_speed(settings) > 0.0f && settings.wind_drag > 0.0f;
            // Setting it resets the body's sleep timer, so only a change is set.
            const bool may_sleep = settings.allow_sleeping && !windy;
            if (body.GetAllowSleeping() != may_sleep)
            {
                body.SetAllowSleeping(may_sleep);
            }

            const soft_body_mesh& mesh = *entry.built_mesh;
            JPH::Array<JPH::SoftBodyVertex>& vertices = motion.GetVertices();
            const JPH::RMat44 to_world = body.GetCenterOfMassTransform();
            const JPH::RMat44 to_body = to_world.InversedRotationTranslation();
            bool wake = state.wake_requested;

            // Pinned particles move at the velocity that lands them where
            // the owner puts them at the end of the step.
            const bool moved = !(placed == entry.placed);
            for (std::size_t i = 0; i < vertices.size() && i < mesh.positions.size(); ++i)
            {
                if (!is_pinned(mesh, i))
                {
                    continue;
                }
                const math::vec3 target = transform_point(placed, mesh.positions[i]);
                const JPH::Vec3 local{to_body * JPH::RVec3{target.x, target.y, target.z}};
                vertices[i].mVelocity = (local - vertices[i].mPosition) / delta_seconds;
            }
            wake = wake || moved;
            entry.placed = placed;

            const bool push = state.velocity_change != math::vec3{};
            if (push)
            {
                const JPH::Vec3 change = to_jolt(state.velocity_change);
                for (JPH::SoftBodyVertex& vertex : vertices)
                {
                    if (vertex.mInvMass > 0.0f)
                    {
                        vertex.mVelocity += change;
                    }
                }
                wake = true;
            }

            if (windy)
            {
                blow(motion, entry, settings, delta_seconds);
                wake = true;
            }
            entry.time += delta_seconds;
            return wake;
        }

        // Pushes every face along its normal by the wind that meets it,
        // relative to the face's own velocity: a pressure of
        // 0.5 * drag * v_n * |v_n| over its area, shared by its three
        // particles. The gusts vary smoothly over time and across the body.
        // The drag is applied explicitly, so each particle's change of
        // velocity over the step is capped at its speed relative to the
        // wind: the wind can bring a particle to its own speed, never past
        // it, which keeps a light cloth in a strong wind stable.
        static void
        blow(JPH::SoftBodyMotionProperties& motion, record& entry, const soft_body_settings& settings, float dt)
        {
            JPH::Array<JPH::SoftBodyVertex>& vertices = motion.GetVertices();
            const JPH::Vec3 wind = to_jolt(settings.wind);
            const float turbulence = std::clamp(finite_or(settings.wind_turbulence, 0.0f), 0.0f, 1.0f);
            const float drag = finite_or(settings.wind_drag, 0.0f);
            const float t = entry.time;
            std::vector<JPH::Vec3>& change = entry.wind_change;
            std::vector<JPH::Vec3>& gusts = entry.wind_at;
            change.assign(vertices.size(), JPH::Vec3::sZero());
            gusts.assign(vertices.size(), wind);
            for (const JPH::SoftBodySharedSettings::Face& face : motion.GetFaces())
            {
                const JPH::SoftBodyVertex& a = vertices[face.mVertex[0]];
                const JPH::SoftBodyVertex& b = vertices[face.mVertex[1]];
                const JPH::SoftBodyVertex& c = vertices[face.mVertex[2]];
                const JPH::Vec3 doubled = (b.mPosition - a.mPosition).Cross(c.mPosition - a.mPosition);
                const float doubled_area = doubled.Length();
                if (!(doubled_area > 0.0f))
                {
                    continue;
                }
                const JPH::Vec3 normal = doubled / doubled_area;
                const JPH::Vec3 centre = (a.mPosition + b.mPosition + c.mPosition) / 3.0f;
                const float gust =
                    1.0f + turbulence * (0.6f * std::sin(2.1f * t + 0.9f * (centre.GetX() + centre.GetY())) +
                                         0.4f * std::sin(5.3f * t + 1.7f * centre.GetZ() + 0.5f));
                const JPH::Vec3 local_wind = wind * gust;
                const JPH::Vec3 relative = local_wind - (a.mVelocity + b.mVelocity + c.mVelocity) / 3.0f;
                const float along = relative.Dot(normal);
                // A third of the force to each particle, as a change of
                // velocity over the step.
                const JPH::Vec3 share = normal * (0.25f * drag * doubled_area * along * std::abs(along) * dt / 3.0f);
                for (const JPH::uint32 index : face.mVertex)
                {
                    change[index] += share * vertices[index].mInvMass;
                    gusts[index] = local_wind;
                }
            }
            for (std::size_t i = 0; i < vertices.size(); ++i)
            {
                JPH::SoftBodyVertex& vertex = vertices[i];
                const float limit = (gusts[i] - vertex.mVelocity).Length();
                const float size = change[i].Length();
                vertex.mVelocity += size > limit && size > 0.0f ? change[i] * (limit / size) : change[i];
            }
        }
    };

    soft_body_simulation::soft_body_simulation() : m_impl{std::make_unique<impl>()} {}

    soft_body_simulation::~soft_body_simulation() = default;

    void soft_body_simulation::attach(runtime::node& owner, soft_body_state& state)
    {
        m_impl->records.push_back(std::make_unique<impl::record>());
        impl::record& entry = *m_impl->records.back();
        entry.owner = &owner;
        entry.state = &state;
        m_impl->by_state[&state] = &entry;
    }

    void soft_body_simulation::detach(JPH::PhysicsSystem& system, soft_body_state& state)
    {
        const auto it = m_impl->by_state.find(&state);
        if (it == m_impl->by_state.end())
        {
            return;
        }
        impl::record* entry = it->second;
        m_impl->forget_body(*entry);
        impl::destroy(system, *entry);
        m_impl->by_state.erase(it);
        std::erase_if(m_impl->records, [entry](const std::unique_ptr<impl::record>& r) { return r.get() == entry; });
    }

    void soft_body_simulation::refresh_active(JPH::PhysicsSystem& system, soft_body_state& state)
    {
        const auto it = m_impl->by_state.find(&state);
        if (it != m_impl->by_state.end() && !state.active)
        {
            m_impl->forget_body(*it->second);
            impl::destroy(system, *it->second);
        }
    }

    void soft_body_simulation::sync_in(JPH::PhysicsSystem& system, float delta_seconds, object_layer_fn object_layer)
    {
        PROFILE_SCOPE("physics.soft_bodies_in");
        for (const auto& owned : m_impl->records)
        {
            impl::record& entry = *owned;
            soft_body_state& state = *entry.state;
            const bool usable = state.active && state.mesh != nullptr && !state.mesh->positions.empty() &&
                                !state.mesh->triangles.empty();
            if (!usable)
            {
                m_impl->forget_body(entry);
                impl::destroy(system, entry);
                state.clear_pending();
                continue;
            }
            const math::mat4 placed = entry.owner->world_matrix();
            if (!entry.body.IsInvalid())
            {
                const bool stale =
                    state.rebuild_requested || entry.built_mesh != state.mesh ||
                    entry.built != baked_of(state.settings) ||
                    math::distance(translation_of(placed), translation_of(entry.placed)) > k_teleport_distance;
                if (stale)
                {
                    m_impl->forget_body(entry);
                    impl::destroy(system, entry);
                }
            }
            if (entry.body.IsInvalid())
            {
                if (!m_impl->build(system, entry, placed, object_layer))
                {
                    state.clear_pending();
                    continue;
                }
            }
            bool wake = false;
            {
                JPH::BodyLockWrite lock{system.GetBodyLockInterface(), entry.body};
                if (lock.Succeeded())
                {
                    wake = impl::drive(lock.GetBody(), entry, placed, delta_seconds);
                }
            }
            if (wake)
            {
                system.GetBodyInterface().ActivateBody(entry.body);
            }
            state.clear_pending();
        }
    }

    void soft_body_simulation::sync_out(JPH::PhysicsSystem& system)
    {
        PROFILE_SCOPE("physics.soft_bodies_out");
        for (const auto& owned : m_impl->records)
        {
            impl::record& entry = *owned;
            if (entry.body.IsInvalid())
            {
                continue;
            }
            soft_body_state& state = *entry.state;
            JPH::BodyLockRead lock{system.GetBodyLockInterface(), entry.body};
            if (!lock.Succeeded())
            {
                continue;
            }
            const JPH::Body& body = lock.GetBody();
            const auto& motion = *static_cast<const JPH::SoftBodyMotionProperties*>(body.GetMotionProperties());
            const JPH::RMat44 to_world = body.GetCenterOfMassTransform();
            const JPH::Array<JPH::SoftBodyVertex>& vertices = motion.GetVertices();
            std::swap(state.previous, state.current);
            state.current.resize(vertices.size());
            for (std::size_t i = 0; i < vertices.size(); ++i)
            {
                state.current[i] = from_jolt_position(to_world * vertices[i].mPosition);
            }
            if (state.previous.size() != state.current.size())
            {
                state.previous = state.current;
            }
            state.sleeping = !body.IsActive();
            state.simulated = true;
            ++state.steps;
        }
    }

    void soft_body_simulation::clear(JPH::PhysicsSystem* system)
    {
        for (const auto& owned : m_impl->records)
        {
            if (system != nullptr)
            {
                impl::destroy(*system, *owned);
            }
            owned->state->attached = nullptr;
        }
        m_impl->records.clear();
        m_impl->by_state.clear();
        m_impl->by_body.clear();
    }

    runtime::node* soft_body_simulation::owner_of(std::uint32_t id) const
    {
        const auto it = m_impl->by_body.find(id);
        return it != m_impl->by_body.end() ? it->second->owner : nullptr;
    }

    std::size_t soft_body_simulation::count() const noexcept
    {
        return static_cast<std::size_t>(std::count_if(m_impl->records.begin(),
                                                      m_impl->records.end(),
                                                      [](const std::unique_ptr<impl::record>& entry)
                                                      { return !entry->body.IsInvalid(); }));
    }

    void soft_body_simulation::debug_lines(std::vector<core::math::vec3>& positions,
                                           std::vector<core::math::vec3>& colors) const
    {
        const math::vec3 awake{0.85f, 0.45f, 1.0f};
        const math::vec3 asleep{0.45f, 0.25f, 0.55f};
        for (const auto& owned : m_impl->records)
        {
            const soft_body_state& state = *owned->state;
            if (owned->body.IsInvalid() || owned->built_mesh == nullptr)
            {
                continue;
            }
            const std::vector<std::uint32_t>& triangles = owned->built_mesh->triangles;
            const math::vec3 color = state.sleeping ? asleep : awake;
            for (std::size_t t = 0; t + 2 < triangles.size(); t += 3)
            {
                for (std::size_t e = 0; e < 3; ++e)
                {
                    const std::uint32_t from = triangles[t + e];
                    const std::uint32_t to = triangles[t + (e + 1) % 3];
                    if (from >= state.current.size() || to >= state.current.size())
                    {
                        continue;
                    }
                    positions.push_back(state.current[from]);
                    positions.push_back(state.current[to]);
                    colors.push_back(color);
                    colors.push_back(color);
                }
            }
        }
    }
} // namespace runtime::physics
