// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

// One of the two translation units that include Jolt, with
// soft_body_simulation.cpp. The root CMakeLists.txt gives these files (and
// only these) Jolt's compile definitions, instruction-set flags and include
// path, so every JPH_* define here matches the library.

#define LOG_CATEGORY "physics"

#include <runtime/physics/physics_world.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// Jolt.h has to precede every other Jolt header.
#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/FixedSizeFreeList.h>
#include <Jolt/Core/JobSystemWithBarrier.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SixDOFConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Ragdoll/Ragdoll.h>
#include <Jolt/Physics/Vehicle/VehicleAntiRollBar.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>
#include <Jolt/Physics/Vehicle/VehicleDifferential.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Skeleton/Skeleton.h>

#include <assets/terrain.hpp>
#include <assets/terrain_edit.hpp>
#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/memory_tracking.hpp>
#include <core/profiler.hpp>
#include <runtime/components/drawn_bounds.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/ragdoll.hpp>
#include <runtime/physics/soft_body_simulation.hpp>

namespace runtime::physics
{
    namespace
    {
        namespace math = core::math;

        constexpr JPH::uint k_max_bodies = 16384;
        // Bodies created in one step from which the broad phase is rebuilt
        // before simulating.
        constexpr std::size_t k_bulk_add_bodies = 16;
        constexpr JPH::uint k_max_body_pairs = 16384;
        constexpr JPH::uint k_max_contact_constraints = 8192;
        constexpr std::size_t k_temp_allocator_bytes = std::size_t{8} * 1024 * 1024;

        // Smallest half extent / radius a shape is built with, so a flat mesh
        // (a plane's bounds have no thickness) still yields a valid box.
        constexpr float k_min_extent = 0.005f;

        // "Game code moved this dynamic body's node" thresholds. Writing a
        // pose through the node's transform and reading it back out of the
        // recomposed world matrix loses a few ulps, which must not count as a
        // teleport. Positions are doubles, whose noise stays far below the
        // position tolerance, in metres, wherever in the world the body is.
        constexpr double k_position_tolerance = 1.0e-5;
        constexpr float k_rotation_tolerance = 1.0e-6f;
        // Relative tolerance for "the resolved shape changed" (world scale is
        // re-derived from the node's matrix every step).
        constexpr float k_shape_tolerance = 1.0e-5f;

        constexpr int k_circle_segments = 24;
        constexpr float k_contact_marker_size = 0.05f;
        // The joint debug draw: the cross on its anchor, the length of its
        // axis and the radius its angles and limits are drawn at.
        constexpr float k_joint_marker_size = 0.05f;
        constexpr float k_joint_axis_length = 0.3f;
        constexpr float k_joint_limit_radius = 0.25f;
        // How far, in metres at a ragdoll's scale, a kinematic ragdoll part
        // may be from its target and still be driven there over the step
        // rather than put there.
        constexpr float k_ragdoll_teleport_distance = 2.0f;

        // The smallest values a vehicle is made with, so settings out of
        // range still give the library a vehicle it accepts: suspension
        // travel, spring frequency, wheel radius, a ratio, a strength.
        constexpr float k_min_suspension_travel = 0.01f;
        constexpr float k_min_spring_frequency = 0.1f;
        constexpr float k_min_wheel_radius = 0.01f;
        constexpr float k_min_ratio = 0.001f;
        constexpr float k_min_limited_slip_ratio = 1.001f;
        // The engine's speeds stay this many rpm apart, so the automatic
        // gearbox has room to shift below the engine's top speed.
        constexpr float k_min_rpm_range = 100.0f;

        // Worlds sharing the process-wide Jolt state (allocator hooks, type
        // factory, collision dispatch tables).
        int g_jolt_users = 0;

        ALPHAENGINE_PRINTF_FORMAT(1, 2) void jolt_trace(const char* format, ...)
        {
            char message[512]{};
            va_list args;
            va_start(args, format);
            std::vsnprintf(message, sizeof(message), format, args);
            va_end(args);
            LOG_WRN("Jolt: %s", message);
        }

#ifdef JPH_ENABLE_ASSERTS
        // Log and carry on rather than trapping into a debugger that is
        // usually not attached.
        bool jolt_assert_failed(const char* expression, const char* message, const char* file, JPH::uint line)
        {
            LOG_ERR("Jolt assertion failed: %s (%s) at %s:%u",
                    expression,
                    message != nullptr ? message : "no message",
                    file,
                    line);
            return false;
        }
#endif

        // Jolt's allocation functions, charging every block to the physics
        // tag of core::memory. Jolt's free functions are not handed the
        // block's size, so each block carries a header just below the
        // pointer handed out: the size asked for and the distance back to
        // what malloc returned, which also serves the aligned variants.
        struct jolt_block_header
        {
            std::size_t size;
            std::size_t offset;
        };

        void* jolt_tracked_aligned_allocate(std::size_t size, std::size_t alignment)
        {
            alignment = std::max(alignment, alignof(std::max_align_t));
            void* raw = std::malloc(size + alignment + sizeof(jolt_block_header));
            if (raw == nullptr)
            {
                return nullptr;
            }
            std::byte* const first = static_cast<std::byte*>(raw) + sizeof(jolt_block_header);
            const std::size_t misalignment = reinterpret_cast<std::uintptr_t>(first) & (alignment - 1);
            std::byte* const user = first + (misalignment == 0 ? 0 : alignment - misalignment);
            const jolt_block_header header{size, static_cast<std::size_t>(user - static_cast<std::byte*>(raw))};
            std::memcpy(user - sizeof(jolt_block_header), &header, sizeof(header));
            core::memory::record_allocation(core::memory::tag::physics, size);
            return user;
        }

        jolt_block_header jolt_header_of(void* block)
        {
            jolt_block_header header{};
            std::memcpy(&header, static_cast<std::byte*>(block) - sizeof(jolt_block_header), sizeof(header));
            return header;
        }

        void jolt_tracked_free(void* block)
        {
            if (block == nullptr)
            {
                return;
            }
            const jolt_block_header header = jolt_header_of(block);
            core::memory::record_free(core::memory::tag::physics, header.size);
            std::free(static_cast<std::byte*>(block) - header.offset);
        }

        void* jolt_tracked_allocate(std::size_t size)
        {
            return jolt_tracked_aligned_allocate(size, alignof(std::max_align_t));
        }

        void* jolt_tracked_reallocate(void* block, std::size_t /*old_size*/, std::size_t new_size)
        {
            void* moved = jolt_tracked_allocate(new_size);
            if (moved == nullptr)
            {
                return nullptr;
            }
            if (block != nullptr)
            {
                std::memcpy(moved, block, std::min(jolt_header_of(block).size, new_size));
                jolt_tracked_free(block);
            }
            return moved;
        }

        void acquire_jolt()
        {
            if (g_jolt_users > 0)
            {
                ++g_jolt_users;
                return;
            }
            JPH::Allocate = &jolt_tracked_allocate;
            JPH::Reallocate = &jolt_tracked_reallocate;
            JPH::Free = &jolt_tracked_free;
            JPH::AlignedAllocate = &jolt_tracked_aligned_allocate;
            JPH::AlignedFree = &jolt_tracked_free;
            JPH::Trace = &jolt_trace;
            JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = &jolt_assert_failed;)
            // The JPH_* configuration this unit was compiled with must match
            // the library's; RegisterTypes would abort on a mismatch, so check
            // first and fail the way the engine reports errors.
            if (!JPH::VerifyJoltVersionID())
            {
                LOG_FTL("Physics: Jolt was built with a different configuration than the engine expects");
                throw std::runtime_error{"physics: Jolt library / header configuration mismatch"};
            }
            JPH::Factory::sInstance = new JPH::Factory();
            JPH::RegisterTypes();
            g_jolt_users = 1;
        }

        void release_jolt()
        {
            if (g_jolt_users == 0)
            {
                return;
            }
            --g_jolt_users;
            if (g_jolt_users > 0)
            {
                return;
            }
            JPH::UnregisterTypes();
            delete JPH::Factory::sInstance;
            JPH::Factory::sInstance = nullptr;
        }

        // Runs the library's jobs on the engine's worker pool, so a physics
        // step shares the pool's threads with every other parallel workload
        // instead of adding threads of its own. The barrier side comes from
        // JobSystemWithBarrier: the thread waiting on a barrier runs the
        // barrier's ready jobs itself, and Job::Execute runs a job only once,
        // so a job the waiter already ran is a no-op when its pool task comes
        // round. With no workers nothing is queued and the waiter runs every
        // job.
        struct pool_job_system final : JPH::JobSystemWithBarrier
        {
            pool_job_system(core::job_pool& pool, JPH::uint max_jobs, JPH::uint max_barriers)
                : JPH::JobSystemWithBarrier(max_barriers), m_pool{pool}
            {
                m_jobs.Init(max_jobs, max_jobs);
            }

            // A pool task may still hold a reference to a job the barrier
            // already finished; the job storage has to outlive it.
            ~pool_job_system() override
            {
                while (m_queued.load(std::memory_order_acquire) != 0)
                {
                    std::this_thread::yield();
                }
            }

            pool_job_system(const pool_job_system&) = delete;
            pool_job_system& operator=(const pool_job_system&) = delete;
            pool_job_system(pool_job_system&&) = delete;
            pool_job_system& operator=(pool_job_system&&) = delete;

            int GetMaxConcurrency() const override
            {
                return static_cast<int>(m_pool.worker_count()) + 1;
            }

            JobHandle CreateJob(const char* name,
                                JPH::ColorArg color,
                                const JobFunction& function,
                                JPH::uint32 dependencies) override
            {
                JPH::uint32 index = job_storage::cInvalidObjectIndex;
                for (;;)
                {
                    index = m_jobs.ConstructObject(name, color, this, function, dependencies);
                    if (index != job_storage::cInvalidObjectIndex)
                    {
                        break;
                    }
                    // Every job slot is taken: wait for a running job to
                    // retire one, as the library's own thread pool does.
                    JPH_ASSERT(false, "No jobs available!");
                    std::this_thread::sleep_for(std::chrono::microseconds(100));
                }
                Job* job = &m_jobs.Get(index);
                // The handle holds a reference before the job is queued, since
                // a queued job may complete at once.
                JobHandle handle(job);
                if (dependencies == 0)
                {
                    QueueJob(job);
                }
                return handle;
            }

        protected:
            void QueueJob(Job* job) override
            {
                if (m_pool.worker_count() == 0)
                {
                    return;
                }
                job->AddRef();
                m_queued.fetch_add(1, std::memory_order_relaxed);
                m_pool.dispatch(
                    [this, job]
                    {
                        PROFILE_SCOPE("jolt job");
                        job->Execute();
                        job->Release();
                        m_queued.fetch_sub(1, std::memory_order_release);
                    },
                    core::job_pool::priority::high);
            }

            void QueueJobs(Job** jobs, JPH::uint count) override
            {
                for (JPH::uint i = 0; i < count; ++i)
                {
                    QueueJob(jobs[i]);
                }
            }

            void FreeJob(Job* job) override
            {
                m_jobs.DestructObject(job);
            }

        private:
            using job_storage = JPH::FixedSizeFreeList<Job>;

            core::job_pool& m_pool;
            job_storage m_jobs;
            // Pool tasks dispatched and not yet finished.
            std::atomic<std::size_t> m_queued{0};
        };

        // A body's object layer carries its collision layer and whether it
        // moves: layer * 2 for a static body, layer * 2 + 1 for everything
        // else, a layer outside 0 to 31 counted as 32. Static and moving
        // bodies each have their own broad-phase tree, and static bodies
        // never test against each other.

        constexpr std::uint32_t k_outside_layers = collision_layers::count;
        constexpr JPH::BroadPhaseLayer k_broad_phase_static{0};
        constexpr JPH::BroadPhaseLayer k_broad_phase_moving{1};
        constexpr JPH::uint k_broad_phase_count = 2;

        JPH::ObjectLayer object_layer(std::uint32_t layer, bool moving)
        {
            return static_cast<JPH::ObjectLayer>(std::min(layer, k_outside_layers) * 2 + (moving ? 1 : 0));
        }

        bool is_moving(JPH::ObjectLayer layer)
        {
            return (layer & 1) != 0;
        }

        std::uint32_t collision_layer_of(JPH::ObjectLayer layer)
        {
            return static_cast<std::uint32_t>(layer >> 1);
        }

        struct broad_phase_layers final : JPH::BroadPhaseLayerInterface
        {
            JPH::uint GetNumBroadPhaseLayers() const override
            {
                return k_broad_phase_count;
            }

            JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override
            {
                return is_moving(layer) ? k_broad_phase_moving : k_broad_phase_static;
            }

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
            const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override
            {
                return layer == k_broad_phase_static ? "static" : "moving";
            }
#endif
        };

        struct object_vs_broad_phase final : JPH::ObjectVsBroadPhaseLayerFilter
        {
            bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer broad_phase) const override
            {
                return is_moving(layer) || broad_phase == k_broad_phase_moving;
            }
        };

        // Whether two object layers meet: not two static ones, and only
        // layers the collision matrix lets meet. Read from the physics
        // workers during a step; the matrix changes only between steps.
        struct object_layer_pairs final : JPH::ObjectLayerPairFilter
        {
            explicit object_layer_pairs(const collision_layers& layers) : m_layers{&layers} {}

            bool ShouldCollide(JPH::ObjectLayer first, JPH::ObjectLayer second) const override
            {
                return (is_moving(first) || is_moving(second)) &&
                       m_layers->collides(collision_layer_of(first), collision_layer_of(second));
            }

        private:
            const collision_layers* m_layers;
        };

        // Admits the object layers whose collision layer a query's mask
        // names; every one for world::all_layers.
        struct layer_mask_filter final : JPH::ObjectLayerFilter
        {
            explicit layer_mask_filter(std::uint32_t mask) : m_mask{mask} {}

            bool ShouldCollide(JPH::ObjectLayer layer) const override
            {
                if (m_mask == world::all_layers)
                {
                    return true;
                }
                const std::uint32_t collision_layer = collision_layer_of(layer);
                return collision_layer < collision_layers::count &&
                       (m_mask & (std::uint32_t{1} << collision_layer)) != 0;
            }

        private:
            std::uint32_t m_mask;
        };

        // Queries skip triggers unless asked for them.
        struct trigger_body_filter final : JPH::BodyFilter
        {
            explicit trigger_body_filter(bool include_triggers) : m_include_triggers{include_triggers} {}

            bool ShouldCollideLocked(const JPH::Body& body) const override
            {
                return m_include_triggers || !body.IsSensor();
            }

        private:
            bool m_include_triggers;
        };

        // A body's user data names the combine modes of its surface's
        // material: 0 for the default modes (a body whose collider names
        // no material, a character's inner body), else each mode plus one
        // in a nibble, friction's low.
        std::uint64_t surface_tag(combine_mode friction, combine_mode restitution)
        {
            const assets::physics_material defaults{};
            if (friction == defaults.friction_combine && restitution == defaults.restitution_combine)
            {
                return 0;
            }
            return (static_cast<std::uint64_t>(friction) + 1) | ((static_cast<std::uint64_t>(restitution) + 1) << 4);
        }

        combine_mode friction_mode(std::uint64_t tag)
        {
            return tag == 0 ? assets::physics_material{}.friction_combine : static_cast<combine_mode>((tag & 0xf) - 1);
        }

        combine_mode restitution_mode(std::uint64_t tag)
        {
            return tag == 0 ? assets::physics_material{}.restitution_combine
                            : static_cast<combine_mode>(((tag >> 4) & 0xf) - 1);
        }

        // The library's combine callbacks: the two bodies' values by the
        // mode that wins of the two their materials name. A body with no
        // material names the other's mode, so two such bodies combine by
        // the default modes and a material meets them by its own. Called
        // from the physics workers; the friction, restitution and user data
        // change only between steps.
        template<typename Mode>
        std::pair<combine_mode, combine_mode> modes_of(const JPH::Body& body1, const JPH::Body& body2, Mode mode)
        {
            const std::uint64_t tag1 = body1.GetUserData();
            const std::uint64_t tag2 = body2.GetUserData();
            return {mode(tag1 != 0 ? tag1 : tag2), mode(tag2 != 0 ? tag2 : tag1)};
        }

        float combine_friction(const JPH::Body& body1,
                               const JPH::SubShapeID& /*sub_shape1*/,
                               const JPH::Body& body2,
                               const JPH::SubShapeID& /*sub_shape2*/)
        {
            const auto [mode1, mode2] = modes_of(body1, body2, friction_mode);
            return assets::combine_physics_values(mode1, body1.GetFriction(), mode2, body2.GetFriction());
        }

        float combine_restitution(const JPH::Body& body1,
                                  const JPH::SubShapeID& /*sub_shape1*/,
                                  const JPH::Body& body2,
                                  const JPH::SubShapeID& /*sub_shape2*/)
        {
            const auto [mode1, mode2] = modes_of(body1, body2, restitution_mode);
            return assets::combine_physics_values(mode1, body1.GetRestitution(), mode2, body2.GetRestitution());
        }

        JPH::Vec3 to_jolt(const math::vec3& v)
        {
            return JPH::Vec3{v.x, v.y, v.z};
        }

        JPH::RVec3 to_jolt_position(const math::dvec3& v)
        {
            return JPH::RVec3{JPH::Real(v.x), JPH::Real(v.y), JPH::Real(v.z)};
        }

        JPH::Quat to_jolt(const math::quat& q)
        {
            return JPH::Quat{q.x, q.y, q.z, q.w}.Normalized();
        }

        math::vec3 from_jolt(JPH::Vec3Arg v)
        {
            return math::vec3{v.GetX(), v.GetY(), v.GetZ()};
        }

        math::dvec3 from_jolt_position(JPH::RVec3Arg v)
        {
            return math::dvec3{v.GetX(), v.GetY(), v.GetZ()};
        }

        math::quat from_jolt(JPH::QuatArg q)
        {
            return math::quat{q.GetW(), q.GetX(), q.GetY(), q.GetZ()};
        }

        bool is_zero(const math::vec3& v)
        {
            return v.x == 0.0f && v.y == 0.0f && v.z == 0.0f;
        }

        float max_component(const math::vec3& v)
        {
            return std::max({v.x, v.y, v.z});
        }

        math::vec3 abs_components(const math::vec3& v)
        {
            return math::vec3{std::fabs(v.x), std::fabs(v.y), std::fabs(v.z)};
        }

        // A node's world transform split into what a body can carry (position
        // and rotation) and what goes into its shape (scale).
        struct pose
        {
            math::dvec3 position{};
            math::quat rotation{};
            math::vec3 scale{1.0f, 1.0f, 1.0f};
        };

        pose decompose(const math::dmat4& world)
        {
            // The rotation and scale from the float axes the node composes
            // them in; the position in doubles.
            const math::mat4 m{world};
            const math::vec3 x_axis{m.m[0], m.m[1], m.m[2]};
            const math::vec3 y_axis{m.m[4], m.m[5], m.m[6]};
            const math::vec3 z_axis{m.m[8], m.m[9], m.m[10]};
            pose out;
            out.position = math::get_translation(world);
            math::vec3 scale{math::length(x_axis), math::length(y_axis), math::length(z_axis)};
            constexpr float degenerate = 1.0e-8f;
            if (scale.x < degenerate || scale.y < degenerate || scale.z < degenerate)
            {
                // A collapsed axis has no orientation to recover.
                out.scale = scale;
                return out;
            }
            math::vec3 x_unit = x_axis / scale.x;
            const math::vec3 y_unit = y_axis / scale.y;
            const math::vec3 z_unit = z_axis / scale.z;
            // A mirroring transform: fold the reflection into the X scale so
            // the remaining basis is a proper rotation.
            if (math::dot(math::cross(x_unit, y_unit), z_unit) < 0.0f)
            {
                scale.x = -scale.x;
                x_unit = -x_unit;
            }
            out.scale = scale;
            out.rotation = math::normalize(math::quat_from_basis(x_unit, y_unit, z_unit));
            return out;
        }

        // Whether @p node_pose is not (within write-back noise) the pose last
        // written to the node.
        bool pose_moved(const pose& node_pose, const math::dvec3& position, const math::quat& rotation)
        {
            const math::dvec3 delta = node_pose.position - position;
            if (math::dot(delta, delta) > k_position_tolerance * k_position_tolerance)
            {
                return true;
            }
            return std::fabs(math::dot(node_pose.rotation, rotation)) < 1.0f - k_rotation_tolerance;
        }

        // Whether @p node_pose differs at all from the pose last pushed into a
        // body the node drives (static, kinematic): nothing writes to such a
        // node, so any change is the game's.
        bool pose_changed(const pose& node_pose, const math::dvec3& position, const math::quat& rotation)
        {
            const math::quat& q = node_pose.rotation;
            return node_pose.position != position || q.w != rotation.w || q.x != rotation.x || q.y != rotation.y ||
                   q.z != rotation.z;
        }

        // Places @p target at world @p position / @p rotation. Exact for a
        // root, and under ancestors that are unscaled or uniformly scaled.
        void write_pose(runtime::node& target, const math::dvec3& position, const math::quat& rotation)
        {
            runtime::node* parent = target.parent();
            if (parent == nullptr)
            {
                target.transform.set_position(position);
                target.transform.set_quaternion(rotation);
                return;
            }
            const pose parent_pose = decompose(parent->world_matrix());
            target.set_world_position(position);
            target.transform.set_quaternion(math::normalize(math::inverse(parent_pose.rotation) * rotation));
        }

        // A collider resolved against its node: mesh-fitted where asked for
        // and scaled into body space. Only the fields its kind uses matter.
        struct shape_desc
        {
            collider_shape kind{collider_shape::box};
            math::vec3 half_extents{0.5f, 0.5f, 0.5f};
            float radius{0.5f};
            float half_height{0.5f};
            math::vec3 center{};
            std::vector<math::vec3> points;
            // A heightfield: the node's terrain's maps (by revision) and the
            // edits made to them since, at its size and height scale, times
            // the node's world scale.
            std::uint64_t terrain_maps{0};
            std::uint64_t terrain_edits{0};
            float terrain_size{0.0f};
            float terrain_height{0.0f};
            math::vec3 terrain_scale{1.0f, 1.0f, 1.0f};
        };

        bool nearly_equal(float a, float b)
        {
            return std::fabs(a - b) <= k_shape_tolerance * std::max({1.0f, std::fabs(a), std::fabs(b)});
        }

        bool nearly_equal(const math::vec3& a, const math::vec3& b)
        {
            return nearly_equal(a.x, b.x) && nearly_equal(a.y, b.y) && nearly_equal(a.z, b.z);
        }

        bool same_shape(const shape_desc& a, const shape_desc& b)
        {
            if (a.kind != b.kind)
            {
                return false;
            }
            switch (a.kind)
            {
            case collider_shape::box:
                return nearly_equal(a.half_extents, b.half_extents) && nearly_equal(a.center, b.center);
            case collider_shape::sphere:
                return nearly_equal(a.radius, b.radius) && nearly_equal(a.center, b.center);
            case collider_shape::capsule:
                return nearly_equal(a.radius, b.radius) && nearly_equal(a.half_height, b.half_height) &&
                       nearly_equal(a.center, b.center);
            case collider_shape::convex_hull:
                return a.points.size() == b.points.size() &&
                       std::equal(a.points.begin(),
                                  a.points.end(),
                                  b.points.begin(),
                                  [](const math::vec3& p, const math::vec3& q) { return nearly_equal(p, q); });
            case collider_shape::heightfield:
                // The edits are brought in place (apply_terrain_edits), not
                // by building the shape again.
                return a.terrain_maps == b.terrain_maps && nearly_equal(a.terrain_size, b.terrain_size) &&
                       nearly_equal(a.terrain_height, b.terrain_height) &&
                       nearly_equal(a.terrain_scale, b.terrain_scale);
            }
            return false;
        }

        std::vector<math::vec3> box_corners(const math::vec3& center, const math::vec3& half_extents)
        {
            std::vector<math::vec3> corners;
            corners.reserve(8);
            for (int i = 0; i < 8; ++i)
            {
                corners.push_back(math::vec3{center.x + ((i & 1) != 0 ? half_extents.x : -half_extents.x),
                                             center.y + ((i & 2) != 0 ? half_extents.y : -half_extents.y),
                                             center.z + ((i & 4) != 0 ? half_extents.z : -half_extents.z)});
            }
            return corners;
        }

        shape_desc resolve_shape(runtime::node& owner, const collider_state* collider, const math::vec3& scale)
        {
            // A rigidbody without a collider gets the default collider: a box
            // fitted to what the node draws (a unit box when it draws nothing).
            static const collider_settings defaults{};
            const collider_settings& settings = collider != nullptr ? collider->settings : defaults;

            shape_desc desc;
            if (settings.shape == collider_shape::heightfield)
            {
                desc.kind = collider_shape::heightfield;
                if (const auto* terrain = owner.get_component<runtime::terrain_component>(); terrain != nullptr)
                {
                    desc.terrain_maps = terrain->maps_revision();
                    desc.terrain_edits = terrain->edit_revision();
                    desc.terrain_size = terrain->size;
                    desc.terrain_height = terrain->height_scale;
                }
                desc.terrain_scale = abs_components(scale);
                return desc;
            }
            desc.kind = settings.shape;
            desc.half_extents = settings.half_extents;
            desc.radius = settings.radius;
            desc.half_height = settings.half_height;
            desc.center = settings.center;

            // The CPU-side bounds of what the node draws, in its local space.
            const std::optional<math::aabb> bounds =
                settings.fit_to_mesh ? runtime::drawn_bounds(owner) : std::optional<math::aabb>{};
            if (bounds.has_value())
            {
                const math::vec3 extents = bounds->extents();
                desc.center = bounds->center();
                switch (settings.shape)
                {
                case collider_shape::box:
                    desc.half_extents = extents;
                    break;
                case collider_shape::sphere:
                    desc.radius = max_component(extents);
                    break;
                case collider_shape::capsule:
                    desc.radius = std::max(extents.x, extents.y);
                    desc.half_height = std::max(extents.z - desc.radius, 0.0f);
                    break;
                case collider_shape::convex_hull:
                    desc.points = box_corners(desc.center, extents);
                    desc.center = math::vec3{};
                    break;
                case collider_shape::heightfield:
                    break;
                }
            }
            else if (settings.shape == collider_shape::convex_hull)
            {
                desc.points = settings.points;
                if (desc.points.empty())
                {
                    desc.points = box_corners(math::vec3{}, settings.half_extents);
                }
            }

            // Into body space: the body carries the node's world position and
            // rotation, the shape its world scale.
            const math::vec3 size = abs_components(scale);
            desc.center = desc.center * scale;
            switch (desc.kind)
            {
            case collider_shape::box:
            {
                const math::vec3 half = abs_components(desc.half_extents) * size;
                desc.half_extents = math::vec3{
                    std::max(half.x, k_min_extent), std::max(half.y, k_min_extent), std::max(half.z, k_min_extent)};
                break;
            }
            case collider_shape::sphere:
                desc.radius = std::max(std::fabs(desc.radius) * max_component(size), k_min_extent);
                break;
            case collider_shape::capsule:
                desc.radius = std::max(std::fabs(desc.radius) * std::max(size.x, size.y), k_min_extent);
                desc.half_height = std::fabs(desc.half_height) * size.z;
                break;
            case collider_shape::convex_hull:
                for (math::vec3& point : desc.points)
                {
                    point = point * scale;
                }
                break;
            case collider_shape::heightfield:
                break;
            }
            return desc;
        }

        JPH::ShapeRefC create_shape(JPH::ShapeSettings& settings, const char* what)
        {
            // Settings built on the stack are reference counted objects that
            // nothing else owns.
            settings.SetEmbedded();
            const JPH::ShapeSettings::ShapeResult result = settings.Create();
            if (result.HasError())
            {
                LOG_WRN("Physics: cannot build a %s shape: %s", what, result.GetError().c_str());
                return nullptr;
            }
            return result.Get();
        }

        // The heightfield of @p owner's terrain, at the size, height scale
        // and node scale @p desc carries: its samples in the order Jolt
        // takes them, column x along its X axis and row y along its Z axis,
        // which build_shape turns to the engine's -Y, so that the first row
        // lies along the terrain's +Y edge. @p editable receives the shape
        // when an edit can rewrite its samples in place, which Jolt does
        // not allow a heightfield with no solid sample.
        JPH::ShapeRefC
        build_heightfield(const shape_desc& desc, runtime::node* owner, JPH::Ref<JPH::HeightFieldShape>* editable)
        {
            const runtime::terrain_component* terrain =
                owner != nullptr ? owner->get_component<runtime::terrain_component>() : nullptr;
            if (terrain == nullptr || !terrain->heightfield().valid())
            {
                return nullptr;
            }
            const assets::terrain_heightfield field = terrain->heightfield();
            const uint32_t resolution = field.heights->resolution;
            std::vector<float> heights(static_cast<std::size_t>(resolution) * resolution);
            assets::terrain_collision_heights(field,
                                              terrain->splat_map(),
                                              assets::terrain_rect{0, 0, resolution, resolution},
                                              JPH::HeightFieldShapeConstants::cNoCollisionValue,
                                              heights);
            const float spacing = field.spacing();
            const float half = field.size * 0.5f;
            const math::vec3& scale = desc.terrain_scale;
            JPH::HeightFieldShapeSettings settings{heights.data(),
                                                   JPH::Vec3{-half * scale.x, 0.0f, -half * scale.y},
                                                   JPH::Vec3{spacing * scale.x, scale.z, spacing * scale.y},
                                                   resolution};
            // The range an edit may take the heights to without building
            // the shape again: the terrain's bottom to its top.
            settings.mMinHeightValue = std::min(0.0f, field.height_scale);
            settings.mMaxHeightValue = std::max(0.0f, field.height_scale);
            settings.SetEmbedded();
            const JPH::ShapeSettings::ShapeResult result = settings.Create();
            if (result.HasError())
            {
                LOG_WRN("Physics: cannot build a heightfield shape: %s", result.GetError().c_str());
                return nullptr;
            }
            const bool solid =
                std::any_of(heights.begin(),
                            heights.end(),
                            [](float height) { return height != JPH::HeightFieldShapeConstants::cNoCollisionValue; });
            if (editable != nullptr && solid)
            {
                *editable = static_cast<JPH::HeightFieldShape*>(result.Get().GetPtr());
            }
            return result.Get();
        }

        // Builds the Jolt shape for @p desc. @p drawn receives what the debug
        // draw should show — @p desc itself, unless it had to fall back (a
        // degenerate hull becomes its bounding box, a capsule without a
        // cylinder a sphere). A heightfield is built from @p owner's terrain,
        // and @p heightfield receives it (build_heightfield) or, for any
        // other shape, null.
        JPH::ShapeRefC build_shape(const shape_desc& desc,
                                   shape_desc& drawn,
                                   runtime::node* owner = nullptr,
                                   JPH::Ref<JPH::HeightFieldShape>* heightfield = nullptr)
        {
            drawn = desc;
            JPH::ShapeRefC shape;
            JPH::Quat rotation = JPH::Quat::sIdentity();
            if (heightfield != nullptr)
            {
                *heightfield = nullptr;
            }
            switch (desc.kind)
            {
            case collider_shape::box:
            {
                JPH::BoxShapeSettings settings{to_jolt(desc.half_extents)};
                shape = create_shape(settings, "box");
                break;
            }
            case collider_shape::sphere:
            {
                JPH::SphereShapeSettings settings{desc.radius};
                shape = create_shape(settings, "sphere");
                break;
            }
            case collider_shape::capsule:
            {
                if (desc.half_height <= k_min_extent)
                {
                    drawn.kind = collider_shape::sphere;
                    JPH::SphereShapeSettings settings{desc.radius};
                    shape = create_shape(settings, "sphere");
                    break;
                }
                // Jolt's capsule runs along its Y axis; the engine's along Z.
                rotation = JPH::Quat::sRotation(JPH::Vec3::sAxisX(), math::half_pi);
                JPH::CapsuleShapeSettings settings{desc.half_height, desc.radius};
                shape = create_shape(settings, "capsule");
                break;
            }
            case collider_shape::convex_hull:
            {
                if (desc.points.size() >= 4)
                {
                    JPH::Array<JPH::Vec3> points;
                    points.reserve(desc.points.size());
                    for (const math::vec3& point : desc.points)
                    {
                        points.push_back(to_jolt(point));
                    }
                    JPH::ConvexHullShapeSettings settings{points};
                    shape = create_shape(settings, "convex hull");
                }
                if (shape != nullptr)
                {
                    // Hull points are already in body space; nothing to offset.
                    return shape;
                }
                // Too few points, or all on a plane: use their bounding box.
                math::aabb bounds{desc.points.empty() ? math::vec3{} : desc.points.front(),
                                  desc.points.empty() ? math::vec3{} : desc.points.front()};
                for (const math::vec3& point : desc.points)
                {
                    bounds = math::merge(bounds, point);
                }
                const math::vec3 half = bounds.extents();
                drawn.kind = collider_shape::box;
                drawn.center = bounds.center();
                drawn.half_extents = math::vec3{
                    std::max(half.x, k_min_extent), std::max(half.y, k_min_extent), std::max(half.z, k_min_extent)};
                JPH::BoxShapeSettings settings{to_jolt(drawn.half_extents)};
                shape = create_shape(settings, "box");
                break;
            }
            case collider_shape::heightfield:
                shape = build_heightfield(desc, owner, heightfield);
                // Jolt's heightfield rises along its Y axis; the engine's
                // terrain along Z.
                rotation = JPH::Quat::sRotation(JPH::Vec3::sAxisX(), math::half_pi);
                break;
            }
            if (shape == nullptr)
            {
                return nullptr;
            }
            if (!is_zero(drawn.center) || rotation != JPH::Quat::sIdentity())
            {
                JPH::RotatedTranslatedShapeSettings settings{to_jolt(drawn.center), rotation, shape.GetPtr()};
                shape = create_shape(settings, "offset");
            }
            return shape;
        }

        JPH::EMotionType to_motion_type(body_type type)
        {
            switch (type)
            {
            case body_type::static_body:
                return JPH::EMotionType::Static;
            case body_type::kinematic_body:
                return JPH::EMotionType::Kinematic;
            case body_type::dynamic_body:
                return JPH::EMotionType::Dynamic;
            }
            return JPH::EMotionType::Static;
        }

        // The body for one node: what it was built from and what was last
        // pushed into it, so each step applies only what changed.
        struct body_record
        {
            runtime::node* owner{nullptr};
            rigidbody_state* rigidbody{nullptr};
            collider_state* collider{nullptr};

            JPH::BodyID body{};
            bool added{false};
            // Neither component is left: the body is gone and the record is
            // dropped at the start of the next step.
            bool released{false};
            // A component came or went; build the body afresh.
            bool rebuild{false};

            // The configuration the current body was created with. A change
            // to any of these rebuilds it.
            bool built_with_rigidbody{false};
            body_type built_type{body_type::static_body};
            bool built_trigger{false};

            // The shape the body carries: as resolved (compared every step),
            // as drawn, and the library object.
            shape_desc shape;
            shape_desc drawn;
            JPH::ShapeRefC jolt_shape;
            // The heightfield inside jolt_shape, whose samples a terrain's
            // edits rewrite in place; null for any other shape.
            JPH::Ref<JPH::HeightFieldShape> heightfield;

            // Material and mass as last applied.
            rigidbody_settings applied{};
            // The surface and the collision layer as last applied.
            float applied_friction{0.5f};
            float applied_restitution{0.0f};
            std::uint64_t applied_surface_tag{0};
            std::uint32_t built_layer{0};

            // The node's world pose as last pushed into the body or written
            // back to the node; a node found elsewhere was moved by game code.
            math::dvec3 synced_position{};
            math::quat synced_rotation{};
            bool kinematic_moving{false};

            // A dynamic body's pose after the previous step and after the
            // latest one; the node is drawn blended between the two.
            math::dvec3 previous_position{};
            math::quat previous_rotation{};
            math::dvec3 current_position{};
            math::quat current_rotation{};
            // The node still has to be moved towards current_*.
            bool interpolating{false};
            bool was_active{false};
        };

        // Puts a body's pose bookkeeping at rest at @p position / @p rotation:
        // nothing to interpolate, and the node is taken to be there.
        void settle_at(body_record& record, const math::dvec3& position, const math::quat& rotation)
        {
            record.synced_position = position;
            record.synced_rotation = rotation;
            record.previous_position = position;
            record.previous_rotation = rotation;
            record.current_position = position;
            record.current_rotation = rotation;
            record.interpolating = false;
            if (record.rigidbody != nullptr)
            {
                record.rigidbody->pose.reset();
            }
        }

        // A character controller's Jolt character: what it was built with and
        // where it was, so its node is drawn blended between the last two
        // steps and a node game code moved is a teleport.
        struct character_record
        {
            runtime::node* owner{nullptr};
            character_state* state{nullptr};
            JPH::Ref<JPH::CharacterVirtual> character;
            // The component is gone; the record is dropped at the start of
            // the next step.
            bool released{false};

            // The dimensions the character's capsule has; a change reshapes
            // it at the first step where the new capsule fits.
            float built_radius{0.0f};
            float built_height{0.0f};
            // The collision layer its sweeps and inner body are on.
            std::uint32_t built_layer{0};
            // The capsule as the debug draw shows it.
            shape_desc drawn;

            math::dvec3 synced_position{};
            math::dvec3 previous_position{};
            math::dvec3 current_position{};
            bool interpolating{false};

            // Standing on a kinematic body at the end of the latest step:
            // the body, its pose before and after the step, and the
            // character's previous and latest positions in the body's frame
            // at those times. Game code places a kinematic body's node once
            // per step, so the node is drawn where the body ends the step;
            // the character is drawn in that frame too, so it does not slide
            // to and fro on the platform between steps.
            bool riding{false};
            JPH::BodyID ride_body{};
            math::dvec3 ride_position{};
            math::quat ride_rotation{};
            math::vec3 ride_previous_local{};
            math::vec3 ride_current_local{};
        };

        // The bodies of one instance collider set (instance_collider_state),
        // a static body per group of capsules.
        struct instance_set_record
        {
            runtime::node* owner{nullptr};
            instance_collider_state* state{nullptr};
            std::vector<JPH::BodyID> bodies;
            // The state's revision and active flag the bodies were built
            // for; none until the first step after the set was attached.
            std::optional<std::uint64_t> built_revision;
            bool built_active{false};
            // The component is gone; the record is dropped at the start of
            // the next step.
            bool released{false};
        };

        // The shape of @p capsules, upright capsules in world space: one
        // placed capsule, or a static compound of them; null for none.
        // Capsules of a size share one shape.
        JPH::ShapeRefC build_instance_group(const std::vector<instance_capsule>& capsules)
        {
            // Jolt's capsule runs along its Y axis; the engine's along Z.
            const JPH::Quat upright = JPH::Quat::sRotation(JPH::Vec3::sAxisX(), math::half_pi);
            std::vector<std::pair<std::pair<float, float>, JPH::RefConst<JPH::Shape>>> shapes;
            JPH::StaticCompoundShapeSettings compound;
            for (const instance_capsule& capsule : capsules)
            {
                const float radius = std::max(capsule.radius, k_min_extent);
                const float half_height = std::max(0.5f * capsule.height - radius, 0.0f);
                const std::pair<float, float> size{radius, half_height};
                auto shared =
                    std::find_if(shapes.begin(), shapes.end(), [&](const auto& entry) { return entry.first == size; });
                if (shared == shapes.end())
                {
                    JPH::RefConst<JPH::Shape> made;
                    if (half_height > k_min_extent)
                    {
                        made = new JPH::CapsuleShape(half_height, radius);
                    }
                    else
                    {
                        made = new JPH::SphereShape(radius);
                    }
                    shapes.emplace_back(size, made);
                    shared = std::prev(shapes.end());
                }
                const math::vec3 center = capsule.base + math::vec3{0.0f, 0.0f, radius + half_height};
                compound.AddShape(to_jolt(center),
                                  half_height > k_min_extent ? upright : JPH::Quat::sIdentity(),
                                  shared->second.GetPtr());
            }
            if (compound.mSubShapes.empty())
            {
                return nullptr;
            }
            if (compound.mSubShapes.size() == 1)
            {
                // A compound holds two shapes at least.
                const JPH::CompoundShapeSettings::SubShapeSettings& only = compound.mSubShapes.front();
                JPH::RotatedTranslatedShapeSettings placed{only.mPosition, only.mRotation, only.mShapePtr.GetPtr()};
                return create_shape(placed, "instance collider");
            }
            return create_shape(compound, "instance collider");
        }

        // Stops a character that is not asked to move from sliding down
        // ground it can walk on, as gravity would otherwise make it creep.
        struct character_contacts final : JPH::CharacterContactListener
        {
            // Set before each character's update: false while it stands on
            // something and the game asks it for no walking velocity.
            bool allow_sliding{true};

            void OnContactSolve(const JPH::CharacterVirtual* character,
                                const JPH::BodyID& /*body*/,
                                const JPH::SubShapeID& /*sub_shape*/,
                                JPH::RVec3Arg /*contact_position*/,
                                JPH::Vec3Arg contact_normal,
                                JPH::Vec3Arg contact_velocity,
                                const JPH::PhysicsMaterial* /*material*/,
                                JPH::Vec3Arg /*character_velocity*/,
                                JPH::Vec3& new_character_velocity) override
            {
                if (!allow_sliding && contact_velocity.IsNearZero() && !character->IsSlopeTooSteep(contact_normal))
                {
                    new_character_velocity = JPH::Vec3::sZero();
                }
            }
        };

        // The engine's up axis, along which a character stands.
        constexpr math::vec3 k_character_up{0.0f, 0.0f, 1.0f};

        // The capsule of a character of @p settings, its lowest point at the origin.
        shape_desc character_capsule(const character_settings& settings)
        {
            shape_desc desc;
            desc.kind = collider_shape::capsule;
            desc.radius = std::max(settings.radius, k_min_extent);
            const float height = std::max(settings.height, 2.0f * desc.radius);
            desc.half_height = 0.5f * height - desc.radius;
            desc.center = k_character_up * (0.5f * height);
            return desc;
        }

        bool position_moved(const math::dvec3& node_position, const math::dvec3& position)
        {
            const math::dvec3 delta = node_position - position;
            return math::dot(delta, delta) > k_position_tolerance * k_position_tolerance;
        }

        ground_state from_jolt(JPH::CharacterBase::EGroundState state)
        {
            switch (state)
            {
            case JPH::CharacterBase::EGroundState::OnGround:
                return ground_state::on_ground;
            case JPH::CharacterBase::EGroundState::OnSteepGround:
                return ground_state::on_steep_ground;
            case JPH::CharacterBase::EGroundState::NotSupported:
                return ground_state::not_supported;
            case JPH::CharacterBase::EGroundState::InAir:
                break;
            }
            return ground_state::in_air;
        }

        // The collision layer of @p record's body.
        std::uint32_t layer_of(const body_record& record)
        {
            return record.collider != nullptr ? record.collider->settings.layer : 0;
        }

        // What a body's surface rubs and bounces with: its collider's
        // material, else its rigidbody's friction and restitution with the
        // default modes.
        struct surface
        {
            float friction{0.5f};
            float restitution{0.0f};
            std::uint64_t tag{0};
        };

        surface surface_of(const body_record& record, const rigidbody_settings& settings)
        {
            const std::shared_ptr<const physics_material>& chosen =
                record.collider != nullptr ? record.collider->settings.material : nullptr;
            if (chosen == nullptr)
            {
                return surface{settings.friction, settings.restitution, 0};
            }
            const assets::physics_material& values = chosen->settings;
            return surface{
                values.friction, values.restitution, surface_tag(values.friction_combine, values.restitution_combine)};
        }

        bool record_active(const body_record& record)
        {
            return (record.rigidbody == nullptr || record.rigidbody->active) &&
                   (record.collider == nullptr || record.collider->active);
        }

        rigidbody_settings static_settings()
        {
            rigidbody_settings settings;
            settings.type = body_type::static_body;
            return settings;
        }

        std::uint32_t raw_id(const JPH::BodyID& id)
        {
            return id.GetIndexAndSequenceNumber();
        }

        std::uint64_t pair_key(std::uint32_t first, std::uint32_t second)
        {
            return (std::uint64_t{first} << 32) | std::uint64_t{second};
        }

        std::uint64_t sub_shape_key(const JPH::SubShapeID& first, const JPH::SubShapeID& second)
        {
            return (std::uint64_t{first.GetValue()} << 32) | std::uint64_t{second.GetValue()};
        }

        enum class raw_kind : std::uint8_t
        {
            added,
            persisted,
            removed,
        };

        // One contact callback, as recorded on whichever worker thread made
        // it. Jolt orders body 1 before body 2 by id in every callback.
        struct raw_contact
        {
            raw_kind kind{raw_kind::added};
            std::uint32_t body1{0};
            std::uint32_t body2{0};
            std::uint64_t sub_shapes{0};
            bool trigger{false};
            bool body1_is_trigger{false};
            math::vec3 point1{};
            math::vec3 point2{};
            math::vec3 normal{};
            // For an added contact, the impulse the bodies met with (see
            // collision_event::impulse); 0 otherwise.
            float impulse{0.0f};
        };

        // Buffers the callbacks for the main thread. They arrive concurrently
        // from the physics workers while every body is locked, so nothing
        // here may touch the bodies beyond reading what the callback passes.
        struct contact_recorder final : JPH::ContactListener
        {
            // Triggers only detect solid bodies (two dynamic or kinematic
            // triggers would otherwise report each other).
            JPH::ValidateResult OnContactValidate(const JPH::Body& body1,
                                                  const JPH::Body& body2,
                                                  JPH::RVec3Arg /*base_offset*/,
                                                  const JPH::CollideShapeResult& /*result*/) override
            {
                if (body1.IsSensor() && body2.IsSensor())
                {
                    return JPH::ValidateResult::RejectAllContactsForThisBodyPair;
                }
                // Bodies a joint ties together do not collide unless the
                // joint lets them.
                if (!joined.empty())
                {
                    const std::uint32_t first = raw_id(body1.GetID());
                    const std::uint32_t second = raw_id(body2.GetID());
                    if (joined.contains(pair_key(std::min(first, second), std::max(first, second))))
                    {
                        return JPH::ValidateResult::RejectAllContactsForThisBodyPair;
                    }
                }
                return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
            }

            void OnContactAdded(const JPH::Body& body1,
                                const JPH::Body& body2,
                                const JPH::ContactManifold& manifold,
                                JPH::ContactSettings& /*settings*/) override
            {
                record(raw_kind::added, body1, body2, manifold);
            }

            void OnContactPersisted(const JPH::Body& body1,
                                    const JPH::Body& body2,
                                    const JPH::ContactManifold& manifold,
                                    JPH::ContactSettings& /*settings*/) override
            {
                record(raw_kind::persisted, body1, body2, manifold);
            }

            void OnContactRemoved(const JPH::SubShapeIDPair& pair) override
            {
                raw_contact contact;
                contact.kind = raw_kind::removed;
                contact.body1 = raw_id(pair.GetBody1ID());
                contact.body2 = raw_id(pair.GetBody2ID());
                contact.sub_shapes = sub_shape_key(pair.GetSubShapeID1(), pair.GetSubShapeID2());
                const std::lock_guard<std::mutex> lock{m_mutex};
                m_buffer.push_back(contact);
            }

            // The pairs of bodies (pair_key of their raw ids, the lower
            // first) that may not collide, each with how many joints keep it
            // so. Changed on the main thread between steps only, and read
            // concurrently by the workers during one.
            std::unordered_map<std::uint64_t, int> joined;

            // Hands the buffered callbacks to the caller and starts afresh.
            std::vector<raw_contact> take()
            {
                std::vector<raw_contact> out;
                const std::lock_guard<std::mutex> lock{m_mutex};
                out.swap(m_buffer);
                return out;
            }

        private:
            // The closing speed along the contact normal times the pair's
            // reduced mass, a static or kinematic body counting as
            // infinitely heavy: the impulse that stops the two meeting,
            // read before the solver acts on it.
            static float meeting_impulse(const JPH::Body& body1,
                                         const JPH::Body& body2,
                                         JPH::RVec3Arg point,
                                         const JPH::ContactManifold& manifold)
            {
                const float inverse1 = body1.IsDynamic() ? body1.GetMotionProperties()->GetInverseMass() : 0.0f;
                const float inverse2 = body2.IsDynamic() ? body2.GetMotionProperties()->GetInverseMass() : 0.0f;
                if (!(inverse1 + inverse2 > 0.0f))
                {
                    return 0.0f;
                }
                const JPH::Vec3 relative = body1.GetPointVelocity(point) - body2.GetPointVelocity(point);
                const float closing = relative.Dot(manifold.mWorldSpaceNormal);
                return closing > 0.0f ? closing / (inverse1 + inverse2) : 0.0f;
            }

            void
            record(raw_kind kind, const JPH::Body& body1, const JPH::Body& body2, const JPH::ContactManifold& manifold)
            {
                raw_contact contact;
                contact.kind = kind;
                contact.body1 = raw_id(body1.GetID());
                contact.body2 = raw_id(body2.GetID());
                contact.sub_shapes = sub_shape_key(manifold.mSubShapeID1, manifold.mSubShapeID2);
                contact.trigger = body1.IsSensor() || body2.IsSensor();
                contact.body1_is_trigger = body1.IsSensor();
                contact.normal = from_jolt(manifold.mWorldSpaceNormal);
                const JPH::uint count = static_cast<JPH::uint>(manifold.mRelativeContactPointsOn1.size());
                if (count > 0)
                {
                    // The centre of the contact patch.
                    JPH::Vec3 sum1 = JPH::Vec3::sZero();
                    JPH::Vec3 sum2 = JPH::Vec3::sZero();
                    for (JPH::uint i = 0; i < count; ++i)
                    {
                        sum1 += manifold.mRelativeContactPointsOn1[i];
                        sum2 += manifold.mRelativeContactPointsOn2[i];
                    }
                    const float scale = 1.0f / static_cast<float>(count);
                    contact.point1 = from_jolt_position(manifold.mBaseOffset + sum1 * scale);
                    contact.point2 = from_jolt_position(manifold.mBaseOffset + sum2 * scale);
                    if (kind == raw_kind::added && !contact.trigger)
                    {
                        contact.impulse = meeting_impulse(body1, body2, manifold.mBaseOffset + sum1 * scale, manifold);
                    }
                }
                const std::lock_guard<std::mutex> lock{m_mutex};
                m_buffer.push_back(contact);
            }

            std::mutex m_mutex;
            std::vector<raw_contact> m_buffer;
        };

        // A body pair in contact, tracked across steps to turn the library's
        // per-sub-shape callbacks into enter / stay / exit.
        struct contact_pair
        {
            std::uint32_t body1{0};
            std::uint32_t body2{0};
            // The sub-shape pairs currently touching.
            std::vector<std::uint64_t> sub_shapes;
            bool trigger{false};
            bool body1_is_trigger{false};
            // enter has been reported and exit has not.
            bool reported{false};
            // Both bodies fell asleep touching: the library drops the
            // contact, the pair stays in contact silently.
            bool dormant{false};
            // Added or persisted this step.
            bool touched{false};
            math::vec3 point1{};
            math::vec3 point2{};
            math::vec3 normal{};
            // The largest impulse of this step's added contacts.
            float impulse{0.0f};
        };

        struct pending_event
        {
            std::uint64_t key{0};
            contact_phase phase{contact_phase::enter};
            std::uint32_t body1{0};
            std::uint32_t body2{0};
            bool trigger{false};
            bool body1_is_trigger{false};
            math::vec3 point1{};
            math::vec3 point2{};
            math::vec3 normal{};
            float impulse{0.0f};
        };

        void add_segment(std::vector<math::vec3>& positions,
                         std::vector<math::vec3>& colors,
                         const math::vec3& from,
                         const math::vec3& to,
                         const math::vec3& color)
        {
            positions.push_back(from);
            positions.push_back(to);
            colors.push_back(color);
            colors.push_back(color);
        }

        // The twelve edges of the box whose @p corners are indexed with bit 0
        // on X, bit 1 on Y and bit 2 on Z (the layout of box_corners).
        void add_box(std::vector<math::vec3>& positions,
                     std::vector<math::vec3>& colors,
                     const std::array<math::vec3, 8>& corners,
                     const math::vec3& color)
        {
            static constexpr std::array<std::array<std::size_t, 2>, 12> edges{
                {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7}, {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}}};
            for (const auto& edge : edges)
            {
                add_segment(positions, colors, corners[edge[0]], corners[edge[1]], color);
            }
        }

        // An arc of @p radius around @p center in the plane of the unit axes
        // @p u and @p v, from angle @p start to @p end (radians from @p u).
        void add_arc(std::vector<math::vec3>& positions,
                     std::vector<math::vec3>& colors,
                     const math::vec3& center,
                     const math::vec3& u,
                     const math::vec3& v,
                     float radius,
                     float start,
                     float end,
                     int segments,
                     const math::vec3& color)
        {
            math::vec3 previous = center + (u * std::cos(start) + v * std::sin(start)) * radius;
            for (int i = 1; i <= segments; ++i)
            {
                const float angle = start + (end - start) * static_cast<float>(i) / static_cast<float>(segments);
                const math::vec3 next = center + (u * std::cos(angle) + v * std::sin(angle)) * radius;
                add_segment(positions, colors, previous, next, color);
                previous = next;
            }
        }

        // A capsule around @p center along the third of the unit @p axes: a
        // cylinder reaching @p half_height either side, capped by hemispheres
        // of @p radius.
        void add_capsule(std::vector<math::vec3>& positions,
                         std::vector<math::vec3>& colors,
                         const math::vec3& center,
                         const std::array<math::vec3, 3>& axes,
                         float radius,
                         float half_height,
                         const math::vec3& color)
        {
            const auto& [x_axis, y_axis, z_axis] = axes;
            const math::vec3 top = center + z_axis * half_height;
            const math::vec3 bottom = center - z_axis * half_height;
            const int half = k_circle_segments / 2;
            add_arc(positions, colors, top, x_axis, y_axis, radius, 0.0f, math::two_pi, k_circle_segments, color);
            add_arc(positions, colors, bottom, x_axis, y_axis, radius, 0.0f, math::two_pi, k_circle_segments, color);
            add_arc(positions, colors, top, x_axis, z_axis, radius, 0.0f, math::pi, half, color);
            add_arc(positions, colors, top, y_axis, z_axis, radius, 0.0f, math::pi, half, color);
            add_arc(positions, colors, bottom, x_axis, z_axis, radius, math::pi, math::two_pi, half, color);
            add_arc(positions, colors, bottom, y_axis, z_axis, radius, math::pi, math::two_pi, half, color);
            for (const math::vec3& side : {x_axis, -x_axis, y_axis, -y_axis})
            {
                add_segment(positions, colors, top + side * radius, bottom + side * radius, color);
            }
        }

        math::vec3 debug_color(const body_record& record, bool awake)
        {
            if (record.built_trigger)
            {
                return math::vec3{1.0f, 0.8f, 0.2f};
            }
            switch (record.built_type)
            {
            case body_type::static_body:
                return math::vec3{0.7f, 0.7f, 0.7f};
            case body_type::kinematic_body:
                return math::vec3{0.3f, 0.6f, 1.0f};
            case body_type::dynamic_body:
                return awake ? math::vec3{0.2f, 1.0f, 0.3f} : math::vec3{0.25f, 0.5f, 0.3f};
            }
            return math::vec3{1.0f, 1.0f, 1.0f};
        }

        // A joint's Jolt constraint: what it was made with, and the frames it
        // is made from. The second body's frame comes from the settings (in
        // the owner's space); the first body's is taken once, from where the
        // second's is, and kept until the joint's kind, frame or connected
        // node changes, so remaking the joint (a body rebuilt, a node
        // enabled again) keeps its rest position.
        struct joint_record
        {
            runtime::node* owner{nullptr};
            joint_state* state{nullptr};
            // The component is gone; the record is dropped at the start of
            // the next step.
            bool released{false};

            JPH::Ref<JPH::TwoBodyConstraint> constraint;
            // The bodies it ties: the connected node's (invalid for the
            // world) and the owner's.
            JPH::BodyID body1{};
            JPH::BodyID body2{};
            // The pair kept from colliding while the constraint is in the
            // simulation, if any.
            std::optional<std::uint64_t> joined_pair;
            // The settings the constraint was made with.
            joint_settings built;

            // The first body's frame in its own space (world space for the
            // world), the settings and connected node it was taken with, and
            // how far apart the anchors were then.
            bool captured{false};
            joint_settings captured_with;
            runtime::node_handle captured_connected{};
            math::vec3 local_position1{};
            math::quat local_rotation1{};
            float captured_distance{0.0f};
            // The second body's frame in its own space, from the settings
            // and the owner's scale.
            math::vec3 local_position2{};
            math::quat local_rotation2{};

            // The node the connected name was last resolved to, and the
            // name, so the scene is searched again only when the name
            // changes or the node is gone.
            std::string resolved_name;
            runtime::node_handle resolved{};

            // A warning about what the joint is missing was logged; reset
            // once it is made.
            bool warned{false};
        };

        math::vec3 joint_color()
        {
            return math::vec3{1.0f, 0.3f, 1.0f};
        }

        math::vec3 joint_limit_color()
        {
            return math::vec3{1.0f, 0.85f, 0.2f};
        }

        float to_radians(float degrees)
        {
            return degrees * (math::pi / 180.0f);
        }

        float to_degrees(float radians)
        {
            return radians * (180.0f / math::pi);
        }

        math::vec3 to_radians(const math::vec3& degrees)
        {
            return degrees * (math::pi / 180.0f);
        }

        // The rotation of a joint frame whose first axis is @p axis and whose
        // second is @p normal made perpendicular to it.
        math::quat joint_frame(const math::vec3& axis, const math::vec3& normal)
        {
            const float axis_length = math::length(axis);
            const math::vec3 x = axis_length > 1.0e-6f ? axis / axis_length : math::vec3{0.0f, 0.0f, 1.0f};
            math::vec3 y = normal - x * math::dot(normal, x);
            if (math::length(y) < 1.0e-4f)
            {
                // The normal is missing or along the axis: take any perpendicular.
                const math::vec3 other =
                    std::fabs(x.x) < 0.9f ? math::vec3{1.0f, 0.0f, 0.0f} : math::vec3{0.0f, 1.0f, 0.0f};
                y = other - x * math::dot(other, x);
            }
            y = math::normalize(y);
            return math::quat_from_basis(x, y, math::cross(x, y));
        }

        // Whether a joint of @p a is made from the frames of one of @p b.
        bool same_joint_frame(const joint_settings& a, const joint_settings& b)
        {
            return a.type == b.type && a.connected == b.connected && a.anchor == b.anchor && a.axis == b.axis &&
                   a.normal == b.normal && a.auto_connected_anchor == b.auto_connected_anchor &&
                   a.connected_anchor == b.connected_anchor;
        }

        // Whether a constraint made with @p a stands for @p b but for its
        // motor's mode and targets.
        bool same_joint_build(const joint_settings& a, const joint_settings& b)
        {
            return same_joint_frame(a, b) && a.collide_connected == b.collide_connected &&
                   a.limits_enabled == b.limits_enabled && a.limit_min == b.limit_min && a.limit_max == b.limit_max &&
                   a.min_distance == b.min_distance && a.max_distance == b.max_distance &&
                   a.cone_angle_y == b.cone_angle_y && a.cone_angle_z == b.cone_angle_z && a.twist_min == b.twist_min &&
                   a.twist_max == b.twist_max && a.linear_min == b.linear_min && a.linear_max == b.linear_max &&
                   a.angular_min == b.angular_min && a.angular_max == b.angular_max && a.free_axes == b.free_axes &&
                   a.limit_spring_frequency == b.limit_spring_frequency &&
                   a.limit_spring_damping == b.limit_spring_damping && a.motor_max_force == b.motor_max_force &&
                   a.motor_max_torque == b.motor_max_torque && a.motor_frequency == b.motor_frequency &&
                   a.motor_damping == b.motor_damping;
        }

        bool same_joint_motor(const joint_settings& a, const joint_settings& b)
        {
            const auto same_rotation = [](const math::quat& p, const math::quat& q)
            { return p.w == q.w && p.x == q.x && p.y == q.y && p.z == q.z; };
            return a.motor == b.motor && a.motor_target == b.motor_target &&
                   same_rotation(a.motor_target_rotation, b.motor_target_rotation) &&
                   a.motor_target_angular_velocity == b.motor_target_angular_velocity &&
                   a.motor_target_position == b.motor_target_position &&
                   a.motor_target_velocity == b.motor_target_velocity;
        }

        JPH::EMotorState to_motor_state(motor_mode mode)
        {
            switch (mode)
            {
            case motor_mode::off:
                break;
            case motor_mode::velocity:
                return JPH::EMotorState::Velocity;
            case motor_mode::position:
                return JPH::EMotorState::Position;
            }
            return JPH::EMotorState::Off;
        }

        JPH::MotorSettings motor_settings_of(const joint_settings& settings)
        {
            JPH::MotorSettings motor;
            motor.mSpringSettings.mFrequency = std::max(settings.motor_frequency, 0.0f);
            motor.mSpringSettings.mDamping = std::max(settings.motor_damping, 0.0f);
            motor.SetForceLimit(std::max(settings.motor_max_force, 0.0f));
            motor.SetTorqueLimit(std::max(settings.motor_max_torque, 0.0f));
            return motor;
        }

        JPH::SpringSettings limit_spring_of(const joint_settings& settings)
        {
            JPH::SpringSettings spring;
            spring.mFrequency = std::max(settings.limit_spring_frequency, 0.0f);
            spring.mDamping = std::max(settings.limit_spring_damping, 0.0f);
            return spring;
        }

        // A joint frame in world space: its point and the rotation whose
        // columns are its three axes.
        struct joint_world_frame
        {
            math::dvec3 position{};
            math::quat rotation{};

            math::vec3 axis(int index) const
            {
                const math::vec3 unit = index == 0   ? math::vec3{1.0f, 0.0f, 0.0f}
                                        : index == 1 ? math::vec3{0.0f, 1.0f, 0.0f}
                                                     : math::vec3{0.0f, 0.0f, 1.0f};
                return rotation * unit;
            }
        };

        // The library's settings for a joint of @p settings between the
        // world-space frames @p frame1 and @p frame2, the anchors having been
        // @p captured_distance apart when the joint was first made.
        JPH::Ref<JPH::TwoBodyConstraintSettings> constraint_settings(const joint_settings& settings,
                                                                     const joint_world_frame& frame1,
                                                                     const joint_world_frame& frame2,
                                                                     float captured_distance)
        {
            const JPH::RVec3 point1 = to_jolt_position(frame1.position);
            const JPH::RVec3 point2 = to_jolt_position(frame2.position);
            const JPH::Vec3 x1 = to_jolt(frame1.axis(0));
            const JPH::Vec3 y1 = to_jolt(frame1.axis(1));
            const JPH::Vec3 x2 = to_jolt(frame2.axis(0));
            const JPH::Vec3 y2 = to_jolt(frame2.axis(1));
            const JPH::SpringSettings limit_spring = limit_spring_of(settings);
            const JPH::MotorSettings motor = motor_settings_of(settings);
            switch (settings.type)
            {
            case joint_type::fixed:
            {
                auto fixed = new JPH::FixedConstraintSettings();
                fixed->mPoint1 = point1;
                fixed->mAxisX1 = x1;
                fixed->mAxisY1 = y1;
                fixed->mPoint2 = point2;
                fixed->mAxisX2 = x2;
                fixed->mAxisY2 = y2;
                return fixed;
            }
            case joint_type::hinge:
            {
                auto hinge = new JPH::HingeConstraintSettings();
                hinge->mPoint1 = JPH::RVec3{point1};
                hinge->mHingeAxis1 = x1;
                hinge->mNormalAxis1 = y1;
                hinge->mPoint2 = JPH::RVec3{point2};
                hinge->mHingeAxis2 = x2;
                hinge->mNormalAxis2 = y2;
                if (settings.limits_enabled)
                {
                    hinge->mLimitsMin = std::clamp(to_radians(settings.limit_min), -math::pi, 0.0f);
                    hinge->mLimitsMax = std::clamp(to_radians(settings.limit_max), 0.0f, math::pi);
                }
                hinge->mLimitsSpringSettings = limit_spring;
                hinge->mMotorSettings = motor;
                return hinge;
            }
            case joint_type::slider:
            {
                auto slider = new JPH::SliderConstraintSettings();
                slider->mPoint1 = point1;
                slider->mSliderAxis1 = x1;
                slider->mNormalAxis1 = y1;
                slider->mPoint2 = point2;
                slider->mSliderAxis2 = x2;
                slider->mNormalAxis2 = y2;
                if (settings.limits_enabled)
                {
                    slider->mLimitsMin = std::min(settings.limit_min, 0.0f);
                    slider->mLimitsMax = std::max(settings.limit_max, 0.0f);
                }
                slider->mLimitsSpringSettings = limit_spring;
                slider->mMotorSettings = motor;
                return slider;
            }
            case joint_type::distance:
            {
                auto distance = new JPH::DistanceConstraintSettings();
                distance->mPoint1 = point1;
                distance->mPoint2 = point2;
                const float min_distance = settings.min_distance < 0.0f ? captured_distance : settings.min_distance;
                const float max_distance = settings.max_distance < 0.0f ? captured_distance : settings.max_distance;
                distance->mMinDistance = std::min(min_distance, max_distance);
                distance->mMaxDistance = max_distance;
                distance->mLimitsSpringSettings = limit_spring;
                return distance;
            }
            case joint_type::cone:
            {
                auto cone = new JPH::SwingTwistConstraintSettings();
                cone->mPosition1 = JPH::RVec3{point1};
                cone->mTwistAxis1 = x1;
                cone->mPlaneAxis1 = y1;
                cone->mPosition2 = JPH::RVec3{point2};
                cone->mTwistAxis2 = x2;
                cone->mPlaneAxis2 = y2;
                // The library swings about its plane axis (the frame's second)
                // by the plane angle and about its normal axis (the third) by
                // the normal angle.
                cone->mPlaneHalfConeAngle = std::clamp(to_radians(settings.cone_angle_y), 0.0f, math::pi);
                cone->mNormalHalfConeAngle = std::clamp(to_radians(settings.cone_angle_z), 0.0f, math::pi);
                const float twist_min = std::clamp(to_radians(settings.twist_min), -math::pi, math::pi);
                const float twist_max = std::clamp(to_radians(settings.twist_max), -math::pi, math::pi);
                cone->mTwistMinAngle = std::min(twist_min, twist_max);
                cone->mTwistMaxAngle = twist_max;
                cone->mSwingMotorSettings = motor;
                cone->mTwistMotorSettings = motor;
                return cone;
            }
            case joint_type::six_dof:
            {
                using axis = JPH::SixDOFConstraintSettings::EAxis;
                auto six = new JPH::SixDOFConstraintSettings();
                six->mPosition1 = point1;
                six->mAxisX1 = x1;
                six->mAxisY1 = y1;
                six->mPosition2 = point2;
                six->mAxisX2 = x2;
                six->mAxisY2 = y2;
                six->mSwingType = JPH::ESwingType::Pyramid;
                const std::array<float, 6> lows{settings.linear_min.x,
                                                settings.linear_min.y,
                                                settings.linear_min.z,
                                                to_radians(settings.angular_min.x),
                                                to_radians(settings.angular_min.y),
                                                to_radians(settings.angular_min.z)};
                const std::array<float, 6> highs{settings.linear_max.x,
                                                 settings.linear_max.y,
                                                 settings.linear_max.z,
                                                 to_radians(settings.angular_max.x),
                                                 to_radians(settings.angular_max.y),
                                                 to_radians(settings.angular_max.z)};
                for (int index = 0; index < axis::Num; ++index)
                {
                    const auto which = static_cast<axis>(index);
                    const bool rotation = index >= axis::NumTranslation;
                    if ((settings.free_axes & (1u << static_cast<unsigned>(index))) != 0)
                    {
                        six->MakeFreeAxis(which);
                    }
                    else if (lows[index] < highs[index])
                    {
                        const float low = rotation ? std::clamp(lows[index], -math::pi, math::pi) : lows[index];
                        const float high = rotation ? std::clamp(highs[index], -math::pi, math::pi) : highs[index];
                        six->SetLimitedAxis(which, low, high);
                    }
                    else
                    {
                        six->MakeFixedAxis(which);
                    }
                    six->mMotorSettings[index] = motor;
                }
                for (int index = 0; index < axis::NumTranslation; ++index)
                {
                    six->mLimitsSpringSettings[index] = limit_spring;
                }
                return six;
            }
            }
            return nullptr;
        }

        // Sets @p constraint's motor (a joint of @p settings) going, or off.
        void apply_motor(JPH::TwoBodyConstraint& constraint, const joint_settings& settings)
        {
            const JPH::EMotorState state = to_motor_state(settings.motor);
            const bool velocity = settings.motor == motor_mode::velocity;
            switch (settings.type)
            {
            case joint_type::hinge:
            {
                auto& hinge = static_cast<JPH::HingeConstraint&>(constraint);
                if (velocity)
                {
                    hinge.SetTargetAngularVelocity(to_radians(settings.motor_target));
                }
                else
                {
                    hinge.SetTargetAngle(to_radians(settings.motor_target));
                }
                hinge.SetMotorState(state);
                break;
            }
            case joint_type::slider:
            {
                auto& slider = static_cast<JPH::SliderConstraint&>(constraint);
                if (velocity)
                {
                    slider.SetTargetVelocity(settings.motor_target);
                }
                else
                {
                    slider.SetTargetPosition(settings.motor_target);
                }
                slider.SetMotorState(state);
                break;
            }
            case joint_type::cone:
            {
                auto& cone = static_cast<JPH::SwingTwistConstraint&>(constraint);
                cone.SetTargetAngularVelocityCS(to_jolt(to_radians(settings.motor_target_angular_velocity)));
                cone.SetTargetOrientationCS(to_jolt(settings.motor_target_rotation));
                cone.SetSwingMotorState(state);
                cone.SetTwistMotorState(state);
                break;
            }
            case joint_type::six_dof:
            {
                using axis = JPH::SixDOFConstraintSettings::EAxis;
                auto& six = static_cast<JPH::SixDOFConstraint&>(constraint);
                six.SetTargetVelocityCS(to_jolt(settings.motor_target_velocity));
                six.SetTargetAngularVelocityCS(to_jolt(to_radians(settings.motor_target_angular_velocity)));
                six.SetTargetPositionCS(to_jolt(settings.motor_target_position));
                six.SetTargetOrientationCS(to_jolt(settings.motor_target_rotation));
                for (int index = 0; index < axis::Num; ++index)
                {
                    const auto which = static_cast<axis>(index);
                    six.SetMotorState(which, six.IsFixedAxis(which) ? JPH::EMotorState::Off : state);
                }
                break;
            }
            case joint_type::fixed:
            case joint_type::distance:
                break;
            }
        }

        // A vehicle's Jolt constraint, the body it carries and the settings
        // and collision layer it was made with; any change makes it again.
        struct vehicle_record
        {
            runtime::node* owner{nullptr};
            vehicle_state* state{nullptr};
            // The component is gone; the record is dropped at the start of
            // the next step.
            bool released{false};

            JPH::Ref<JPH::VehicleConstraint> constraint;
            JPH::BodyID body{};
            vehicle_settings built;
            std::uint32_t built_layer{0};

            // The wheel nodes, two per axle (left, right), as last found
            // among the owner's children by the names the settings give.
            std::vector<std::string> wheel_names;
            std::vector<runtime::node_handle> wheel_nodes;

            // A warning about what the vehicle is missing was logged; reset
            // once it is made.
            bool warned{false};
        };

        math::vec3 vehicle_color(bool contact)
        {
            return contact ? math::vec3{0.3f, 1.0f, 0.4f} : math::vec3{1.0f, 0.5f, 0.2f};
        }

        // The library's settings for a vehicle of @p settings, every value
        // brought into the range it accepts. Each axle gives a left and a
        // right wheel (wheel 2i and 2i + 1), an anti-roll bar between them
        // when it has one and a differential when it is driven, the driven
        // axles sharing the engine's torque equally.
        JPH::Ref<JPH::VehicleConstraintSettings> vehicle_constraint_settings(const vehicle_settings& settings)
        {
            JPH::Ref<JPH::VehicleConstraintSettings> creation = new JPH::VehicleConstraintSettings;
            creation->mUp = to_jolt(math::world_up);
            creation->mForward = to_jolt(math::world_forward);
            creation->mMaxPitchRollAngle = to_radians(std::clamp(settings.max_pitch_roll_angle, 0.0f, 180.0f));

            auto* controller = new JPH::WheeledVehicleControllerSettings;
            creation->mController = controller;
            const auto driven_axles = static_cast<int>(std::count_if(
                settings.axles.begin(), settings.axles.end(), [](const vehicle_axle& axle) { return axle.driven; }));
            const float differential_ratio = std::max(settings.differential_ratio, k_min_ratio);
            const float limited_slip_ratio = std::max(settings.limited_slip_ratio, k_min_limited_slip_ratio);
            float torque_left = 1.0f;
            int differentials_left = driven_axles;

            for (std::size_t index = 0; index < settings.axles.size(); ++index)
            {
                const vehicle_axle& axle = settings.axles[index];
                const auto left = static_cast<int>(index * 2);
                for (int side = 0; side < 2; ++side)
                {
                    auto* wheel = new JPH::WheelSettingsWV;
                    math::vec3 position = axle.position;
                    if (side == 1)
                    {
                        position.y = -position.y;
                    }
                    wheel->mPosition = to_jolt(position);
                    wheel->mSuspensionForcePoint = to_jolt(position);
                    wheel->mSuspensionDirection = to_jolt(-math::world_up);
                    wheel->mSteeringAxis = to_jolt(math::world_up);
                    wheel->mWheelUp = to_jolt(math::world_up);
                    wheel->mWheelForward = to_jolt(math::world_forward);
                    const float min_length = std::max(axle.suspension_min_length, 0.0f);
                    wheel->mSuspensionMinLength = min_length;
                    wheel->mSuspensionMaxLength =
                        std::max(axle.suspension_max_length, min_length + k_min_suspension_travel);
                    wheel->mSuspensionSpring.mFrequency = std::max(axle.suspension_frequency, k_min_spring_frequency);
                    wheel->mSuspensionSpring.mDamping = std::max(axle.suspension_damping, 0.0f);
                    wheel->mRadius = std::max(axle.wheel_radius, k_min_wheel_radius);
                    wheel->mWidth = std::max(axle.wheel_width, 0.0f);
                    wheel->mMaxSteerAngle = to_radians(std::clamp(axle.max_steer_angle, 0.0f, 89.0f));
                    wheel->mMaxBrakeTorque = std::max(axle.max_brake_torque, 0.0f);
                    wheel->mMaxHandBrakeTorque = std::max(axle.max_handbrake_torque, 0.0f);
                    creation->mWheels.push_back(wheel);
                }
                if (axle.anti_roll_bar > 0.0f)
                {
                    JPH::VehicleAntiRollBar bar;
                    bar.mLeftWheel = left;
                    bar.mRightWheel = left + 1;
                    bar.mStiffness = axle.anti_roll_bar;
                    creation->mAntiRollBars.push_back(bar);
                }
                if (axle.driven)
                {
                    // The last driven axle takes what is left, so the shares
                    // add up to exactly one.
                    const float share =
                        --differentials_left == 0 ? torque_left : 1.0f / static_cast<float>(driven_axles);
                    torque_left -= share;
                    JPH::VehicleDifferentialSettings differential;
                    differential.mLeftWheel = left;
                    differential.mRightWheel = left + 1;
                    differential.mDifferentialRatio = differential_ratio;
                    differential.mLimitedSlipRatio = limited_slip_ratio;
                    differential.mEngineTorqueRatio = share;
                    controller->mDifferentials.push_back(differential);
                }
            }
            controller->mDifferentialLimitedSlipRatio = limited_slip_ratio;

            JPH::VehicleEngineSettings& engine = controller->mEngine;
            engine.mMaxTorque = std::max(settings.max_engine_torque, 0.0f);
            engine.mMinRPM = std::max(settings.min_rpm, 1.0f);
            engine.mMaxRPM = std::max(settings.max_rpm, engine.mMinRPM + k_min_rpm_range);

            JPH::VehicleTransmissionSettings& gearbox = controller->mTransmission;
            gearbox.mMode = settings.transmission == transmission_mode::manual ? JPH::ETransmissionMode::Manual
                                                                               : JPH::ETransmissionMode::Auto;
            gearbox.mGearRatios.clear();
            for (const float ratio : settings.gear_ratios)
            {
                if (ratio > 0.0f)
                {
                    gearbox.mGearRatios.push_back(ratio);
                }
            }
            if (gearbox.mGearRatios.empty())
            {
                gearbox.mGearRatios.push_back(1.0f);
            }
            gearbox.mReverseGearRatios = {-std::max(std::abs(settings.reverse_gear_ratio), k_min_ratio)};
            gearbox.mShiftDownRPM = std::clamp(settings.shift_down_rpm, 1.0f, engine.mMaxRPM - 2.0f);
            gearbox.mShiftUpRPM =
                std::clamp(settings.shift_up_rpm, gearbox.mShiftDownRPM + 1.0f, engine.mMaxRPM - 1.0f);
            gearbox.mSwitchTime = std::max(settings.shift_time, 0.0f);
            gearbox.mClutchReleaseTime = std::max(settings.clutch_release_time, 0.0f);
            gearbox.mClutchStrength = std::max(settings.clutch_strength, k_min_ratio);
            return creation;
        }

        // How the wheels of a vehicle of @p settings on @p layer find the
        // ground: on the layers that one meets, skipping the vehicle's own
        // body and every trigger.
        JPH::Ref<JPH::VehicleCollisionTester> wheel_tester(const vehicle_settings& settings, JPH::ObjectLayer layer)
        {
            switch (settings.cast)
            {
            case wheel_cast::ray:
                return new JPH::VehicleCollisionTesterRay(layer, to_jolt(math::world_up));
            case wheel_cast::sphere:
            {
                float narrowest = std::numeric_limits<float>::max();
                for (const vehicle_axle& axle : settings.axles)
                {
                    narrowest = std::min(narrowest, std::max(axle.wheel_width, 2.0f * k_min_wheel_radius));
                }
                return new JPH::VehicleCollisionTesterCastSphere(layer, 0.5f * narrowest, to_jolt(math::world_up));
            }
            case wheel_cast::cylinder:
                break;
            }
            return new JPH::VehicleCollisionTesterCastCylinder(layer);
        }

        // The child of @p owner named @p name, or null.
        runtime::node* find_child(const runtime::node& owner, const std::string& name)
        {
            if (name.empty())
            {
                return nullptr;
            }
            const core::string_id wanted{name};
            for (runtime::node* child : owner.children())
            {
                if (child != nullptr && child->name() == wanted)
                {
                    return child;
                }
            }
            return nullptr;
        }

        // The nearest node named @p name to @p owner: the first found in the
        // subtree of its parent, then of each ancestor above it in turn, the
        // owner itself left out.
        runtime::node* find_connected(runtime::node& owner, const core::string_id& name)
        {
            std::vector<runtime::node*> pending;
            for (runtime::node* ancestor = owner.parent(); ancestor != nullptr; ancestor = ancestor->parent())
            {
                pending.assign(1, ancestor);
                while (!pending.empty())
                {
                    runtime::node* candidate = pending.back();
                    pending.pop_back();
                    if (candidate != &owner && candidate->name() == name)
                    {
                        return candidate;
                    }
                    const std::vector<runtime::node*>& children = candidate->children();
                    // Last child pushed first, so children are visited in order.
                    for (auto child = children.rbegin(); child != children.rend(); ++child)
                    {
                        pending.push_back(*child);
                    }
                }
            }
            return nullptr;
        }

        // A ragdoll's Jolt ragdoll: what it was built from, and what was last
        // applied to it, so each step changes only what changed.
        struct ragdoll_record
        {
            runtime::node* owner{nullptr};
            ragdoll_state* state{nullptr};
            // The component is gone; the record is dropped at the start of
            // the next step.
            bool released{false};

            // Its parts' bodies and constraints; the library's settings it
            // was made from, which it keeps.
            JPH::Ref<JPH::Ragdoll> ragdoll;
            // The definition, scale and layer it was built with; a change to
            // any rebuilds it.
            std::shared_ptr<const ragdoll_definition> built_definition;
            float built_scale{1.0f};
            std::uint32_t built_layer{0};
            // Each part's constraint in the ragdoll (-1 for the root), its
            // motion type and its mass, as last applied.
            std::vector<int> constraint_of;
            std::vector<JPH::EMotionType> motion;
            std::vector<float> masses;
            // The motors' state and settings as last applied.
            bool motors_on{false};
            ragdoll_settings applied{};
            // The bodies were put at their targets during this step: the
            // previous pose is the latest one.
            bool teleported{false};
            // A warning about why it is not built was logged; reset once it is.
            bool warned{false};
        };

        // Whether a ragdoll of @p state moves the part @p part kinematically:
        // by its own drive where it has one, else by the settings.
        bool kinematic_part(const ragdoll_state& state, std::size_t part)
        {
            if (part < state.drives.size())
            {
                return state.drives[part].mode == ragdoll_mode::kinematic;
            }
            const ragdoll_settings& settings = state.settings;
            return settings.mode == ragdoll_mode::kinematic ||
                   (settings.mode == ragdoll_mode::powered && settings.pinned && part == 0);
        }

        // Whether a motor drives part @p part of a ragdoll of @p state.
        bool powered_part(const ragdoll_state& state, std::size_t part)
        {
            if (part < state.drives.size())
            {
                return state.drives[part].mode == ragdoll_mode::powered;
            }
            return state.settings.mode == ragdoll_mode::powered;
        }

        // The motor driving part @p part of a ragdoll of @p state: the
        // settings', its torque scaled by the part's strength and its
        // damping the part's where the part has a drive.
        JPH::MotorSettings part_motor(const ragdoll_state& state, std::size_t part)
        {
            ragdoll_settings settings = state.settings;
            if (part < state.drives.size())
            {
                settings.motor_max_torque *= std::max(state.drives[part].strength, 0.0f);
                settings.motor_damping = state.drives[part].damping;
            }
            JPH::MotorSettings motor;
            motor.mSpringSettings.mFrequency = std::max(settings.motor_frequency, 0.0f);
            motor.mSpringSettings.mDamping = std::max(settings.motor_damping, 0.0f);
            motor.SetTorqueLimit(std::max(settings.motor_max_torque, 0.0f));
            return motor;
        }

        // The Jolt shape of ragdoll part @p part at @p scale, in its body frame.
        JPH::ShapeRefC ragdoll_shape_of(const ragdoll_part_definition& part, float scale)
        {
            JPH::ShapeRefC inner;
            JPH::Quat rotation = to_jolt(part.shape_rotation);
            const float radius = std::max(part.radius * scale, k_min_extent);
            switch (part.shape)
            {
            case assets::ragdoll_shape::capsule:
                if (part.half_height * scale > k_min_extent)
                {
                    // Jolt's capsule runs along its Y axis; the part's along its Z.
                    rotation = (rotation * JPH::Quat::sRotation(JPH::Vec3::sAxisX(), math::half_pi)).Normalized();
                    JPH::CapsuleShapeSettings settings{part.half_height * scale, radius};
                    inner = create_shape(settings, "capsule");
                    break;
                }
                [[fallthrough]];
            case assets::ragdoll_shape::sphere:
            {
                JPH::SphereShapeSettings settings{radius};
                inner = create_shape(settings, "sphere");
                break;
            }
            case assets::ragdoll_shape::box:
            {
                const math::vec3 half = part.half_extents * scale;
                JPH::BoxShapeSettings settings{to_jolt(math::vec3{
                    std::max(half.x, k_min_extent), std::max(half.y, k_min_extent), std::max(half.z, k_min_extent)})};
                inner = create_shape(settings, "box");
                break;
            }
            }
            if (inner == nullptr)
            {
                return nullptr;
            }
            JPH::RotatedTranslatedShapeSettings settings{to_jolt(part.center * scale), rotation, inner.GetPtr()};
            return create_shape(settings, "ragdoll part");
        }

        // The constraint that ties part @p part to its parent part, whose
        // bodies' centres of mass are @p com1 (the parent's) and @p com2 in
        // their body frames, at @p scale.
        JPH::Ref<JPH::TwoBodyConstraintSettings> ragdoll_constraint_of(const ragdoll_part_definition& part,
                                                                       const JPH::Vec3& com1,
                                                                       const JPH::Vec3& com2,
                                                                       float scale,
                                                                       float friction)
        {
            const JPH::Vec3 point1 = to_jolt(part.parent_anchor * scale) - com1;
            const JPH::Vec3 point2 = to_jolt(part.anchor * scale) - com2;
            if (part.constraint == assets::ragdoll_constraint::hinge)
            {
                auto hinge = new JPH::HingeConstraintSettings();
                hinge->mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
                hinge->mPoint1 = JPH::RVec3{point1};
                hinge->mHingeAxis1 = to_jolt(part.parent_axis);
                hinge->mNormalAxis1 = to_jolt(part.parent_normal);
                hinge->mPoint2 = JPH::RVec3{point2};
                hinge->mHingeAxis2 = to_jolt(part.axis);
                hinge->mNormalAxis2 = to_jolt(part.normal);
                hinge->mLimitsMin = part.limit_min;
                hinge->mLimitsMax = part.limit_max;
                hinge->mMaxFrictionTorque = friction;
                return hinge;
            }
            auto cone = new JPH::SwingTwistConstraintSettings();
            cone->mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
            cone->mPosition1 = JPH::RVec3{point1};
            cone->mTwistAxis1 = to_jolt(part.parent_axis);
            cone->mPlaneAxis1 = to_jolt(part.parent_normal);
            cone->mPosition2 = JPH::RVec3{point2};
            cone->mTwistAxis2 = to_jolt(part.axis);
            cone->mPlaneAxis2 = to_jolt(part.normal);
            // As a cone joint's: the plane angle swings about the frame's
            // second axis, the normal angle about its third.
            cone->mPlaneHalfConeAngle = part.cone_angle_y;
            cone->mNormalHalfConeAngle = part.cone_angle_z;
            cone->mTwistMinAngle = part.twist_min;
            cone->mTwistMaxAngle = part.twist_max;
            cone->mMaxFrictionTorque = friction;
            return cone;
        }
    } // namespace

    struct world::impl
    {
        bool initialized{false};
        bool jolt_acquired{false};
        math::vec3 gravity{0.0f, 0.0f, -9.81f};
        std::uint64_t revision{0};
        core::event_bus* events{nullptr};
        unsigned reported_update_errors{0};
        bool reported_body_limit{false};

        // The system keeps pointers to the layer tables and the contact
        // recorder, so they are declared (and outlive it) first; the pair
        // filter reads the collision layers.
        collision_layers layers;
        broad_phase_layers broad_phase;
        object_vs_broad_phase object_vs_broad_phase_filter;
        object_layer_pairs object_layer_pair_filter{layers};
        contact_recorder contacts;
        std::unique_ptr<JPH::TempAllocatorImpl> temp_allocator;
        std::unique_ptr<pool_job_system> job_system;
        std::unique_ptr<JPH::PhysicsSystem> system;
        // The soft bodies, simulated beside the rest (soft_body_simulation.cpp).
        soft_body_simulation soft_bodies;

        // Records in the order their nodes were first registered, so bodies
        // are created, added and synced in an order that does not depend on
        // heap addresses: the same scene gets the same body ids and the same
        // solver order on every run. A released record stays, flagged, until
        // the start of the next step drops every flagged one in a single
        // order-keeping pass, so a bulk unload does not shift the vector
        // once per node.
        std::vector<std::unique_ptr<body_record>> records;
        std::unordered_map<const runtime::node*, body_record*> by_owner;
        std::size_t released{0};
        // Live bodies by raw id, and the bodies rebuilt this step (their old
        // ids still name the record until the step's contacts are resolved).
        std::unordered_map<std::uint32_t, body_record*> by_body;
        std::unordered_map<std::uint32_t, body_record*> retired;
        std::unordered_map<std::uint64_t, contact_pair> pairs;
        std::vector<pending_event> pending;
        std::vector<math::vec3> contact_points;

        // The listener every character reports its contacts to; declared
        // before (and so outliving) the characters.
        character_contacts character_listener;

        // Characters in the order their components were attached, kept like
        // the body records; each one's inner body (what the bodies and the
        // queries meet) by its raw id.
        std::vector<std::unique_ptr<character_record>> characters;
        std::unordered_map<const character_state*, character_record*> by_character;
        std::unordered_map<std::uint32_t, character_record*> characters_by_body;
        std::size_t released_characters{0};

        // Joints in the order their components were attached, kept like the
        // body records.
        std::vector<std::unique_ptr<joint_record>> joints;
        std::unordered_map<const joint_state*, joint_record*> by_joint;
        std::size_t released_joints{0};

        // Ragdolls in the order their components were attached, kept like
        // the body records; each part's body by its raw id, with its
        // ragdoll and its index there; and the collision group the next
        // ragdoll's parts share, so the filter that keeps its tied parts
        // apart concerns them alone.
        std::vector<std::unique_ptr<ragdoll_record>> ragdolls;
        std::unordered_map<const ragdoll_state*, ragdoll_record*> by_ragdoll;
        std::unordered_map<std::uint32_t, std::pair<ragdoll_record*, std::size_t>> parts_by_body;
        std::size_t released_ragdolls{0};
        JPH::CollisionGroup::GroupID next_ragdoll_group{1};

        // Vehicles in the order their components were attached, kept like
        // the body records.
        std::vector<std::unique_ptr<vehicle_record>> vehicles;
        std::unordered_map<const vehicle_state*, vehicle_record*> by_vehicle;
        std::size_t released_vehicles{0};

        // Instance collider sets in the order they were attached, kept like
        // the body records; each one's bodies by their raw ids.
        std::vector<std::unique_ptr<instance_set_record>> instance_sets;
        std::unordered_map<const instance_collider_state*, instance_set_record*> by_instance_set;
        std::unordered_map<std::uint32_t, instance_set_record*> instance_sets_by_body;
        std::size_t released_instance_sets{0};

        body_record* find(std::uint32_t id) const
        {
            const auto live = by_body.find(id);
            if (live != by_body.end())
            {
                return live->second;
            }
            const auto old = retired.find(id);
            return old != retired.end() ? old->second : nullptr;
        }

        body_record& record_for(runtime::node& owner)
        {
            body_record*& slot = by_owner[&owner];
            if (slot == nullptr)
            {
                records.push_back(std::make_unique<body_record>());
                slot = records.back().get();
                slot->owner = &owner;
            }
            return *slot;
        }

        // Removes and destroys @p record's body. A rebuild keeps the old id
        // resolvable for the rest of the step, so its contacts end with exit.
        void remove_body(body_record& record, bool rebuilding)
        {
            if (record.body.IsInvalid())
            {
                return;
            }
            drop_joints_of(record.body);
            drop_vehicles_of(record.body);
            JPH::BodyInterface& bodies = system->GetBodyInterface();
            const std::uint32_t id = raw_id(record.body);
            if (record.added)
            {
                bodies.RemoveBody(record.body);
            }
            bodies.DestroyBody(record.body);
            by_body.erase(id);
            if (rebuilding)
            {
                retired[id] = &record;
            }
            record.body = JPH::BodyID{};
            record.added = false;
            record.jolt_shape = nullptr;
            ++revision;
        }

        // Drops @p owner's record once neither component is left on it.
        void release_if_unused(const runtime::node* owner)
        {
            const auto it = by_owner.find(owner);
            if (it == by_owner.end())
            {
                return;
            }
            body_record& record = *it->second;
            if (record.rigidbody != nullptr || record.collider != nullptr)
            {
                record.rebuild = true;
                return;
            }
            remove_body(record, false);
            for (auto old = retired.begin(); old != retired.end();)
            {
                old = old->second == &record ? retired.erase(old) : std::next(old);
            }
            by_owner.erase(it);
            record.released = true;
            ++released;
        }

        // Drops the slots of released records, keeping the creation order.
        void compact_records()
        {
            if (released == 0)
            {
                return;
            }
            std::erase_if(records, [](const std::unique_ptr<body_record>& entry) { return entry->released; });
            released = 0;
        }

        void set_mass(const JPH::BodyID& id, float mass)
        {
            JPH::BodyLockWrite lock{system->GetBodyLockInterface(), id};
            if (!lock.Succeeded())
            {
                return;
            }
            JPH::Body& body = lock.GetBody();
            JPH::MotionProperties* motion = body.GetMotionPropertiesUnchecked();
            if (body.IsStatic() || motion == nullptr)
            {
                return;
            }
            JPH::MassProperties properties = body.GetShape()->GetMassProperties();
            if (mass > 0.0f)
            {
                properties.ScaleToMass(mass);
            }
            motion->SetMassProperties(JPH::EAllowedDOFs::All, properties);
        }

        bool create_body(body_record& record, const pose& node_pose, body_type type, bool trigger)
        {
            shape_desc desc = resolve_shape(*record.owner, record.collider, node_pose.scale);
            shape_desc drawn;
            JPH::Ref<JPH::HeightFieldShape> heightfield;
            JPH::ShapeRefC shape = build_shape(desc, drawn, record.owner, &heightfield);
            if (shape == nullptr)
            {
                return false;
            }
            const rigidbody_settings settings =
                record.rigidbody != nullptr ? record.rigidbody->settings : static_settings();
            const std::uint32_t layer = layer_of(record);
            const surface wanted = surface_of(record, settings);
            JPH::BodyCreationSettings creation{shape.GetPtr(),
                                               to_jolt_position(node_pose.position),
                                               to_jolt(node_pose.rotation),
                                               to_motion_type(type),
                                               object_layer(layer, type != body_type::static_body)};
            creation.mIsSensor = trigger;
            creation.mFriction = wanted.friction;
            creation.mRestitution = wanted.restitution;
            creation.mUserData = wanted.tag;
            creation.mLinearDamping = std::max(settings.linear_damping, 0.0f);
            creation.mAngularDamping = std::max(settings.angular_damping, 0.0f);
            creation.mGravityFactor = settings.gravity_scale;
            if (type != body_type::static_body && settings.mass > 0.0f)
            {
                creation.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
                creation.mMassPropertiesOverride.mMass = settings.mass;
            }
            if (type == body_type::dynamic_body && record.rigidbody != nullptr)
            {
                creation.mLinearVelocity = to_jolt(record.rigidbody->linear_velocity);
                creation.mAngularVelocity = to_jolt(record.rigidbody->angular_velocity);
            }

            JPH::BodyInterface& bodies = system->GetBodyInterface();
            JPH::Body* body = bodies.CreateBody(creation);
            if (body == nullptr)
            {
                if (!reported_body_limit)
                {
                    LOG_WRN("Physics: body limit (%u) reached; further bodies are not simulated", k_max_bodies);
                    reported_body_limit = true;
                }
                return false;
            }
            record.body = body->GetID();
            by_body[raw_id(record.body)] = &record;
            bodies.AddBody(record.body,
                           type == body_type::dynamic_body ? JPH::EActivation::Activate
                                                           : JPH::EActivation::DontActivate);
            record.added = true;
            record.rebuild = false;
            record.built_with_rigidbody = record.rigidbody != nullptr;
            record.built_type = type;
            record.built_trigger = trigger;
            record.shape = std::move(desc);
            record.drawn = std::move(drawn);
            record.jolt_shape = shape;
            record.heightfield = std::move(heightfield);
            record.applied = settings;
            record.applied_friction = wanted.friction;
            record.applied_restitution = wanted.restitution;
            record.applied_surface_tag = wanted.tag;
            record.built_layer = layer;
            settle_at(record, node_pose.position, node_pose.rotation);
            record.kinematic_moving = false;
            record.was_active = type == body_type::dynamic_body;
            ++revision;
            return true;
        }

        void set_added(body_record& record, bool add, const pose& node_pose)
        {
            JPH::BodyInterface& bodies = system->GetBodyInterface();
            if (add && !record.added)
            {
                // The node may have moved while it was disabled.
                bodies.SetPositionAndRotation(record.body,
                                              to_jolt_position(node_pose.position),
                                              to_jolt(node_pose.rotation),
                                              JPH::EActivation::DontActivate);
                settle_at(record, node_pose.position, node_pose.rotation);
                bodies.AddBody(record.body,
                               record.built_type == body_type::dynamic_body ? JPH::EActivation::Activate
                                                                            : JPH::EActivation::DontActivate);
                record.added = true;
                ++revision;
            }
            else if (!add && record.added)
            {
                drop_joints_of(record.body);
                drop_vehicles_of(record.body);
                bodies.RemoveBody(record.body);
                record.added = false;
                ++revision;
            }
        }

        void apply_shape(body_record& record, shape_desc desc)
        {
            shape_desc drawn;
            JPH::Ref<JPH::HeightFieldShape> heightfield;
            JPH::ShapeRefC shape = build_shape(desc, drawn, record.owner, &heightfield);
            if (shape == nullptr)
            {
                // Keep the previous shape; do not retry every step.
                record.shape = std::move(desc);
                return;
            }
            const bool dynamic = record.built_type == body_type::dynamic_body;
            const float mass = record.rigidbody != nullptr ? record.rigidbody->settings.mass : 0.0f;
            system->GetBodyInterface().SetShape(record.body,
                                                shape.GetPtr(),
                                                false,
                                                dynamic ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
            if (record.built_type != body_type::static_body)
            {
                set_mass(record.body, mass);
            }
            record.shape = std::move(desc);
            record.drawn = std::move(drawn);
            record.jolt_shape = shape;
            record.heightfield = std::move(heightfield);
            ++revision;
        }

        // Rewrites the samples of @p record's heightfield that its terrain's
        // edits since the shape last took them reached, up to the edit
        // revision @p edits, and wakes the bodies over them; builds the
        // shape again when the terrain no longer holds every edit since, or
        // the shape cannot be edited in place.
        void apply_terrain_edits(body_record& record, std::uint64_t edits)
        {
            const auto* terrain = record.owner->get_component<runtime::terrain_component>();
            const std::optional<assets::terrain_rect> edited =
                terrain != nullptr ? terrain->edited_since(record.shape.terrain_edits) : std::nullopt;
            if (!edited.has_value() || record.heightfield == nullptr)
            {
                shape_desc desc = record.shape;
                desc.terrain_edits = edits;
                apply_shape(record, std::move(desc));
                return;
            }
            record.shape.terrain_edits = edits;
            if (edited->empty())
            {
                return;
            }
            // Jolt rewrites whole blocks of samples.
            JPH::HeightFieldShape& shape = *record.heightfield;
            const uint32_t block = shape.GetBlockSize();
            const uint32_t count = shape.GetSampleCount();
            const assets::terrain_rect samples{edited->min_x / block * block,
                                               edited->min_y / block * block,
                                               std::min((edited->max_x + block - 1u) / block * block, count),
                                               std::min((edited->max_y + block - 1u) / block * block, count)};
            const uint32_t width = samples.max_x - samples.min_x;
            const uint32_t height = samples.max_y - samples.min_y;
            std::vector<float> heights(static_cast<std::size_t>(width) * height);
            const assets::terrain_heightfield field = terrain->heightfield();
            assets::terrain_collision_heights(
                field, terrain->splat_map(), samples, JPH::HeightFieldShapeConstants::cNoCollisionValue, heights);
            shape.SetHeights(samples.min_x, samples.min_y, width, height, heights.data(), width, *temp_allocator);
            JPH::BodyInterface& bodies = system->GetBodyInterface();
            bodies.NotifyShapeChanged(
                record.body, record.jolt_shape->GetCenterOfMass(), false, JPH::EActivation::DontActivate);

            // Wake what rests over the samples, so it falls onto lowered
            // ground and is lifted by raised ground: the box of their
            // square, the terrain's whole height, in the world.
            const float spacing = field.spacing();
            const float half = field.size * 0.5f;
            const float low = std::min(0.0f, field.height_scale);
            const float high = std::max(0.0f, field.height_scale);
            const math::mat4 world = record.owner->world_matrix();
            math::aabb box{};
            for (int corner = 0; corner < 8; ++corner)
            {
                const math::vec3 local{
                    -half + static_cast<float>((corner & 1) != 0 ? samples.max_x : samples.min_x) * spacing,
                    half - static_cast<float>((corner & 2) != 0 ? samples.max_y : samples.min_y) * spacing,
                    (corner & 4) != 0 ? high : low};
                const math::vec4 placed = world * math::vec4{local.x, local.y, local.z, 1.0f};
                const math::vec3 point{placed.x, placed.y, placed.z};
                box = corner == 0 ? math::aabb{point, point} : math::merge(box, point);
            }
            bodies.ActivateBodiesInAABox(
                JPH::AABox{to_jolt(box.min), to_jolt(box.max)}, JPH::BroadPhaseLayerFilter{}, JPH::ObjectLayerFilter{});
            ++revision;
        }

        // The surface (friction, restitution and their combine modes) and
        // the collision layer, where they changed.
        void apply_surface(body_record& record)
        {
            JPH::BodyInterface& bodies = system->GetBodyInterface();
            const surface wanted =
                surface_of(record, record.rigidbody != nullptr ? record.rigidbody->settings : static_settings());
            if (wanted.friction != record.applied_friction)
            {
                bodies.SetFriction(record.body, wanted.friction);
                record.applied_friction = wanted.friction;
            }
            if (wanted.restitution != record.applied_restitution)
            {
                bodies.SetRestitution(record.body, wanted.restitution);
                record.applied_restitution = wanted.restitution;
            }
            if (wanted.tag != record.applied_surface_tag)
            {
                bodies.SetUserData(record.body, wanted.tag);
                record.applied_surface_tag = wanted.tag;
            }
            const std::uint32_t layer = layer_of(record);
            if (layer != record.built_layer)
            {
                bodies.SetObjectLayer(record.body, object_layer(layer, record.built_type != body_type::static_body));
                if (record.built_type == body_type::dynamic_body)
                {
                    bodies.ActivateBody(record.body);
                }
                record.built_layer = layer;
                ++revision;
            }
        }

        void apply_material(body_record& record, const rigidbody_settings& settings)
        {
            JPH::BodyInterface& bodies = system->GetBodyInterface();
            rigidbody_settings& applied = record.applied;
            if (record.built_type != body_type::static_body)
            {
                if (settings.gravity_scale != applied.gravity_scale)
                {
                    bodies.SetGravityFactor(record.body, settings.gravity_scale);
                }
                if (settings.linear_damping != applied.linear_damping ||
                    settings.angular_damping != applied.angular_damping)
                {
                    JPH::BodyLockWrite lock{system->GetBodyLockInterface(), record.body};
                    if (lock.Succeeded() && !lock.GetBody().IsStatic())
                    {
                        JPH::MotionProperties* motion = lock.GetBody().GetMotionProperties();
                        motion->SetLinearDamping(std::max(settings.linear_damping, 0.0f));
                        motion->SetAngularDamping(std::max(settings.angular_damping, 0.0f));
                    }
                }
                if (settings.mass != applied.mass)
                {
                    set_mass(record.body, settings.mass);
                }
            }
            applied = settings;
        }

        void sync_pose(body_record& record, const pose& node_pose, float delta_seconds)
        {
            JPH::BodyInterface& bodies = system->GetBodyInterface();
            const bool moved = record.built_type == body_type::dynamic_body
                                   ? pose_moved(node_pose, record.synced_position, record.synced_rotation)
                                   : pose_changed(node_pose, record.synced_position, record.synced_rotation);
            const JPH::RVec3 position = to_jolt_position(node_pose.position);
            const JPH::Quat rotation = to_jolt(node_pose.rotation);
            switch (record.built_type)
            {
            case body_type::static_body:
                if (moved)
                {
                    bodies.SetPositionAndRotation(record.body, position, rotation, JPH::EActivation::DontActivate);
                    ++revision;
                }
                break;
            case body_type::kinematic_body:
                // Driven towards the node, arriving at the end of the step. A
                // node that stopped gets one more move to its own pose, which
                // zeroes the velocity.
                if (moved || record.kinematic_moving)
                {
                    bodies.MoveKinematic(record.body, position, rotation, delta_seconds);
                    record.kinematic_moving = moved;
                }
                break;
            case body_type::dynamic_body:
                // Game code moved the node: teleport, keeping the velocity,
                // and do not blend the node back from where it was.
                if (moved)
                {
                    bodies.SetPositionAndRotation(record.body, position, rotation, JPH::EActivation::Activate);
                    settle_at(record, node_pose.position, node_pose.rotation);
                }
                break;
            }
            if (moved)
            {
                record.synced_position = node_pose.position;
                record.synced_rotation = node_pose.rotation;
            }
        }

        void apply_forces(body_record& record)
        {
            JPH::BodyInterface& bodies = system->GetBodyInterface();
            rigidbody_state& state = *record.rigidbody;
            // Woken first, so a force that does not wake the body pushes it
            // in the step it is woken in.
            if (state.wake_requested)
            {
                bodies.ActivateBody(record.body);
            }
            if (state.velocity_dirty)
            {
                bodies.SetLinearAndAngularVelocity(
                    record.body, to_jolt(state.linear_velocity), to_jolt(state.angular_velocity));
            }
            if (!is_zero(state.force))
            {
                bodies.AddForce(record.body, to_jolt(state.force));
            }
            if (!is_zero(state.torque))
            {
                bodies.AddTorque(record.body, to_jolt(state.torque));
            }
            if (!is_zero(state.impulse))
            {
                bodies.AddImpulse(record.body, to_jolt(state.impulse));
            }
            if (!is_zero(state.angular_impulse))
            {
                bodies.AddAngularImpulse(record.body, to_jolt(state.angular_impulse));
            }
            for (const point_force& entry : state.forces_at)
            {
                // A waking force also restarts the body's time before it
                // may sleep, so a body it holds at rest never sleeps; one
                // that does not wake the body is dropped while it sleeps.
                bodies.AddForce(record.body,
                                to_jolt(entry.force),
                                to_jolt_position(entry.point),
                                entry.wake ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
            }
            for (const point_force& entry : state.impulses_at)
            {
                bodies.AddImpulse(record.body, to_jolt(entry.force), to_jolt_position(entry.point));
            }
        }

        // Scene -> world, before the step. Returns how many bodies were
        // created.
        std::size_t sync_in(float delta_seconds)
        {
            std::size_t created = 0;
            for (auto& entry : records)
            {
                body_record& record = *entry;
                const pose node_pose = decompose(record.owner->world_matrix());
                body_type type = record.rigidbody != nullptr ? record.rigidbody->settings.type : body_type::static_body;
                // A heightfield has no volume to simulate.
                if (type == body_type::dynamic_body && record.collider != nullptr &&
                    record.collider->settings.shape == collider_shape::heightfield)
                {
                    type = body_type::kinematic_body;
                }
                const bool trigger = record.collider != nullptr && record.collider->settings.is_trigger;
                if (!record.body.IsInvalid() &&
                    (record.rebuild || record.built_with_rigidbody != (record.rigidbody != nullptr) ||
                     record.built_type != type || record.built_trigger != trigger))
                {
                    remove_body(record, true);
                }

                const bool active = record_active(record);
                bool fresh = false;
                if (record.body.IsInvalid())
                {
                    // Created lazily, and only while the node is enabled.
                    fresh = active && create_body(record, node_pose, type, trigger);
                    created += fresh ? 1 : 0;
                    if (!fresh)
                    {
                        if (record.rigidbody != nullptr)
                        {
                            record.rigidbody->clear_pending();
                        }
                        continue;
                    }
                }

                if (!fresh)
                {
                    set_added(record, active, node_pose);
                    if (!record.added)
                    {
                        if (record.rigidbody != nullptr)
                        {
                            record.rigidbody->clear_pending();
                        }
                        continue;
                    }
                    shape_desc desc = resolve_shape(*record.owner, record.collider, node_pose.scale);
                    if (!same_shape(desc, record.shape))
                    {
                        apply_shape(record, std::move(desc));
                    }
                    else if (desc.kind == collider_shape::heightfield &&
                             desc.terrain_edits != record.shape.terrain_edits)
                    {
                        apply_terrain_edits(record, desc.terrain_edits);
                    }
                    apply_surface(record);
                    if (record.rigidbody != nullptr)
                    {
                        apply_material(record, record.rigidbody->settings);
                    }
                    sync_pose(record, node_pose, delta_seconds);
                }

                if (record.rigidbody != nullptr)
                {
                    // Velocities, forces and impulses move dynamic bodies
                    // only; a kinematic body follows its node.
                    if (type == body_type::dynamic_body)
                    {
                        apply_forces(record);
                    }
                    record.rigidbody->velocity_dirty = false;
                    record.rigidbody->clear_pending();
                }
            }
            return created;
        }

        // World -> scene, after the step.
        void sync_out()
        {
            JPH::BodyInterface& bodies = system->GetBodyInterface();
            for (auto& entry : records)
            {
                if (entry->released)
                {
                    continue;
                }
                body_record& record = *entry;
                if (record.body.IsInvalid() || !record.added)
                {
                    continue;
                }
                const bool awake = bodies.IsActive(record.body);
                // A body that fell asleep this step still moved during it.
                if (record.built_type == body_type::dynamic_body && (awake || record.was_active))
                {
                    JPH::RVec3 position;
                    JPH::Quat rotation;
                    bodies.GetPositionAndRotation(record.body, position, rotation);
                    record.previous_position = record.current_position;
                    record.previous_rotation = record.current_rotation;
                    record.current_position = from_jolt_position(position);
                    record.current_rotation = from_jolt(rotation);
                    if (!awake)
                    {
                        // At rest: let the next interpolation land on it exactly.
                        record.previous_position = record.current_position;
                        record.previous_rotation = record.current_rotation;
                    }
                    record.interpolating = true;
                }
                if (record.rigidbody != nullptr && record.built_with_rigidbody &&
                    record.built_type != body_type::static_body)
                {
                    JPH::Vec3 linear;
                    JPH::Vec3 angular;
                    bodies.GetLinearAndAngularVelocity(record.body, linear, angular);
                    record.rigidbody->linear_velocity = from_jolt(linear);
                    record.rigidbody->angular_velocity = from_jolt(angular);
                    record.rigidbody->sleeping = !awake;
                    if (record.built_type == body_type::dynamic_body && (awake || record.was_active))
                    {
                        record.rigidbody->pose =
                            simulated_pose{record.current_position,
                                           record.current_rotation,
                                           from_jolt_position(bodies.GetCenterOfMassPosition(record.body))};
                    }
                }
                record.was_active = awake;
            }
        }

        // Writes every moving dynamic body's pose to its node, @p alpha of
        // the way from the previous step's pose to the latest one.
        void interpolate(float alpha)
        {
            const float t = std::clamp(alpha, 0.0f, 1.0f);
            for (auto& entry : records)
            {
                if (entry->released)
                {
                    continue;
                }
                body_record& record = *entry;
                if (!record.interpolating || !record.added || record.built_type != body_type::dynamic_body)
                {
                    continue;
                }
                if (pose_moved(decompose(record.owner->world_matrix()), record.synced_position, record.synced_rotation))
                {
                    // Game code placed the node since the last write: leave it
                    // there for the next step to teleport the body to.
                    record.interpolating = false;
                    continue;
                }
                record.synced_position =
                    math::lerp(record.previous_position, record.current_position, static_cast<double>(t));
                record.synced_rotation = math::slerp(record.previous_rotation, record.current_rotation, t);
                write_pose(*record.owner, record.synced_position, record.synced_rotation);
                // Once the two poses agree the node is where the body rests.
                const math::quat& from = record.previous_rotation;
                const math::quat& to = record.current_rotation;
                record.interpolating = record.previous_position != record.current_position || from.w != to.w ||
                                       from.x != to.x || from.y != to.y || from.z != to.z;
            }
        }

        // Asleep (or static) and still in the simulation.
        bool resting(std::uint32_t id)
        {
            const JPH::BodyID body{id};
            const JPH::BodyInterface& bodies = system->GetBodyInterface();
            return bodies.IsAdded(body) && !bodies.IsActive(body);
        }

        void queue(std::uint64_t key, const contact_pair& pair, contact_phase phase)
        {
            pending_event event;
            event.key = key;
            event.phase = phase;
            event.body1 = pair.body1;
            event.body2 = pair.body2;
            event.trigger = pair.trigger;
            event.body1_is_trigger = pair.body1_is_trigger;
            event.point1 = pair.point1;
            event.point2 = pair.point2;
            event.normal = pair.normal;
            event.impulse = phase == contact_phase::exit ? 0.0f : pair.impulse;
            pending.push_back(event);
        }

        // Folds this step's callbacks into the tracked pairs and queues the
        // resulting enter / stay / exit events.
        void process_contacts()
        {
            const std::vector<raw_contact> raw = contacts.take();
            contact_points.clear();
            for (const raw_contact& contact : raw)
            {
                const std::uint64_t key = pair_key(contact.body1, contact.body2);
                if (contact.kind == raw_kind::removed)
                {
                    const auto it = pairs.find(key);
                    if (it != pairs.end())
                    {
                        std::vector<std::uint64_t>& live = it->second.sub_shapes;
                        live.erase(std::remove(live.begin(), live.end(), contact.sub_shapes), live.end());
                    }
                    continue;
                }
                contact_pair& pair = pairs[key];
                pair.body1 = contact.body1;
                pair.body2 = contact.body2;
                pair.trigger = contact.trigger;
                pair.body1_is_trigger = contact.body1_is_trigger;
                if (std::find(pair.sub_shapes.begin(), pair.sub_shapes.end(), contact.sub_shapes) ==
                    pair.sub_shapes.end())
                {
                    pair.sub_shapes.push_back(contact.sub_shapes);
                }
                pair.touched = true;
                pair.point1 = contact.point1;
                pair.point2 = contact.point2;
                pair.normal = contact.normal;
                pair.impulse = std::max(pair.impulse, contact.impulse);
                if (!contact.trigger)
                {
                    contact_points.push_back(contact.point1);
                }
            }

            for (auto it = pairs.begin(); it != pairs.end();)
            {
                contact_pair& pair = it->second;
                bool keep = true;
                if (!pair.sub_shapes.empty())
                {
                    if (!pair.reported)
                    {
                        queue(it->first, pair, contact_phase::enter);
                        pair.reported = true;
                    }
                    else if (!pair.dormant && pair.touched)
                    {
                        queue(it->first, pair, contact_phase::stay);
                    }
                    // A dormant pair touching again woke up still in contact.
                    pair.dormant = false;
                }
                else if (pair.reported && contact_node(pair.body1) != nullptr && contact_node(pair.body2) != nullptr)
                {
                    if (resting(pair.body1) && resting(pair.body2))
                    {
                        pair.dormant = true;
                    }
                    else
                    {
                        queue(it->first, pair, contact_phase::exit);
                        keep = false;
                    }
                }
                else
                {
                    // Never reported, or a body was destroyed: nothing to say.
                    keep = false;
                }
                pair.touched = false;
                pair.impulse = 0.0f;
                it = keep ? std::next(it) : pairs.erase(it);
            }

            // The callbacks arrive in thread order; dispatch in a stable one.
            std::sort(pending.begin(),
                      pending.end(),
                      [](const pending_event& a, const pending_event& b) { return a.key < b.key; });
        }

        template<typename Listener>
        static void copy_listeners(const std::vector<std::pair<listener_id, Listener>>& registered,
                                   std::vector<Listener>& out)
        {
            for (const auto& entry : registered)
            {
                out.push_back(entry.second);
            }
        }

        // Hands @p event to the listeners on the node behind body @p id. The
        // listeners are copied first: one may remove itself, or the
        // component, while it runs.
        void notify(std::uint32_t id, const collision_event& event)
        {
            std::vector<collision_listener> listeners;
            if (const body_record* record = find(id))
            {
                if (record->rigidbody != nullptr)
                {
                    copy_listeners(record->rigidbody->listeners.collision, listeners);
                }
                if (record->collider != nullptr)
                {
                    copy_listeners(record->collider->listeners.collision, listeners);
                }
            }
            else if (const auto* part = part_of(id); part != nullptr && part->first->state != nullptr)
            {
                copy_listeners(part->first->state->listeners.collision, listeners);
            }
            for (const collision_listener& listener : listeners)
            {
                listener(event);
            }
        }

        void notify(std::uint32_t id, const trigger_event& event)
        {
            std::vector<trigger_listener> listeners;
            if (const body_record* record = find(id))
            {
                if (record->rigidbody != nullptr)
                {
                    copy_listeners(record->rigidbody->listeners.trigger, listeners);
                }
                if (record->collider != nullptr)
                {
                    copy_listeners(record->collider->listeners.trigger, listeners);
                }
            }
            else if (const auto* part = part_of(id); part != nullptr && part->first->state != nullptr)
            {
                copy_listeners(part->first->state->listeners.trigger, listeners);
            }
            for (const trigger_listener& listener : listeners)
            {
                listener(event);
            }
        }

        // Emits the queued events. Every lookup is redone per event and per
        // party: a listener may remove components or disable nodes.
        void dispatch()
        {
            std::vector<pending_event> ready;
            ready.swap(pending);
            for (const pending_event& entry : ready)
            {
                runtime::node* first_node = contact_node(entry.body1);
                runtime::node* second_node = contact_node(entry.body2);
                if (first_node == nullptr || second_node == nullptr)
                {
                    continue;
                }
                if (entry.trigger)
                {
                    trigger_event event;
                    event.phase = entry.phase;
                    event.trigger = entry.body1_is_trigger ? first_node : second_node;
                    event.other = entry.body1_is_trigger ? second_node : first_node;
                    if (events != nullptr)
                    {
                        events->emit<trigger_event>(event);
                    }
                    notify(entry.body1, event);
                    notify(entry.body2, event);
                }
                else
                {
                    collision_event event;
                    event.phase = entry.phase;
                    event.self = first_node;
                    event.other = second_node;
                    event.point = entry.point1;
                    event.normal = entry.normal;
                    event.impulse = entry.impulse;
                    if (events != nullptr)
                    {
                        events->emit<collision_event>(event);
                    }
                    notify(entry.body1, event);
                    collision_event mirrored = event;
                    mirrored.self = second_node;
                    mirrored.other = first_node;
                    mirrored.point = entry.point2;
                    mirrored.normal = -entry.normal;
                    notify(entry.body2, mirrored);
                }
            }
        }

        void report_update_errors(JPH::EPhysicsUpdateError errors)
        {
            const auto bits = static_cast<unsigned>(errors);
            const unsigned fresh = bits & ~reported_update_errors;
            if (fresh == 0)
            {
                return;
            }
            reported_update_errors |= fresh;
            if ((fresh & static_cast<unsigned>(JPH::EPhysicsUpdateError::ManifoldCacheFull)) != 0)
            {
                LOG_WRN("Physics: contact manifold cache full; some contacts were dropped");
            }
            if ((fresh & static_cast<unsigned>(JPH::EPhysicsUpdateError::BodyPairCacheFull)) != 0)
            {
                LOG_WRN("Physics: body pair cache full (%u pairs); some contacts were dropped", k_max_body_pairs);
            }
            if ((fresh & static_cast<unsigned>(JPH::EPhysicsUpdateError::ContactConstraintsFull)) != 0)
            {
                LOG_WRN("Physics: contact constraint buffer full (%u); some contacts were dropped",
                        k_max_contact_constraints);
            }
        }

        // The ragdoll part whose body is @p id, with its index there; null
        // for any other body.
        const std::pair<ragdoll_record*, std::size_t>* part_of(std::uint32_t id) const
        {
            const auto it = parts_by_body.find(id);
            return it != parts_by_body.end() ? &it->second : nullptr;
        }

        // The node the queries and the contact events name for part
        // @p index of @p record: the one its state names, else its owner.
        static runtime::node* part_node(const ragdoll_record& record, std::size_t index)
        {
            if (record.state != nullptr && index < record.state->part_nodes.size())
            {
                if (runtime::node* named = record.state->part_nodes[index].get())
                {
                    return named;
                }
            }
            return record.owner;
        }

        // The node the contact events name for body @p id: a body record's
        // or a ragdoll part's; null for any other (a character's inner body).
        runtime::node* contact_node(std::uint32_t id) const
        {
            if (const body_record* record = find(id))
            {
                return record->owner;
            }
            const auto* part = part_of(id);
            return part != nullptr ? part_node(*part->first, part->second) : nullptr;
        }

        // The node behind body @p id: a body record's, a character's whose
        // inner body it is, a ragdoll part's, an instance collider set's or a
        // soft body's.
        runtime::node* owner_of(std::uint32_t id) const
        {
            if (runtime::node* node = contact_node(id))
            {
                return node;
            }
            if (const auto character = characters_by_body.find(id); character != characters_by_body.end())
            {
                return character->second->owner;
            }
            if (const auto set = instance_sets_by_body.find(id); set != instance_sets_by_body.end())
            {
                return set->second->owner;
            }
            return soft_bodies.owner_of(id);
        }

        // Removes and destroys @p record's bodies.
        void destroy_instance_bodies(instance_set_record& record)
        {
            if (record.bodies.empty())
            {
                return;
            }
            JPH::BodyInterface& bodies = system->GetBodyInterface();
            for (const JPH::BodyID& id : record.bodies)
            {
                instance_sets_by_body.erase(raw_id(id));
                bodies.RemoveBody(id);
                bodies.DestroyBody(id);
            }
            record.bodies.clear();
            ++revision;
        }

        // Drops the released instance collider sets, then builds the bodies
        // again of each set whose groups, layer or active flag changed
        // since they were built; returns how many bodies it added.
        std::size_t sync_instance_sets()
        {
            if (released_instance_sets > 0)
            {
                std::erase_if(instance_sets,
                              [](const std::unique_ptr<instance_set_record>& entry) { return entry->released; });
                released_instance_sets = 0;
            }
            std::size_t added = 0;
            JPH::BodyInterface& bodies = system->GetBodyInterface();
            for (const auto& entry : instance_sets)
            {
                instance_set_record& record = *entry;
                const instance_collider_state& state = *record.state;
                if (record.built_revision == state.revision && record.built_active == state.active)
                {
                    continue;
                }
                destroy_instance_bodies(record);
                record.built_revision = state.revision;
                record.built_active = state.active;
                if (!state.active)
                {
                    continue;
                }
                const rigidbody_settings settings = static_settings();
                for (const std::vector<instance_capsule>& group : state.groups)
                {
                    const JPH::ShapeRefC shape = build_instance_group(group);
                    if (shape == nullptr)
                    {
                        continue;
                    }
                    JPH::BodyCreationSettings creation{shape.GetPtr(),
                                                       JPH::RVec3::sZero(),
                                                       JPH::Quat::sIdentity(),
                                                       JPH::EMotionType::Static,
                                                       object_layer(state.layer, false)};
                    creation.mFriction = settings.friction;
                    creation.mRestitution = settings.restitution;
                    JPH::Body* body = bodies.CreateBody(creation);
                    if (body == nullptr)
                    {
                        if (!reported_body_limit)
                        {
                            LOG_WRN("Physics: body limit (%u) reached; further bodies are not simulated", k_max_bodies);
                            reported_body_limit = true;
                        }
                        break;
                    }
                    record.bodies.push_back(body->GetID());
                    instance_sets_by_body[raw_id(body->GetID())] = &record;
                    bodies.AddBody(body->GetID(), JPH::EActivation::DontActivate);
                    ++added;
                }
                ++revision;
            }
            return added;
        }

        // Whether body @p id belongs to one of @p nodes: its node is one, or,
        // for a ragdoll part, the ragdoll's own node.
        bool belongs_to(std::uint32_t id, std::span<const runtime::node* const> nodes) const
        {
            const auto named = [&nodes](const runtime::node* node)
            { return std::find(nodes.begin(), nodes.end(), node) != nodes.end(); };
            if (named(owner_of(id)))
            {
                return true;
            }
            const auto* part = part_of(id);
            return part != nullptr && named(part->first->owner);
        }

        void destroy_character(character_record& record)
        {
            if (record.character == nullptr)
            {
                return;
            }
            const JPH::BodyID inner = record.character->GetInnerBodyID();
            if (!inner.IsInvalid())
            {
                characters_by_body.erase(raw_id(inner));
            }
            // The character removes and destroys its inner body.
            record.character = nullptr;
            record.interpolating = false;
            ++revision;
        }

        void compact_characters()
        {
            if (released_characters == 0)
            {
                return;
            }
            std::erase_if(characters, [](const std::unique_ptr<character_record>& entry) { return entry->released; });
            released_characters = 0;
        }

        void settle_character(character_record& record, const math::dvec3& position)
        {
            record.synced_position = position;
            record.previous_position = position;
            record.current_position = position;
            record.interpolating = false;
        }

        // The filters a character's sweeps run with: everything a moving
        // body on its layer meets but triggers.
        struct character_filters
        {
            JPH::DefaultBroadPhaseLayerFilter broad_phase;
            JPH::DefaultObjectLayerFilter object_layer;
            JPH::BodyFilter body;
            JPH::ShapeFilter shape;
        };

        character_filters filters(const character_record& record) const
        {
            const JPH::ObjectLayer layer = object_layer(record.built_layer, true);
            return character_filters{system->GetDefaultBroadPhaseLayerFilter(layer),
                                     system->GetDefaultLayerFilter(layer),
                                     JPH::BodyFilter{},
                                     JPH::ShapeFilter{}};
        }

        bool create_character(character_record& record, const math::dvec3& position)
        {
            const character_settings& settings = record.state->settings;
            const shape_desc desc = character_capsule(settings);
            shape_desc drawn;
            JPH::ShapeRefC shape = build_shape(desc, drawn);
            if (shape == nullptr)
            {
                return false;
            }
            JPH::Ref<JPH::CharacterVirtualSettings> creation = new JPH::CharacterVirtualSettings;
            creation->mUp = to_jolt(k_character_up);
            // Only what touches the lower hemisphere holds the character up.
            creation->mSupportingVolume = JPH::Plane{to_jolt(k_character_up), -desc.radius};
            creation->mMaxSlopeAngle = JPH::DegreesToRadians(std::clamp(settings.max_slope_angle, 0.0f, 90.0f));
            creation->mMass = std::max(settings.mass, 0.0f);
            creation->mMaxStrength = std::max(settings.push_strength, 0.0f);
            creation->mShape = shape;
            // The inner body gives the character presence: bodies collide
            // with it and the queries see it.
            creation->mInnerBodyShape = shape;
            creation->mInnerBodyLayer = object_layer(settings.layer, true);
            record.character = new JPH::CharacterVirtual{
                creation.GetPtr(), to_jolt_position(position), JPH::Quat::sIdentity(), 0, system.get()};
            record.character->SetListener(&character_listener);
            const JPH::BodyID inner = record.character->GetInnerBodyID();
            if (!inner.IsInvalid())
            {
                characters_by_body[raw_id(inner)] = &record;
            }
            record.built_radius = settings.radius;
            record.built_height = settings.height;
            record.built_layer = settings.layer;
            record.drawn = drawn;
            settle_character(record, position);
            const character_filters filter = filters(record);
            record.character->RefreshContacts(
                filter.broad_phase, filter.object_layer, filter.body, filter.shape, *temp_allocator);
            ++revision;
            return true;
        }

        // Gives @p record's character the capsule its settings now ask for,
        // in place, keeping its position, velocity and contacts. A capsule
        // that would sink into what surrounds the character (grown under a
        // low ceiling, say) is refused: the character keeps its old one,
        // and the next step tries again.
        void reshape_character(character_record& record)
        {
            const character_settings& settings = record.state->settings;
            const shape_desc desc = character_capsule(settings);
            shape_desc drawn;
            JPH::ShapeRefC shape = build_shape(desc, drawn);
            if (shape == nullptr)
            {
                return;
            }
            JPH::CharacterVirtual& character = *record.character;
            const character_filters filter = filters(record);
            const float max_penetration = 1.5f * system->GetPhysicsSettings().mPenetrationSlop;
            if (!character.SetShape(shape.GetPtr(),
                                    max_penetration,
                                    filter.broad_phase,
                                    filter.object_layer,
                                    filter.body,
                                    filter.shape,
                                    *temp_allocator))
            {
                return;
            }
            character.SetInnerBodyShape(shape.GetPtr());
            character.SetSupportingVolume(JPH::Plane{to_jolt(k_character_up), -desc.radius});
            record.built_radius = settings.radius;
            record.built_height = settings.height;
            record.drawn = drawn;
            ++revision;
        }

        // Scene -> characters, before the step: creates, reshapes, removes
        // and teleports them as their components and nodes ask.
        void sync_characters()
        {
            for (auto& entry : characters)
            {
                character_record& record = *entry;
                if (record.released)
                {
                    continue;
                }
                character_state& state = *record.state;
                if (!state.active)
                {
                    destroy_character(record);
                    state.jump_requested = false;
                    state.velocity_set = false;
                    continue;
                }
                const math::dvec3 position = decompose(record.owner->world_matrix()).position;
                if (record.character != nullptr &&
                    (state.settings.radius != record.built_radius || state.settings.height != record.built_height))
                {
                    reshape_character(record);
                }
                if (record.character == nullptr)
                {
                    create_character(record, position);
                    continue;
                }
                JPH::CharacterVirtual& character = *record.character;
                if (state.settings.layer != record.built_layer)
                {
                    record.built_layer = state.settings.layer;
                    const JPH::BodyID inner = character.GetInnerBodyID();
                    if (!inner.IsInvalid())
                    {
                        system->GetBodyInterface().SetObjectLayer(inner, object_layer(record.built_layer, true));
                    }
                    ++revision;
                }
                character.SetMaxSlopeAngle(
                    JPH::DegreesToRadians(std::clamp(state.settings.max_slope_angle, 0.0f, 90.0f)));
                character.SetMass(std::max(state.settings.mass, 0.0f));
                character.SetMaxStrength(std::max(state.settings.push_strength, 0.0f));
                if (position_moved(position, record.synced_position))
                {
                    // Game code placed the node: the character goes there.
                    character.SetPosition(to_jolt_position(position));
                    settle_character(record, position);
                    const character_filters filter = filters(record);
                    character.RefreshContacts(
                        filter.broad_phase, filter.object_layer, filter.body, filter.shape, *temp_allocator);
                }
            }
        }

        // Moves every character by one step of @p delta_seconds, before the
        // bodies are simulated: the kinematic bodies already carry the
        // velocities this step moves them at, so a character on a moving
        // platform rides along with it.
        void update_characters(float delta_seconds)
        {
            const JPH::Vec3 up = to_jolt(k_character_up);
            for (auto& entry : characters)
            {
                character_record& record = *entry;
                if (record.released || record.character == nullptr)
                {
                    continue;
                }
                character_state& state = *record.state;
                JPH::CharacterVirtual& character = *record.character;
                const JPH::Vec3 gravity = to_jolt(this->gravity * state.settings.gravity_scale);
                character.UpdateGroundVelocity();

                JPH::Vec3 walk = to_jolt(state.move_velocity);
                walk -= walk.Dot(up) * up;
                character_listener.allow_sliding = state.velocity_set || !character.IsSupported() || !walk.IsNearZero();

                JPH::Vec3 velocity;
                if (state.velocity_set)
                {
                    velocity = to_jolt(state.set_velocity) + gravity * delta_seconds;
                }
                else
                {
                    const JPH::Vec3 current = character.GetLinearVelocity();
                    const JPH::Vec3 ground_velocity = character.GetGroundVelocity();
                    const JPH::Vec3 vertical = current.Dot(up) * up;
                    // Not leaving the ground: a step up or a jump keeps its
                    // own vertical speed.
                    const bool towards_ground = (current - ground_velocity).Dot(up) < 0.1f;
                    if (character.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround && towards_ground)
                    {
                        velocity = ground_velocity;
                        if (state.jump_requested)
                        {
                            velocity += up * state.jump_speed;
                        }
                    }
                    else
                    {
                        velocity = vertical;
                    }
                    velocity += gravity * delta_seconds;
                    // Walking into a slope too steep to climb does not push
                    // the character up it.
                    velocity += character.CancelVelocityTowardsSteepSlopes(walk);
                }
                state.jump_requested = false;
                state.velocity_set = false;
                character.SetLinearVelocity(velocity);

                JPH::CharacterVirtual::ExtendedUpdateSettings update;
                update.mStickToFloorStepDown = -up * std::max(state.settings.stick_to_floor, 0.0f);
                update.mWalkStairsStepUp = up * std::max(state.settings.step_height, 0.0f);
                const character_filters filter = filters(record);
                character.ExtendedUpdate(delta_seconds,
                                         gravity,
                                         update,
                                         filter.broad_phase,
                                         filter.object_layer,
                                         filter.body,
                                         filter.shape,
                                         *temp_allocator);

                record.previous_position = record.current_position;
                record.current_position = from_jolt_position(character.GetPosition());
                record.interpolating = record.interpolating || record.previous_position != record.current_position;

                // What it achieved, not what it was asked for: a character held
                // on the ground or against a wall reads no speed into it.
                state.velocity = (record.current_position - record.previous_position) / delta_seconds;
                state.ground = from_jolt(character.GetGroundState());
                note_ride(record, state.ground != ground_state::in_air ? character.GetGroundBodyID() : JPH::BodyID{});
                const bool touching = state.ground != ground_state::in_air;
                state.ground_normal = touching ? from_jolt(character.GetGroundNormal()) : math::vec3{};
                state.ground_velocity = touching ? from_jolt(character.GetGroundVelocity()) : math::vec3{};
                runtime::node* ground = touching ? owner_of(raw_id(character.GetGroundBodyID())) : nullptr;
                state.ground_node = ground != nullptr ? ground->handle() : runtime::node_handle{};
            }
        }

        // Records whether @p record stands on a kinematic body, @p ground,
        // and, when it does, where the character was in the body's frame at
        // the start of the step, while the body is still where the previous
        // step left it.
        void note_ride(character_record& record, const JPH::BodyID& ground)
        {
            record.riding = false;
            if (ground.IsInvalid())
            {
                return;
            }
            const JPH::BodyLockRead lock{system->GetBodyLockInterface(), ground};
            if (!lock.Succeeded() || !lock.GetBody().IsKinematic())
            {
                return;
            }
            const JPH::Body& body = lock.GetBody();
            const math::quat rotation = from_jolt(body.GetRotation());
            record.riding = true;
            record.ride_body = ground;
            record.ride_previous_local =
                math::inverse(rotation) * (record.previous_position - from_jolt_position(body.GetPosition()));
        }

        // After the bodies are simulated: where each riding character ends
        // the step in its body's frame, now that the body has moved.
        void finish_rides()
        {
            for (auto& entry : characters)
            {
                character_record& record = *entry;
                if (record.released || record.character == nullptr || !record.riding)
                {
                    continue;
                }
                const JPH::BodyLockRead lock{system->GetBodyLockInterface(), record.ride_body};
                if (!lock.Succeeded())
                {
                    record.riding = false;
                    continue;
                }
                const JPH::Body& body = lock.GetBody();
                record.ride_position = from_jolt_position(body.GetPosition());
                record.ride_rotation = from_jolt(body.GetRotation());
                record.ride_current_local =
                    math::inverse(record.ride_rotation) * (record.current_position - record.ride_position);
            }
        }

        // Moves every moving character's node @p t of the way from its
        // previous step's position to its latest one, in the frame of the
        // kinematic body it rides, if any; its rotation is the game's.
        void interpolate_characters(float t)
        {
            for (auto& entry : characters)
            {
                character_record& record = *entry;
                if (record.released || record.character == nullptr || !record.interpolating)
                {
                    continue;
                }
                if (position_moved(decompose(record.owner->world_matrix()).position, record.synced_position))
                {
                    // Game code placed the node: the next step teleports the character there.
                    record.interpolating = false;
                    continue;
                }
                record.synced_position =
                    record.riding
                        ? record.ride_position + record.ride_rotation * math::lerp(record.ride_previous_local,
                                                                                   record.ride_current_local,
                                                                                   t)
                        : math::lerp(record.previous_position, record.current_position, static_cast<double>(t));
                record.owner->set_world_position(record.synced_position);
                record.interpolating = record.previous_position != record.current_position;
            }
        }

        // The pose of the body @p id, or the world's frame for an invalid id.
        void body_pose(const JPH::BodyID& id, math::dvec3& position, math::quat& rotation) const
        {
            if (id.IsInvalid())
            {
                position = math::vec3{};
                rotation = math::quat{};
                return;
            }
            JPH::RVec3 body_position;
            JPH::Quat body_rotation;
            system->GetBodyInterface().GetPositionAndRotation(id, body_position, body_rotation);
            position = from_jolt_position(body_position);
            rotation = from_jolt(body_rotation);
        }

        // The world-space frames of @p record's joint, the first body's and
        // the second's, as its bodies are now.
        std::pair<joint_world_frame, joint_world_frame> joint_frames(const joint_record& record) const
        {
            math::dvec3 position;
            math::quat rotation;
            body_pose(record.body1, position, rotation);
            joint_world_frame frame1{position + rotation * record.local_position1,
                                     math::normalize(rotation * record.local_rotation1)};
            body_pose(record.body2, position, rotation);
            joint_world_frame frame2{position + rotation * record.local_position2,
                                     math::normalize(rotation * record.local_rotation2)};
            return {frame1, frame2};
        }

        // Takes the joint's second frame, in its owner's body space, from
        // the settings and the owner's scale.
        static void set_owner_frame(joint_record& record)
        {
            const joint_settings& settings = record.state->settings;
            record.local_position2 = decompose(record.owner->world_matrix()).scale * settings.anchor;
            record.local_rotation2 = joint_frame(settings.axis, settings.normal);
        }

        // Wakes the dynamic body @p id, if it is in the simulation.
        void wake(const JPH::BodyID& id)
        {
            JPH::BodyInterface& bodies = system->GetBodyInterface();
            if (!id.IsInvalid() && bodies.IsAdded(id) && bodies.GetMotionType(id) == JPH::EMotionType::Dynamic)
            {
                bodies.ActivateBody(id);
            }
        }

        // Takes @p record's constraint out of the simulation, waking its
        // bodies so a body it held up falls.
        void drop_joint(joint_record& record)
        {
            if (record.constraint == nullptr)
            {
                return;
            }
            system->RemoveConstraint(record.constraint.GetPtr());
            record.constraint = nullptr;
            if (record.joined_pair.has_value())
            {
                const auto it = contacts.joined.find(*record.joined_pair);
                if (it != contacts.joined.end() && --it->second <= 0)
                {
                    contacts.joined.erase(it);
                }
                record.joined_pair.reset();
            }
            wake(record.body1);
            wake(record.body2);
            record.body1 = JPH::BodyID{};
            record.body2 = JPH::BodyID{};
            if (record.state != nullptr)
            {
                record.state->simulated = false;
            }
            ++revision;
        }

        // Takes out every constraint on the body @p id, before the body
        // leaves the simulation.
        void drop_joints_of(const JPH::BodyID& id)
        {
            for (auto& entry : joints)
            {
                joint_record& record = *entry;
                if (!record.released && record.constraint != nullptr && (record.body1 == id || record.body2 == id))
                {
                    drop_joint(record);
                }
            }
        }

        void compact_joints()
        {
            if (released_joints == 0)
            {
                return;
            }
            std::erase_if(joints, [](const std::unique_ptr<joint_record>& entry) { return entry->released; });
            released_joints = 0;
        }

        static void warn_joint(joint_record& record, const char* reason)
        {
            if (!record.warned)
            {
                LOG_WRN("Physics: the joint on node '%s' is not made: %s", record.owner->name().c_str(), reason);
                record.warned = true;
            }
        }

        // Takes the first body's frame from where the second's is now.
        void capture_joint(joint_record& record,
                           const JPH::BodyID& body1,
                           const JPH::BodyID& body2,
                           runtime::node* connected)
        {
            const joint_settings& settings = record.state->settings;
            set_owner_frame(record);
            math::dvec3 position2;
            math::quat rotation2;
            body_pose(body2, position2, rotation2);
            const math::dvec3 anchor2 = position2 + rotation2 * record.local_position2;
            const math::quat frame2 = math::normalize(rotation2 * record.local_rotation2);
            math::dvec3 position1;
            math::quat rotation1;
            body_pose(body1, position1, rotation1);
            const math::quat inverse1 = math::inverse(rotation1);
            record.local_rotation1 = math::normalize(inverse1 * frame2);
            if (settings.auto_connected_anchor)
            {
                record.local_position1 = inverse1 * (anchor2 - position1);
            }
            else
            {
                record.local_position1 = connected != nullptr
                                             ? decompose(connected->world_matrix()).scale * settings.connected_anchor
                                             : settings.connected_anchor;
            }
            record.captured_distance = math::distance(anchor2, position1 + rotation1 * record.local_position1);
            record.captured = true;
            record.captured_with = settings;
            record.captured_connected = connected != nullptr ? connected->handle() : runtime::node_handle{};
        }

        // Makes @p record's constraint between @p body1 (invalid for the
        // world) and @p body2 from its captured frames.
        void build_joint(joint_record& record, const JPH::BodyID& body1, const JPH::BodyID& body2)
        {
            const joint_settings& settings = record.state->settings;
            set_owner_frame(record);
            record.body1 = body1;
            record.body2 = body2;
            const auto [frame1, frame2] = joint_frames(record);
            const JPH::Ref<JPH::TwoBodyConstraintSettings> creation =
                constraint_settings(settings, frame1, frame2, record.captured_distance);
            const JPH::BodyLockInterfaceNoLock& locks = system->GetBodyLockInterfaceNoLock();
            JPH::Body* first = body1.IsInvalid() ? &JPH::Body::sFixedToWorld : locks.TryGetBody(body1);
            JPH::Body* second = locks.TryGetBody(body2);
            if (creation == nullptr || first == nullptr || second == nullptr)
            {
                record.body1 = JPH::BodyID{};
                record.body2 = JPH::BodyID{};
                return;
            }
            record.constraint = creation->Create(*first, *second);
            system->AddConstraint(record.constraint.GetPtr());
            apply_motor(*record.constraint, settings);
            JPH::BodyInterface& bodies = system->GetBodyInterface();
            if (!body1.IsInvalid() && !settings.collide_connected)
            {
                const std::uint32_t a = raw_id(body1);
                const std::uint32_t b = raw_id(body2);
                const std::uint64_t key = pair_key(std::min(a, b), std::max(a, b));
                ++contacts.joined[key];
                record.joined_pair = key;
                // Contacts the pair already has would otherwise persist.
                bodies.InvalidateContactCache(body2);
            }
            bodies.ActivateConstraint(record.constraint.GetPtr());
            record.built = settings;
            record.state->simulated = true;
            record.warned = false;
            ++revision;
        }

        // Makes, remakes or drops every joint's constraint as its bodies
        // and settings are now, after the bodies are synced.
        void sync_joints()
        {
            for (auto& entry : joints)
            {
                joint_record& record = *entry;
                if (record.released)
                {
                    continue;
                }
                const joint_state& state = *record.state;
                const joint_settings& settings = state.settings;
                if (!state.active)
                {
                    drop_joint(record);
                    continue;
                }

                const auto own = by_owner.find(record.owner);
                if (own == by_owner.end())
                {
                    drop_joint(record);
                    warn_joint(record, "its node has no rigidbody or collider");
                    continue;
                }
                const body_record& second = *own->second;

                // A connected node game code named directly wins over the
                // name; one since destroyed leaves the joint unmade.
                const bool named_directly = state.connected_node != runtime::node_handle{};
                runtime::node* connected = nullptr;
                if (named_directly || !settings.connected.empty())
                {
                    if (named_directly)
                    {
                        connected = state.connected_node.get();
                    }
                    else
                    {
                        connected = record.resolved_name == settings.connected ? record.resolved.get() : nullptr;
                        if (connected == nullptr)
                        {
                            connected = find_connected(*record.owner, core::string_id{settings.connected});
                            record.resolved_name = settings.connected;
                            record.resolved = connected != nullptr ? connected->handle() : runtime::node_handle{};
                        }
                    }
                    if (connected == nullptr || connected == record.owner)
                    {
                        drop_joint(record);
                        warn_joint(record, "its connected node is not found");
                        continue;
                    }
                }
                const body_record* first = nullptr;
                if (connected != nullptr)
                {
                    const auto other = by_owner.find(connected);
                    if (other == by_owner.end())
                    {
                        drop_joint(record);
                        warn_joint(record, "its connected node has no rigidbody or collider");
                        continue;
                    }
                    first = other->second;
                }

                // Both bodies have to be in the simulation, and one has to move.
                const bool present = !second.body.IsInvalid() && second.added &&
                                     (first == nullptr || (!first->body.IsInvalid() && first->added));
                const bool moving = second.built_type == body_type::dynamic_body ||
                                    (first != nullptr && first->built_type == body_type::dynamic_body);
                if (!present || !moving)
                {
                    drop_joint(record);
                    continue;
                }

                const JPH::BodyID body1 = first != nullptr ? first->body : JPH::BodyID{};
                const runtime::node_handle connected_handle =
                    connected != nullptr ? connected->handle() : runtime::node_handle{};
                const bool recapture = !record.captured || !same_joint_frame(record.captured_with, settings) ||
                                       record.captured_connected != connected_handle;
                if (record.constraint != nullptr &&
                    (recapture || record.body1 != body1 || record.body2 != second.body ||
                     !same_joint_build(record.built, settings)))
                {
                    drop_joint(record);
                }
                if (recapture)
                {
                    capture_joint(record, body1, second.body, connected);
                }
                if (record.constraint == nullptr)
                {
                    build_joint(record, body1, second.body);
                }
                else if (!same_joint_motor(record.built, settings))
                {
                    apply_motor(*record.constraint, settings);
                    record.built = settings;
                    system->GetBodyInterface().ActivateConstraint(record.constraint.GetPtr());
                }
            }
        }

        // Writes where every joint is to its state, after the step.
        void report_joints()
        {
            for (auto& entry : joints)
            {
                joint_record& record = *entry;
                if (record.released || record.constraint == nullptr)
                {
                    continue;
                }
                joint_state& state = *record.state;
                const auto [frame1, frame2] = joint_frames(record);
                state.rotation = math::normalize(math::inverse(frame1.rotation) * frame2.rotation);
                switch (record.built.type)
                {
                case joint_type::hinge:
                    state.position =
                        to_degrees(static_cast<const JPH::HingeConstraint&>(*record.constraint).GetCurrentAngle());
                    break;
                case joint_type::slider:
                    state.position = static_cast<const JPH::SliderConstraint&>(*record.constraint).GetCurrentPosition();
                    break;
                case joint_type::distance:
                    state.position = math::distance(frame1.position, frame2.position);
                    break;
                case joint_type::fixed:
                case joint_type::cone:
                case joint_type::six_dof:
                    state.position = 0.0f;
                    break;
                }
            }
        }

        void destroy_ragdoll(ragdoll_record& record)
        {
            if (record.ragdoll == nullptr)
            {
                return;
            }
            for (const JPH::BodyID& id : record.ragdoll->GetBodyIDs())
            {
                parts_by_body.erase(raw_id(id));
            }
            record.ragdoll->RemoveFromPhysicsSystem();
            // The ragdoll destroys its bodies, and its constraints go with it.
            record.ragdoll = nullptr;
            record.built_definition.reset();
            record.constraint_of.clear();
            record.motion.clear();
            record.masses.clear();
            record.motors_on = false;
            if (record.state != nullptr)
            {
                record.state->simulated = false;
                record.state->sleeping = false;
                record.state->speed = 0.0f;
            }
            ++revision;
        }

        void compact_ragdolls()
        {
            if (released_ragdolls == 0)
            {
                return;
            }
            std::erase_if(ragdolls, [](const std::unique_ptr<ragdoll_record>& entry) { return entry->released; });
            released_ragdolls = 0;
        }

        static void warn_ragdoll(ragdoll_record& record, const char* reason)
        {
            if (!record.warned)
            {
                LOG_WRN("Physics: the ragdoll on node '%s' is not built: %s", record.owner->name().c_str(), reason);
                record.warned = true;
            }
        }

        static float ragdoll_scale(const ragdoll_state& state)
        {
            return state.scale > 0.0f && std::isfinite(state.scale) ? state.scale : 1.0f;
        }

        // Builds @p record's ragdoll from its state's definition, every body
        // at its target, and adds it to the simulation.
        bool build_ragdoll(ragdoll_record& record)
        {
            ragdoll_state& state = *record.state;
            const ragdoll_definition& definition = *state.definition;
            const float scale = ragdoll_scale(state);
            const std::size_t count = definition.parts.size();
            JPH::Ref<JPH::RagdollSettings> settings = new JPH::RagdollSettings();
            settings->mSkeleton = new JPH::Skeleton();
            settings->mParts.resize(count);
            std::vector<JPH::Mat44> bind(count);
            const float mass_scale = scale * scale * scale;
            for (std::size_t i = 0; i < count; ++i)
            {
                const ragdoll_part_definition& part = definition.parts[i];
                settings->mSkeleton->AddJoint(part.joint_name, part.parent);
                const JPH::ShapeRefC shape = ragdoll_shape_of(part, scale);
                if (shape == nullptr)
                {
                    warn_ragdoll(record, "a part's shape cannot be built");
                    return false;
                }
                JPH::RagdollSettings::Part& body = settings->mParts[i];
                body.SetShape(shape);
                body.mPosition = to_jolt_position(state.targets[i].position);
                body.mRotation = to_jolt(state.targets[i].rotation);
                body.mMotionType = kinematic_part(state, i) ? JPH::EMotionType::Kinematic : JPH::EMotionType::Dynamic;
                body.mObjectLayer = object_layer(state.settings.layer, true);
                body.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
                body.mMassPropertiesOverride.mMass = std::max(part.mass * mass_scale, 1.0e-3f);
                body.mFriction = definition.friction;
                body.mRestitution = definition.restitution;
                body.mLinearDamping = definition.linear_damping;
                body.mAngularDamping = definition.angular_damping;
                bind[i] =
                    JPH::Mat44::sRotationTranslation(to_jolt(part.bind_rotation), to_jolt(part.bind_position * scale));
                if (part.parent >= 0)
                {
                    const JPH::Vec3 com1 =
                        settings->mParts[static_cast<std::size_t>(part.parent)].GetShape()->GetCenterOfMass();
                    body.mToParent =
                        ragdoll_constraint_of(part, com1, shape->GetCenterOfMass(), scale, definition.joint_friction);
                }
            }
            // Limits the mass ratios across the constraints and gives every
            // parent at least its children's inertia, so the chain holds
            // together; then keeps tied parts, and parts that overlap in the
            // bind pose, from colliding with each other.
            settings->Stabilize();
            settings->DisableParentChildCollisions(bind.data());
            settings->CalculateBodyIndexToConstraintIndex();
            JPH::Ref<JPH::Ragdoll> made = settings->CreateRagdoll(next_ragdoll_group, 0, system.get());
            if (made == nullptr)
            {
                if (!reported_body_limit)
                {
                    LOG_WRN("Physics: body limit (%u) reached; a ragdoll is not built", k_max_bodies);
                    reported_body_limit = true;
                }
                return false;
            }
            ++next_ragdoll_group;
            made->AddToPhysicsSystem(JPH::EActivation::Activate);
            record.ragdoll = made;
            record.built_definition = state.definition;
            record.built_scale = scale;
            record.built_layer = state.settings.layer;
            record.constraint_of.assign(count, -1);
            record.motion.resize(count);
            record.masses.resize(count);
            for (std::size_t i = 0; i < count; ++i)
            {
                record.constraint_of[i] = settings->GetConstraintIndexForBodyIndex(static_cast<int>(i));
                record.motion[i] = settings->mParts[i].mMotionType;
                record.masses[i] = settings->mParts[i].GetMassProperties().mMass;
                parts_by_body[raw_id(made->GetBodyID(static_cast<int>(i)))] = {&record, i};
            }
            record.motors_on = false;
            record.teleported = true;
            record.warned = false;
            ++revision;
            return true;
        }

        // Points the motors of @p record's ragdoll at their targets, powered,
        // or turns them off.
        void drive_ragdoll_motors(ragdoll_record& record)
        {
            const ragdoll_state& state = *record.state;
            const std::vector<ragdoll_part_definition>& parts = state.definition->parts;
            bool any_powered = false;
            for (std::size_t i = 0; i < parts.size(); ++i)
            {
                any_powered = any_powered || powered_part(state, i);
            }
            if (!any_powered && !record.motors_on)
            {
                return;
            }
            // Per-part drives change from step to step (a hit, a profile
            // blending in), so their motors are set every step.
            const bool retune = !record.motors_on || !state.drives.empty() ||
                                record.applied.motor_frequency != state.settings.motor_frequency ||
                                record.applied.motor_damping != state.settings.motor_damping ||
                                record.applied.motor_max_torque != state.settings.motor_max_torque;
            for (std::size_t i = 0; i < parts.size(); ++i)
            {
                const int index = record.constraint_of[i];
                if (index < 0 || parts[i].parent < 0)
                {
                    continue;
                }
                const bool powered = powered_part(state, i);
                const JPH::EMotorState motor_state = powered ? JPH::EMotorState::Position : JPH::EMotorState::Off;
                // The bodies sit in their joints' frames, so the target of
                // the second body's rotation relative to the first's is the
                // targets' relative rotation.
                const math::quat relative =
                    math::inverse(state.targets[static_cast<std::size_t>(parts[i].parent)].rotation) *
                    state.targets[i].rotation;
                JPH::TwoBodyConstraint* constraint = record.ragdoll->GetConstraint(index);
                if (constraint->GetSubType() == JPH::EConstraintSubType::SwingTwist)
                {
                    auto* cone = static_cast<JPH::SwingTwistConstraint*>(constraint);
                    if (retune)
                    {
                        const JPH::MotorSettings motor = part_motor(state, i);
                        cone->GetSwingMotorSettings() = motor;
                        cone->GetTwistMotorSettings() = motor;
                    }
                    cone->SetSwingMotorState(motor_state);
                    cone->SetTwistMotorState(motor_state);
                    if (powered)
                    {
                        cone->SetTargetOrientationBS(to_jolt(relative));
                    }
                }
                else if (constraint->GetSubType() == JPH::EConstraintSubType::Hinge)
                {
                    auto* hinge = static_cast<JPH::HingeConstraint*>(constraint);
                    if (retune)
                    {
                        hinge->GetMotorSettings() = part_motor(state, i);
                    }
                    hinge->SetMotorState(motor_state);
                    if (powered)
                    {
                        hinge->SetTargetOrientationBS(to_jolt(relative));
                    }
                }
            }
            record.motors_on = any_powered;
            record.applied = state.settings;
            if (any_powered)
            {
                // A motor turning towards a new target does not wake its bodies.
                record.ragdoll->Activate();
            }
        }

        // Pushes every ragdoll's state into the simulation: builds, rebuilds
        // and destroys ragdolls, sets each part's motion, drives kinematic
        // parts and motors to their targets and applies what is queued.
        void sync_ragdolls(float delta_seconds)
        {
            JPH::BodyInterface& bodies = system->GetBodyInterface();
            for (auto& entry : ragdolls)
            {
                ragdoll_record& record = *entry;
                if (record.released)
                {
                    continue;
                }
                ragdoll_state& state = *record.state;
                record.teleported = false;
                const ragdoll_definition* definition = state.definition.get();
                const bool wanted = state.active && definition != nullptr && !definition->parts.empty() &&
                                    state.targets.size() == definition->parts.size();
                if (!wanted)
                {
                    destroy_ragdoll(record);
                    state.clear_pending();
                    continue;
                }
                const float scale = ragdoll_scale(state);
                if (record.ragdoll != nullptr &&
                    (record.built_definition != state.definition || !nearly_equal(record.built_scale, scale) ||
                     record.built_layer != state.settings.layer))
                {
                    destroy_ragdoll(record);
                }
                const bool fresh = record.ragdoll == nullptr;
                if (fresh && !build_ragdoll(record))
                {
                    state.clear_pending();
                    continue;
                }
                const std::size_t count = definition->parts.size();
                const JPH::Array<JPH::BodyID>& ids = record.ragdoll->GetBodyIDs();
                if (state.teleport_requested && !fresh)
                {
                    for (std::size_t i = 0; i < count; ++i)
                    {
                        bodies.SetPositionAndRotation(ids[i],
                                                      to_jolt_position(state.targets[i].position),
                                                      to_jolt(state.targets[i].rotation),
                                                      JPH::EActivation::Activate);
                        bodies.SetLinearAndAngularVelocity(ids[i], JPH::Vec3::sZero(), JPH::Vec3::sZero());
                    }
                    record.ragdoll->ResetWarmStart();
                    record.teleported = true;
                }
                for (std::size_t i = 0; i < count; ++i)
                {
                    const JPH::EMotionType motion =
                        kinematic_part(state, i) ? JPH::EMotionType::Kinematic : JPH::EMotionType::Dynamic;
                    if (record.motion[i] != motion)
                    {
                        // The body keeps its velocity: a character that goes
                        // limp running keeps its momentum.
                        bodies.SetMotionType(ids[i], motion, JPH::EActivation::Activate);
                        record.motion[i] = motion;
                    }
                }
                drive_ragdoll_motors(record);
                const float reach = k_ragdoll_teleport_distance * scale;
                for (std::size_t i = 0; i < count; ++i)
                {
                    if (record.motion[i] != JPH::EMotionType::Kinematic)
                    {
                        continue;
                    }
                    const ragdoll_part_pose& target = state.targets[i];
                    const math::dvec3 position = from_jolt_position(bodies.GetPosition(ids[i]));
                    if (math::length(target.position - position) > reach)
                    {
                        bodies.SetPositionAndRotation(ids[i],
                                                      to_jolt_position(target.position),
                                                      to_jolt(target.rotation),
                                                      JPH::EActivation::Activate);
                        bodies.SetLinearAndAngularVelocity(ids[i], JPH::Vec3::sZero(), JPH::Vec3::sZero());
                        record.teleported = true;
                        continue;
                    }
                    bodies.MoveKinematic(
                        ids[i], to_jolt_position(target.position), to_jolt(target.rotation), delta_seconds);
                }

                float dynamic_mass = 0.0f;
                for (std::size_t i = 0; i < count; ++i)
                {
                    dynamic_mass += record.motion[i] == JPH::EMotionType::Dynamic ? record.masses[i] : 0.0f;
                }
                for (const ragdoll_impulse& impulse : state.impulses)
                {
                    if (!(dynamic_mass > 0.0f))
                    {
                        break;
                    }
                    if (!impulse.at_point)
                    {
                        for (std::size_t i = 0; i < count; ++i)
                        {
                            if (record.motion[i] == JPH::EMotionType::Dynamic)
                            {
                                bodies.AddImpulse(ids[i], to_jolt(impulse.impulse * (record.masses[i] / dynamic_mass)));
                            }
                        }
                        continue;
                    }
                    std::size_t nearest = count;
                    float nearest_distance = 0.0f;
                    for (std::size_t i = 0; i < count; ++i)
                    {
                        if (record.motion[i] != JPH::EMotionType::Dynamic)
                        {
                            continue;
                        }
                        const float distance =
                            math::length(from_jolt_position(bodies.GetCenterOfMassPosition(ids[i])) - impulse.point);
                        if (nearest == count || distance < nearest_distance)
                        {
                            nearest = i;
                            nearest_distance = distance;
                        }
                    }
                    bodies.AddImpulse(ids[nearest], to_jolt(impulse.impulse), to_jolt_position(impulse.point));
                }
                if (state.velocity_set)
                {
                    for (std::size_t i = 0; i < count; ++i)
                    {
                        if (record.motion[i] == JPH::EMotionType::Dynamic)
                        {
                            bodies.SetLinearVelocity(ids[i], to_jolt(state.velocity));
                        }
                    }
                }
                if (state.wake_requested)
                {
                    record.ragdoll->Activate();
                }
                state.clear_pending();
            }
        }

        // Writes every ragdoll's part poses, fastest speed and sleep state
        // back to its state.
        void report_ragdolls()
        {
            const JPH::BodyInterface& bodies = system->GetBodyInterface();
            for (auto& entry : ragdolls)
            {
                ragdoll_record& record = *entry;
                if (record.released || record.ragdoll == nullptr)
                {
                    continue;
                }
                ragdoll_state& state = *record.state;
                const JPH::Array<JPH::BodyID>& ids = record.ragdoll->GetBodyIDs();
                const bool restart = record.teleported || state.current.size() != ids.size();
                state.previous = state.current;
                state.current.resize(ids.size());
                float fastest = 0.0f;
                for (std::size_t i = 0; i < ids.size(); ++i)
                {
                    JPH::RVec3 position;
                    JPH::Quat rotation;
                    bodies.GetPositionAndRotation(ids[i], position, rotation);
                    state.current[i] = ragdoll_part_pose{from_jolt_position(position), from_jolt(rotation)};
                    fastest = std::max(fastest, bodies.GetLinearVelocity(ids[i]).Length());
                }
                if (restart)
                {
                    state.previous = state.current;
                }
                state.simulated = true;
                state.sleeping = !record.ragdoll->IsActive();
                state.speed = fastest;
            }
        }

        // Takes @p record's vehicle out of the simulation.
        void drop_vehicle(vehicle_record& record)
        {
            if (record.constraint == nullptr)
            {
                return;
            }
            system->RemoveStepListener(record.constraint.GetPtr());
            system->RemoveConstraint(record.constraint.GetPtr());
            record.constraint = nullptr;
            record.body = JPH::BodyID{};
            if (record.state != nullptr)
            {
                record.state->simulated = false;
            }
            ++revision;
        }

        // Takes out every vehicle carried by the body @p id, before the body
        // leaves the simulation.
        void drop_vehicles_of(const JPH::BodyID& id)
        {
            for (auto& entry : vehicles)
            {
                if (!entry->released && entry->constraint != nullptr && entry->body == id)
                {
                    drop_vehicle(*entry);
                }
            }
        }

        void compact_vehicles()
        {
            if (released_vehicles == 0)
            {
                return;
            }
            std::erase_if(vehicles, [](const std::unique_ptr<vehicle_record>& entry) { return entry->released; });
            released_vehicles = 0;
        }

        static void warn_vehicle(vehicle_record& record, const char* reason)
        {
            if (!record.warned)
            {
                LOG_WRN("Physics: the vehicle on node '%s' is not made: %s", record.owner->name().c_str(), reason);
                record.warned = true;
            }
        }

        // Makes @p record's vehicle on @p body, whose collision layer is @p layer.
        void build_vehicle(vehicle_record& record, const body_record& body, std::uint32_t layer)
        {
            const vehicle_settings& settings = record.state->settings;
            JPH::Body* carried = system->GetBodyLockInterfaceNoLock().TryGetBody(body.body);
            if (carried == nullptr)
            {
                return;
            }
            const JPH::Ref<JPH::VehicleConstraintSettings> creation = vehicle_constraint_settings(settings);
            record.constraint = new JPH::VehicleConstraint(*carried, *creation);
            record.constraint->SetVehicleCollisionTester(wheel_tester(settings, object_layer(layer, true)));
            system->AddConstraint(record.constraint.GetPtr());
            system->AddStepListener(record.constraint.GetPtr());
            record.body = body.body;
            record.built = settings;
            record.built_layer = layer;
            record.state->wheels.assign(settings.wheel_count(), vehicle_wheel_state{});
            record.state->simulated = true;
            record.warned = false;
            ++revision;
        }

        // Hands @p record's input to its vehicle, waking the body for any
        // input but none at all, as a parked car may sleep.
        void apply_vehicle_input(vehicle_record& record)
        {
            const vehicle_input& input = record.state->input;
            auto& controller = static_cast<JPH::WheeledVehicleController&>(*record.constraint->GetController());
            const bool manual = record.built.transmission == transmission_mode::manual;
            const float throttle = std::clamp(input.throttle, manual ? 0.0f : -1.0f, 1.0f);
            controller.SetDriverInput(throttle,
                                      std::clamp(input.steering, -1.0f, 1.0f),
                                      std::clamp(input.brake, 0.0f, 1.0f),
                                      std::clamp(input.handbrake, 0.0f, 1.0f));
            if (manual)
            {
                JPH::VehicleTransmission& gearbox = controller.GetTransmission();
                const auto top = static_cast<int>(gearbox.mGearRatios.size());
                gearbox.Set(std::clamp(input.gear, -1, top), 1.0f);
            }
            if (throttle != 0.0f || input.steering != 0.0f || input.brake > 0.0f || input.handbrake > 0.0f)
            {
                system->GetBodyInterface().ActivateBody(record.body);
            }
        }

        // Makes, remakes or drops every vehicle as its body and settings are
        // now, after the bodies are synced, and hands each its input.
        void sync_vehicles()
        {
            for (auto& entry : vehicles)
            {
                vehicle_record& record = *entry;
                if (record.released)
                {
                    continue;
                }
                const vehicle_state& state = *record.state;
                if (!state.active)
                {
                    drop_vehicle(record);
                    continue;
                }
                const auto own = by_owner.find(record.owner);
                if (own == by_owner.end())
                {
                    drop_vehicle(record);
                    warn_vehicle(record, "its node has no rigidbody or collider");
                    continue;
                }
                const body_record& body = *own->second;
                if (body.body.IsInvalid() || !body.added)
                {
                    drop_vehicle(record);
                    continue;
                }
                if (body.built_type != body_type::dynamic_body || body.built_trigger)
                {
                    drop_vehicle(record);
                    warn_vehicle(record, "its body is not a dynamic, solid body");
                    continue;
                }
                if (state.settings.axles.empty())
                {
                    drop_vehicle(record);
                    warn_vehicle(record, "it has no axles");
                    continue;
                }
                const std::uint32_t layer = layer_of(body);
                if (record.constraint != nullptr &&
                    (record.body != body.body || record.built_layer != layer || !(record.built == state.settings)))
                {
                    drop_vehicle(record);
                }
                if (record.constraint == nullptr)
                {
                    build_vehicle(record, body, layer);
                }
                if (record.constraint != nullptr)
                {
                    apply_vehicle_input(record);
                }
            }
        }

        // The wheel nodes of @p record, found again by name when a name
        // changed or a node is gone.
        void resolve_wheel_nodes(vehicle_record& record)
        {
            const vehicle_settings& settings = record.built;
            record.wheel_names.resize(settings.wheel_count());
            record.wheel_nodes.resize(settings.wheel_count());
            for (std::size_t index = 0; index < settings.axles.size(); ++index)
            {
                const vehicle_axle& axle = settings.axles[index];
                for (std::size_t side = 0; side < 2; ++side)
                {
                    const std::size_t wheel = index * 2 + side;
                    const std::string& name = side == 0 ? axle.left_wheel : axle.right_wheel;
                    if (record.wheel_names[wheel] != name || record.wheel_nodes[wheel].get() == nullptr)
                    {
                        runtime::node* found = find_child(*record.owner, name);
                        record.wheel_names[wheel] = name;
                        record.wheel_nodes[wheel] = found != nullptr ? found->handle() : runtime::node_handle{};
                    }
                }
            }
        }

        // Writes how every vehicle drives to its state after the step, and
        // poses its wheel nodes: in the owner's local space, its scale
        // divided out, so a wheel sits where the library has it.
        void report_vehicles()
        {
            const JPH::BodyInterface& bodies = system->GetBodyInterface();
            for (auto& entry : vehicles)
            {
                vehicle_record& record = *entry;
                if (record.released || record.constraint == nullptr)
                {
                    continue;
                }
                vehicle_state& state = *record.state;
                const JPH::VehicleConstraint& vehicle = *record.constraint;
                const auto& controller = static_cast<const JPH::WheeledVehicleController&>(*vehicle.GetController());
                const JPH::Vec3 forward = bodies.GetRotation(record.body) * to_jolt(math::world_forward);
                state.forward_speed = bodies.GetLinearVelocity(record.body).Dot(forward);
                state.engine_rpm = controller.GetEngine().GetCurrentRPM();
                state.gear = controller.GetTransmission().GetCurrentGear();

                resolve_wheel_nodes(record);
                const math::vec3 scale = decompose(record.owner->world_matrix()).scale;
                const JPH::Vec3 model_right = to_jolt(math::world_right);
                const JPH::Vec3 model_up = to_jolt(math::world_up);
                state.wheels.resize(vehicle.GetWheels().size());
                for (JPH::uint index = 0; index < vehicle.GetWheels().size(); ++index)
                {
                    const JPH::Wheel& wheel = *vehicle.GetWheel(index);
                    vehicle_wheel_state& report = state.wheels[index];
                    report.contact = wheel.HasContact();
                    report.contact_point =
                        report.contact ? from_jolt_position(wheel.GetContactPosition()) : math::dvec3{};
                    const body_record* ground = report.contact ? find(raw_id(wheel.GetContactBodyID())) : nullptr;
                    report.contact_node = ground != nullptr ? ground->owner->handle() : runtime::node_handle{};
                    report.suspension_length = wheel.GetSuspensionLength();
                    report.steer_angle = to_degrees(wheel.GetSteerAngle());
                    report.rotation = to_degrees(wheel.GetRotationAngle());
                    report.spin = to_degrees(wheel.GetAngularVelocity());

                    runtime::node* shown = record.wheel_nodes[index].get();
                    if (shown != nullptr)
                    {
                        const JPH::Mat44 local = vehicle.GetWheelLocalTransform(index, model_right, model_up);
                        const math::vec3 position = from_jolt(local.GetTranslation());
                        shown->transform.set_position(math::vec3{position.x / std::max(scale.x, k_min_extent),
                                                                 position.y / std::max(scale.y, k_min_extent),
                                                                 position.z / std::max(scale.z, k_min_extent)});
                        shown->transform.set_quaternion(from_jolt(local.GetQuaternion()));
                    }
                }
            }
        }

        void shut_down()
        {
            // A ragdoll's constraints and bodies go together.
            for (auto& entry : ragdolls)
            {
                if (entry->released)
                {
                    continue;
                }
                if (system != nullptr)
                {
                    destroy_ragdoll(*entry);
                }
                entry->state->attached = nullptr;
                entry->state->simulated = false;
            }
            ragdolls.clear();
            by_ragdoll.clear();
            parts_by_body.clear();
            released_ragdolls = 0;
            // Constraints point at their bodies, so they go first.
            for (auto& entry : vehicles)
            {
                if (entry->released)
                {
                    continue;
                }
                if (system != nullptr)
                {
                    drop_vehicle(*entry);
                }
                entry->state->attached = nullptr;
                entry->state->simulated = false;
            }
            vehicles.clear();
            by_vehicle.clear();
            released_vehicles = 0;
            for (auto& entry : joints)
            {
                if (entry->released)
                {
                    continue;
                }
                if (system != nullptr)
                {
                    drop_joint(*entry);
                }
                entry->state->attached = nullptr;
                entry->state->simulated = false;
            }
            joints.clear();
            by_joint.clear();
            released_joints = 0;
            contacts.joined.clear();
            for (auto& entry : characters)
            {
                if (entry->released)
                {
                    continue;
                }
                entry->state->attached = nullptr;
                if (system != nullptr)
                {
                    destroy_character(*entry);
                }
            }
            characters.clear();
            by_character.clear();
            characters_by_body.clear();
            released_characters = 0;
            for (auto& entry : instance_sets)
            {
                if (entry->released)
                {
                    continue;
                }
                entry->state->attached = nullptr;
                if (system != nullptr)
                {
                    destroy_instance_bodies(*entry);
                }
            }
            instance_sets.clear();
            by_instance_set.clear();
            instance_sets_by_body.clear();
            released_instance_sets = 0;
            for (auto& entry : records)
            {
                if (entry->released)
                {
                    continue;
                }
                body_record& record = *entry;
                if (record.rigidbody != nullptr)
                {
                    record.rigidbody->attached = nullptr;
                }
                if (record.collider != nullptr)
                {
                    record.collider->attached = nullptr;
                }
                if (system != nullptr)
                {
                    remove_body(record, false);
                }
                record.jolt_shape = nullptr;
            }
            records.clear();
            by_owner.clear();
            released = 0;
            by_body.clear();
            retired.clear();
            pairs.clear();
            pending.clear();
            contact_points.clear();
            (void)contacts.take();
            soft_bodies.clear(system.get());
            system.reset();
            job_system.reset();
            temp_allocator.reset();
            if (jolt_acquired)
            {
                release_jolt();
                jolt_acquired = false;
            }
            events = nullptr;
            initialized = false;
        }
    };

    world::world() : m_impl{std::make_unique<impl>()} {}

    world::~world()
    {
        quit();
    }

    void world::init(core::event_bus* events, core::job_pool& jobs)
    {
        impl& self = *m_impl;
        if (self.initialized)
        {
            return;
        }
        acquire_jolt();
        self.jolt_acquired = true;

        self.temp_allocator = std::make_unique<JPH::TempAllocatorImpl>(k_temp_allocator_bytes);
        self.job_system = std::make_unique<pool_job_system>(jobs, JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers);
        self.system = std::make_unique<JPH::PhysicsSystem>();
        self.system->Init(k_max_bodies,
                          0,
                          k_max_body_pairs,
                          k_max_contact_constraints,
                          self.broad_phase,
                          self.object_vs_broad_phase_filter,
                          self.object_layer_pair_filter);
        self.system->SetGravity(to_jolt(self.gravity));
        self.system->SetContactListener(&self.contacts);
        self.system->SetCombineFriction(combine_friction);
        self.system->SetCombineRestitution(combine_restitution);
        self.events = events;
        self.initialized = true;

        LOG_INF("Physics: Jolt %d.%d.%d up, running its jobs on the engine's worker pool (%d-way)",
                JPH_VERSION_MAJOR,
                JPH_VERSION_MINOR,
                JPH_VERSION_PATCH,
                self.job_system->GetMaxConcurrency());
    }

    void world::quit()
    {
        const bool was_up = m_impl->initialized;
        m_impl->shut_down();
        if (was_up)
        {
            LOG_INF("Physics: shut down");
        }
    }

    bool world::is_initialized() const noexcept
    {
        return m_impl->initialized;
    }

    void world::step(double delta_seconds)
    {
        impl& self = *m_impl;
        // The library simulates in single precision.
        const auto step_seconds = static_cast<float>(delta_seconds);
        if (!self.initialized || !(step_seconds > 0.0f))
        {
            return;
        }
        self.compact_records();
        self.compact_characters();
        self.compact_joints();
        self.compact_ragdolls();
        self.compact_vehicles();
        const std::size_t added = self.sync_in(step_seconds) + self.sync_instance_sets();
        if (added >= k_bulk_add_bodies)
        {
            // Bodies added one at a time leave the broad phase unbalanced
            // until the library rebuilds it on its own; after a bulk add
            // (a scene loaded, a level spawned) rebuild it before simulating.
            self.system->OptimizeBroadPhase();
        }
        self.sync_joints();
        self.sync_ragdolls(step_seconds);
        self.sync_vehicles();
        self.soft_bodies.sync_in(
            *self.system,
            step_seconds,
            [](std::uint32_t layer) -> std::uint32_t { return object_layer(layer, true); },
            *self.temp_allocator);
        self.sync_characters();
        self.update_characters(step_seconds);
        if (self.system->GetNumBodies() > 0)
        {
            self.report_update_errors(
                self.system->Update(step_seconds, 1, self.temp_allocator.get(), self.job_system.get()));
        }
        self.sync_out();
        self.report_joints();
        self.report_ragdolls();
        self.report_vehicles();
        self.soft_bodies.sync_out(*self.system);
        self.finish_rides();
        self.process_contacts();
        ++self.revision;
        self.dispatch();
        // Rebuilt bodies' old ids have had their contacts resolved.
        self.retired.clear();
    }

    void world::interpolate(float alpha)
    {
        if (m_impl->initialized)
        {
            m_impl->interpolate(alpha);
            m_impl->interpolate_characters(std::clamp(alpha, 0.0f, 1.0f));
        }
    }

    namespace
    {
        // The nodes whose bodies in the world @p self overlap @p shape placed at @p center, turned by @p rotation.
        template<typename Impl>
        std::vector<runtime::node*> overlapping(const Impl& self,
                                                const JPH::Shape& shape,
                                                const math::dvec3& center,
                                                const math::quat& rotation,
                                                bool include_triggers,
                                                std::uint32_t layer_mask)
        {
            std::vector<runtime::node*> nodes;
            if (!self.initialized)
            {
                return nodes;
            }
            const layer_mask_filter layer_filter{layer_mask};
            const trigger_body_filter body_filter{include_triggers};
            JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
            const JPH::RMat44 transform =
                JPH::RMat44::sRotationTranslation(to_jolt(rotation), to_jolt_position(center));
            self.system->GetNarrowPhaseQuery().CollideShape(&shape,
                                                            JPH::Vec3::sReplicate(1.0f),
                                                            transform,
                                                            JPH::CollideShapeSettings{},
                                                            to_jolt_position(center),
                                                            collector,
                                                            JPH::BroadPhaseLayerFilter{},
                                                            layer_filter,
                                                            body_filter);
            // The library reports hits in no fixed order: report the nodes in
            // the order their records were made, the bodies' then the
            // characters'.
            std::vector<const void*> hit;
            std::vector<std::uint32_t> hit_parts;
            for (const JPH::CollideShapeResult& result : collector.mHits)
            {
                const std::uint32_t id = raw_id(result.mBodyID2);
                if (const body_record* record = self.find(id))
                {
                    hit.push_back(record);
                }
                else if (const auto character = self.characters_by_body.find(id);
                         character != self.characters_by_body.end())
                {
                    hit.push_back(character->second);
                }
                else if (self.part_of(id) != nullptr)
                {
                    hit_parts.push_back(id);
                }
                else if (const auto set = self.instance_sets_by_body.find(id); set != self.instance_sets_by_body.end())
                {
                    hit.push_back(set->second);
                }
            }
            for (const auto& record : self.records)
            {
                if (!record->released && std::find(hit.begin(), hit.end(), record.get()) != hit.end())
                {
                    nodes.push_back(record->owner);
                }
            }
            for (const auto& record : self.characters)
            {
                if (!record->released && std::find(hit.begin(), hit.end(), record.get()) != hit.end())
                {
                    nodes.push_back(record->owner);
                }
            }
            // Then the instance collider sets' nodes, which may own bodies
            // of their own as well, each node once.
            for (const auto& record : self.instance_sets)
            {
                if (!record->released && std::find(hit.begin(), hit.end(), record.get()) != hit.end() &&
                    std::find(nodes.begin(), nodes.end(), record->owner) == nodes.end())
                {
                    nodes.push_back(record->owner);
                }
            }
            // Then the ragdolls' parts, each node once.
            for (const auto& record : self.ragdolls)
            {
                if (record->released || record->ragdoll == nullptr || hit_parts.empty())
                {
                    continue;
                }
                const JPH::Array<JPH::BodyID>& parts = record->ragdoll->GetBodyIDs();
                for (std::size_t i = 0; i < parts.size(); ++i)
                {
                    runtime::node* node = Impl::part_node(*record, i);
                    if (std::find(hit_parts.begin(), hit_parts.end(), raw_id(parts[i])) != hit_parts.end() &&
                        std::find(nodes.begin(), nodes.end(), node) == nodes.end())
                    {
                        nodes.push_back(node);
                    }
                }
            }
            return nodes;
        }

        // Whether every one of @p values is positive and finite.
        bool positive(std::initializer_list<float> values)
        {
            return std::all_of(
                values.begin(), values.end(), [](float value) { return value > 0.0f && std::isfinite(value); });
        }

        // The rotation a Jolt capsule, which runs along its Y axis, takes to
        // run along the local Z axis of @p rotation, as the engine's do.
        JPH::Quat capsule_rotation(const math::quat& rotation)
        {
            return (to_jolt(rotation) * JPH::Quat::sRotation(JPH::Vec3::sAxisX(), math::half_pi)).Normalized();
        }

        // The closest body in the world @p self that @p shape, placed at
        // @p center and turned by @p rotation, meets moving @p max_distance
        // along @p direction.
        template<typename Impl>
        std::optional<raycast_hit> cast(const Impl& self,
                                        const JPH::Shape& shape,
                                        const math::dvec3& center,
                                        const JPH::Quat& rotation,
                                        const math::vec3& direction,
                                        float max_distance,
                                        bool include_triggers,
                                        std::uint32_t layer_mask)
        {
            const float length = math::length(direction);
            if (!self.initialized || !positive({max_distance, length}))
            {
                return std::nullopt;
            }
            const math::vec3 unit = direction / length;
            // Relative to the shape's centre, which is the base offset, so
            // the cast keeps full precision far from the origin.
            const JPH::RShapeCast shape_cast{&shape,
                                             JPH::Vec3::sReplicate(1.0f),
                                             JPH::RMat44::sRotationTranslation(rotation, to_jolt_position(center)),
                                             to_jolt(unit * max_distance)};
            JPH::ShapeCastSettings settings;
            // A shape that starts out touching a body reports it at
            // distance 0 with the deepest point of the overlap.
            settings.mReturnDeepestPoint = true;
            JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
            const layer_mask_filter layer_filter{layer_mask};
            const trigger_body_filter body_filter{include_triggers};
            self.system->GetNarrowPhaseQuery().CastShape(shape_cast,
                                                         settings,
                                                         to_jolt_position(center),
                                                         collector,
                                                         JPH::BroadPhaseLayerFilter{},
                                                         layer_filter,
                                                         body_filter);
            if (!collector.HadHit())
            {
                return std::nullopt;
            }
            const JPH::ShapeCastResult& result = collector.mHit;
            raycast_hit hit;
            hit.node = self.owner_of(raw_id(result.mBodyID2));
            if (hit.node == nullptr)
            {
                return std::nullopt;
            }
            hit.distance = result.mFraction * max_distance;
            hit.point = center + from_jolt(result.mContactPointOn2);
            // The penetration axis points from the cast shape into the body
            // it hit; the surface normal faces back along it.
            const JPH::Vec3 axis = result.mPenetrationAxis;
            hit.normal = axis.IsNearZero() ? -unit : -from_jolt(axis.Normalized());
            const JPH::BodyLockRead lock{self.system->GetBodyLockInterface(), result.mBodyID2};
            hit.trigger = lock.Succeeded() && lock.GetBody().IsSensor();
            return hit;
        }
    } // namespace

    std::vector<runtime::node*> world::overlap_capsule(const math::dvec3& center,
                                                       float radius,
                                                       float half_height,
                                                       const math::quat& rotation,
                                                       bool include_triggers,
                                                       std::uint32_t layer_mask) const
    {
        if (!positive({radius}) || !(half_height >= 0.0f) || !std::isfinite(half_height))
        {
            return {};
        }
        if (half_height == 0.0f)
        {
            return overlap_sphere(center, radius, include_triggers, layer_mask);
        }
        const JPH::CapsuleShape shape{half_height, radius};
        return overlapping(*m_impl, shape, center, from_jolt(capsule_rotation(rotation)), include_triggers, layer_mask);
    }

    std::optional<raycast_hit> world::sphere_cast(const math::dvec3& center,
                                                  float radius,
                                                  const math::vec3& direction,
                                                  float max_distance,
                                                  bool include_triggers,
                                                  std::uint32_t layer_mask) const
    {
        if (!positive({radius}))
        {
            return std::nullopt;
        }
        const JPH::SphereShape shape{radius};
        return cast(
            *m_impl, shape, center, JPH::Quat::sIdentity(), direction, max_distance, include_triggers, layer_mask);
    }

    std::optional<raycast_hit> world::box_cast(const math::dvec3& center,
                                               const math::vec3& half_extents,
                                               const math::quat& rotation,
                                               const math::vec3& direction,
                                               float max_distance,
                                               bool include_triggers,
                                               std::uint32_t layer_mask) const
    {
        if (!positive({half_extents.x, half_extents.y, half_extents.z}))
        {
            return std::nullopt;
        }
        const JPH::BoxShape shape{to_jolt(half_extents), 0.0f};
        return cast(*m_impl, shape, center, to_jolt(rotation), direction, max_distance, include_triggers, layer_mask);
    }

    std::optional<raycast_hit> world::capsule_cast(const math::dvec3& center,
                                                   float radius,
                                                   float half_height,
                                                   const math::quat& rotation,
                                                   const math::vec3& direction,
                                                   float max_distance,
                                                   bool include_triggers,
                                                   std::uint32_t layer_mask) const
    {
        if (!positive({radius}) || !(half_height >= 0.0f) || !std::isfinite(half_height))
        {
            return std::nullopt;
        }
        if (half_height == 0.0f)
        {
            return sphere_cast(center, radius, direction, max_distance, include_triggers, layer_mask);
        }
        const JPH::CapsuleShape shape{half_height, radius};
        return cast(
            *m_impl, shape, center, capsule_rotation(rotation), direction, max_distance, include_triggers, layer_mask);
    }

    void world::set_layers(const collision_layers& layers)
    {
        impl& self = *m_impl;
        if (self.layers == layers)
        {
            return;
        }
        self.layers = layers;
        ++self.revision;
        if (!self.initialized)
        {
            return;
        }
        // A body at rest on something it no longer meets would sleep on in
        // the air: wake every dynamic body, so the next step finds out.
        JPH::BodyInterface& bodies = self.system->GetBodyInterface();
        for (const auto& record : self.records)
        {
            if (!record->released && record->added && record->built_type == body_type::dynamic_body)
            {
                bodies.ActivateBody(record->body);
            }
        }
    }

    const collision_layers& world::layers() const noexcept
    {
        return m_impl->layers;
    }

    std::vector<runtime::node*> world::overlap_sphere(const math::dvec3& center,
                                                      float radius,
                                                      bool include_triggers,
                                                      std::uint32_t layer_mask) const
    {
        if (!(radius > 0.0f) || !std::isfinite(radius))
        {
            return {};
        }
        const JPH::SphereShape shape{radius};
        return overlapping(*m_impl, shape, center, math::quat{}, include_triggers, layer_mask);
    }

    std::vector<runtime::node*> world::overlap_box(const math::dvec3& center,
                                                   const math::vec3& half_extents,
                                                   const math::quat& rotation,
                                                   bool include_triggers,
                                                   std::uint32_t layer_mask) const
    {
        for (const float extent : {half_extents.x, half_extents.y, half_extents.z})
        {
            if (!(extent > 0.0f) || !std::isfinite(extent))
            {
                return {};
            }
        }
        // A zero convex radius, so a small box keeps its exact extent.
        const JPH::BoxShape shape{to_jolt(half_extents), 0.0f};
        return overlapping(*m_impl, shape, center, rotation, include_triggers, layer_mask);
    }

    std::optional<raycast_hit> world::raycast(const core::math::dray& ray,
                                              float max_distance,
                                              bool include_triggers,
                                              std::uint32_t layer_mask) const
    {
        return raycast(ray, max_distance, include_triggers, layer_mask, {});
    }

    std::optional<raycast_hit> world::raycast(const core::math::dray& ray,
                                              float max_distance,
                                              bool include_triggers,
                                              std::uint32_t layer_mask,
                                              std::span<const runtime::node* const> ignore) const
    {
        const impl& self = *m_impl;
        const float length = math::length(ray.direction);
        if (!self.initialized || !(max_distance > 0.0f) || !std::isfinite(max_distance) || !(length > 0.0f) ||
            !std::isfinite(length))
        {
            return std::nullopt;
        }
        const math::vec3 direction = ray.direction / length;
        const JPH::RRayCast cast{to_jolt_position(ray.origin), to_jolt(direction * max_distance)};
        JPH::RayCastResult result;
        // Leaves out triggers unless asked for them, and the bodies of the nodes in ignore.
        struct ray_body_filter final : JPH::BodyFilter
        {
            ray_body_filter(const impl& world, bool triggers, std::span<const runtime::node* const> nodes)
                : m_world{world}, m_triggers{triggers}, m_ignore{nodes}
            {
            }

            bool ShouldCollide(const JPH::BodyID& id) const override
            {
                if (m_ignore.empty())
                {
                    return true;
                }
                return !m_world.belongs_to(raw_id(id), m_ignore);
            }

            bool ShouldCollideLocked(const JPH::Body& body) const override
            {
                return m_triggers || !body.IsSensor();
            }

        private:
            const impl& m_world;
            bool m_triggers;
            std::span<const runtime::node* const> m_ignore;
        };

        const layer_mask_filter layer_filter{layer_mask};
        const ray_body_filter body_filter{self, include_triggers, ignore};
        if (!self.system->GetNarrowPhaseQuery().CastRay(
                cast, result, JPH::BroadPhaseLayerFilter{}, layer_filter, body_filter))
        {
            return std::nullopt;
        }

        raycast_hit hit;
        hit.distance = result.mFraction * max_distance;
        hit.point = ray.origin + direction * hit.distance;
        {
            JPH::BodyLockRead lock{self.system->GetBodyLockInterface(), result.mBodyID};
            if (lock.Succeeded())
            {
                const JPH::Body& body = lock.GetBody();
                hit.normal =
                    from_jolt(body.GetWorldSpaceSurfaceNormal(result.mSubShapeID2, to_jolt_position(hit.point)));
                hit.trigger = body.IsSensor();
            }
        }
        hit.node = self.owner_of(raw_id(result.mBodyID));
        if (hit.node == nullptr)
        {
            return std::nullopt;
        }
        return hit;
    }

    void world::set_gravity(const core::math::vec3& gravity)
    {
        m_impl->gravity = gravity;
        if (m_impl->system != nullptr)
        {
            m_impl->system->SetGravity(to_jolt(gravity));
        }
    }

    core::math::vec3 world::gravity() const noexcept
    {
        return m_impl->gravity;
    }

    std::size_t world::body_count() const noexcept
    {
        std::size_t count = 0;
        for (const auto& entry : m_impl->records)
        {
            count += !entry->released && entry->added ? 1 : 0;
        }
        return count;
    }

    std::size_t world::character_count() const noexcept
    {
        std::size_t count = 0;
        for (const auto& entry : m_impl->characters)
        {
            count += !entry->released && entry->character != nullptr ? 1 : 0;
        }
        return count;
    }

    std::size_t world::ragdoll_count() const noexcept
    {
        return static_cast<std::size_t>(std::count_if(m_impl->ragdolls.begin(),
                                                      m_impl->ragdolls.end(),
                                                      [](const std::unique_ptr<ragdoll_record>& entry)
                                                      { return !entry->released && entry->ragdoll != nullptr; }));
    }

    std::size_t world::soft_body_count() const noexcept
    {
        return m_impl->soft_bodies.count();
    }

    std::size_t world::joint_count() const noexcept
    {
        std::size_t count = 0;
        for (const auto& entry : m_impl->joints)
        {
            count += !entry->released && entry->constraint != nullptr ? 1 : 0;
        }
        return count;
    }

    std::size_t world::vehicle_count() const noexcept
    {
        std::size_t count = 0;
        for (const auto& entry : m_impl->vehicles)
        {
            count += !entry->released && entry->constraint != nullptr ? 1 : 0;
        }
        return count;
    }

    std::optional<std::uint32_t> world::body_id(const runtime::node& owner) const
    {
        const auto it = m_impl->by_owner.find(&owner);
        if (it == m_impl->by_owner.end() || it->second->body.IsInvalid())
        {
            return std::nullopt;
        }
        return raw_id(it->second->body);
    }

    std::uint64_t world::revision() const noexcept
    {
        return m_impl->revision;
    }

    void world::debug_lines(std::vector<core::math::vec3>& positions, std::vector<core::math::vec3>& colors) const
    {
        const impl& self = *m_impl;
        if (!self.initialized)
        {
            return;
        }
        const JPH::BodyInterface& bodies = self.system->GetBodyInterface();
        for (const auto& entry : self.records)
        {
            if (entry->released)
            {
                continue;
            }
            const body_record& record = *entry;
            if (record.body.IsInvalid() || !record.added)
            {
                continue;
            }
            JPH::RVec3 body_position;
            JPH::Quat body_rotation;
            bodies.GetPositionAndRotation(record.body, body_position, body_rotation);
            const math::vec3 origin = from_jolt_position(body_position);
            const math::quat rotation = from_jolt(body_rotation);
            const math::vec3 color = debug_color(record, bodies.IsActive(record.body));
            const shape_desc& shape = record.drawn;
            const math::vec3 center = origin + rotation * shape.center;
            const math::vec3 x_axis = rotation * math::vec3{1.0f, 0.0f, 0.0f};
            const math::vec3 y_axis = rotation * math::vec3{0.0f, 1.0f, 0.0f};
            const math::vec3 z_axis = rotation * math::vec3{0.0f, 0.0f, 1.0f};
            switch (shape.kind)
            {
            case collider_shape::box:
            {
                std::array<math::vec3, 8> corners{};
                const std::vector<math::vec3> local = box_corners(shape.center, shape.half_extents);
                for (std::size_t i = 0; i < corners.size(); ++i)
                {
                    corners[i] = origin + rotation * local[i];
                }
                add_box(positions, colors, corners, color);
                break;
            }
            case collider_shape::sphere:
            {
                const float r = shape.radius;
                add_arc(positions, colors, center, x_axis, y_axis, r, 0.0f, math::two_pi, k_circle_segments, color);
                add_arc(positions, colors, center, x_axis, z_axis, r, 0.0f, math::two_pi, k_circle_segments, color);
                add_arc(positions, colors, center, y_axis, z_axis, r, 0.0f, math::two_pi, k_circle_segments, color);
                break;
            }
            case collider_shape::capsule:
                add_capsule(
                    positions, colors, center, {x_axis, y_axis, z_axis}, shape.radius, shape.half_height, color);
                break;
            case collider_shape::convex_hull:
            {
                const auto* hull = static_cast<const JPH::ConvexHullShape*>(record.jolt_shape.GetPtr());
                if (hull == nullptr || hull->GetSubType() != JPH::EShapeSubType::ConvexHull)
                {
                    break;
                }
                // Hull vertices are stored relative to the centre of mass.
                const JPH::RMat44 transform = bodies.GetCenterOfMassTransform(record.body);
                std::vector<JPH::uint> face;
                for (JPH::uint f = 0; f < hull->GetNumFaces(); ++f)
                {
                    face.resize(hull->GetNumVerticesInFace(f));
                    const JPH::uint count = hull->GetFaceVertices(f, static_cast<JPH::uint>(face.size()), face.data());
                    for (JPH::uint i = 0; i < count; ++i)
                    {
                        const math::vec3 from = from_jolt_position(transform * hull->GetPoint(face[i]));
                        const math::vec3 to = from_jolt_position(transform * hull->GetPoint(face[(i + 1) % count]));
                        add_segment(positions, colors, from, to, color);
                    }
                }
                break;
            }
            case collider_shape::heightfield:
                // The terrain draws its own surface.
                break;
            }
        }

        // Characters in cyan while they stand on walkable ground, orange otherwise.
        for (const auto& entry : self.characters)
        {
            if (entry->released || entry->character == nullptr)
            {
                continue;
            }
            const character_record& record = *entry;
            const math::vec3 color = record.character->GetGroundState() == JPH::CharacterBase::EGroundState::OnGround
                                         ? math::vec3{0.2f, 0.9f, 1.0f}
                                         : math::vec3{1.0f, 0.6f, 0.1f};
            const math::vec3 origin = from_jolt_position(record.character->GetPosition());
            add_capsule(positions,
                        colors,
                        origin + record.drawn.center,
                        {math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{0.0f, 1.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f}},
                        record.drawn.radius,
                        record.drawn.half_height,
                        color);
        }

        // Ragdolls: each part like a body, and each part's anchor joined to
        // where its parent part holds it.
        for (const auto& entry : self.ragdolls)
        {
            if (entry->released || entry->ragdoll == nullptr)
            {
                continue;
            }
            const ragdoll_record& record = *entry;
            const std::vector<ragdoll_part_definition>& parts = record.built_definition->parts;
            const float scale = record.built_scale;
            const JPH::Array<JPH::BodyID>& ids = record.ragdoll->GetBodyIDs();
            const auto pose_of = [&bodies, &ids](std::size_t i)
            {
                JPH::RVec3 position;
                JPH::Quat rotation;
                bodies.GetPositionAndRotation(ids[i], position, rotation);
                return ragdoll_part_pose{from_jolt_position(position), from_jolt(rotation)};
            };
            for (std::size_t i = 0; i < parts.size(); ++i)
            {
                const ragdoll_part_definition& part = parts[i];
                const ragdoll_part_pose body = pose_of(i);
                const bool awake = bodies.IsActive(ids[i]);
                const math::vec3 color = record.motion[i] == JPH::EMotionType::Kinematic
                                             ? math::vec3{0.3f, 0.6f, 1.0f}
                                             : (awake ? math::vec3{0.2f, 1.0f, 0.3f} : math::vec3{0.25f, 0.5f, 0.3f});
                const math::vec3 center = body.position + body.rotation * (part.center * scale);
                const math::quat turn = body.rotation * part.shape_rotation;
                const math::vec3 x_axis = turn * math::vec3{1.0f, 0.0f, 0.0f};
                const math::vec3 y_axis = turn * math::vec3{0.0f, 1.0f, 0.0f};
                const math::vec3 z_axis = turn * math::vec3{0.0f, 0.0f, 1.0f};
                const float r = std::max(part.radius * scale, k_min_extent);
                if (part.shape == assets::ragdoll_shape::box)
                {
                    const math::vec3 half = part.half_extents * scale;
                    std::array<math::vec3, 8> corners{};
                    for (std::size_t corner = 0; corner < corners.size(); ++corner)
                    {
                        corners[corner] = center + x_axis * ((corner & 1u) != 0 ? half.x : -half.x) +
                                          y_axis * ((corner & 2u) != 0 ? half.y : -half.y) +
                                          z_axis * ((corner & 4u) != 0 ? half.z : -half.z);
                    }
                    add_box(positions, colors, corners, color);
                }
                else if (part.shape == assets::ragdoll_shape::capsule && part.half_height * scale > k_min_extent)
                {
                    add_capsule(
                        positions, colors, center, {x_axis, y_axis, z_axis}, r, part.half_height * scale, color);
                }
                else
                {
                    add_arc(positions, colors, center, x_axis, y_axis, r, 0.0f, math::two_pi, k_circle_segments, color);
                    add_arc(positions, colors, center, x_axis, z_axis, r, 0.0f, math::two_pi, k_circle_segments, color);
                    add_arc(positions, colors, center, y_axis, z_axis, r, 0.0f, math::two_pi, k_circle_segments, color);
                }
                if (part.parent >= 0)
                {
                    const ragdoll_part_pose held = pose_of(static_cast<std::size_t>(part.parent));
                    add_segment(positions,
                                colors,
                                held.position + held.rotation * (part.parent_anchor * scale),
                                body.position + body.rotation * (part.anchor * scale),
                                joint_color());
                }
            }
        }

        // Joints: their two anchors joined, a cross on the second, its axis
        // and, for a hinge, the second body's normal; their limits about the
        // first body's frame.
        for (const auto& entry : self.joints)
        {
            if (entry->released || entry->constraint == nullptr)
            {
                continue;
            }
            const joint_record& record = *entry;
            const joint_settings& settings = record.built;
            const auto [frame1, frame2] = self.joint_frames(record);
            const math::vec3 color = joint_color();
            const math::vec3 limit_color = joint_limit_color();
            add_segment(positions, colors, frame1.position, frame2.position, color);
            for (int index = 0; index < 3; ++index)
            {
                const math::vec3 arm = frame2.axis(index) * k_joint_marker_size;
                add_segment(positions, colors, frame2.position - arm, frame2.position + arm, color);
            }
            add_segment(
                positions, colors, frame2.position, frame2.position + frame2.axis(0) * k_joint_axis_length, color);
            switch (settings.type)
            {
            case joint_type::hinge:
                add_segment(
                    positions, colors, frame2.position, frame2.position + frame2.axis(1) * k_joint_limit_radius, color);
                if (settings.limits_enabled)
                {
                    const float low = std::clamp(to_radians(settings.limit_min), -math::pi, 0.0f);
                    const float high = std::clamp(to_radians(settings.limit_max), 0.0f, math::pi);
                    add_arc(positions,
                            colors,
                            frame1.position,
                            frame1.axis(1),
                            frame1.axis(2),
                            k_joint_limit_radius,
                            low,
                            high,
                            k_circle_segments,
                            limit_color);
                    for (const float angle : {low, high})
                    {
                        add_segment(positions,
                                    colors,
                                    frame1.position,
                                    frame1.position +
                                        (frame1.axis(1) * std::cos(angle) + frame1.axis(2) * std::sin(angle)) *
                                            k_joint_limit_radius,
                                    limit_color);
                    }
                }
                break;
            case joint_type::slider:
                if (settings.limits_enabled)
                {
                    const math::vec3 low = frame1.position + frame1.axis(0) * std::min(settings.limit_min, 0.0f);
                    const math::vec3 high = frame1.position + frame1.axis(0) * std::max(settings.limit_max, 0.0f);
                    add_segment(positions, colors, low, high, limit_color);
                    for (const math::vec3& end : {low, high})
                    {
                        const math::vec3 tick = frame1.axis(1) * k_joint_marker_size;
                        add_segment(positions, colors, end - tick, end + tick, limit_color);
                    }
                }
                break;
            case joint_type::cone:
            {
                // The cone the first axis swings in: about the second axis it
                // tips towards the third, about the third towards the second.
                const float swing_y = std::clamp(to_radians(settings.cone_angle_y), 0.0f, math::pi);
                const float swing_z = std::clamp(to_radians(settings.cone_angle_z), 0.0f, math::pi);
                math::vec3 previous{};
                for (int i = 0; i <= k_circle_segments; ++i)
                {
                    const float around = math::two_pi * static_cast<float>(i) / static_cast<float>(k_circle_segments);
                    const float towards_y = std::cos(around);
                    const float towards_z = std::sin(around);
                    const float swing = std::sqrt(swing_z * swing_z * towards_y * towards_y +
                                                  swing_y * swing_y * towards_z * towards_z);
                    const math::vec3 direction =
                        frame1.axis(0) * std::cos(swing) +
                        (frame1.axis(1) * towards_y + frame1.axis(2) * towards_z) * std::sin(swing);
                    const math::vec3 point = frame1.position + direction * k_joint_limit_radius;
                    if (i > 0)
                    {
                        add_segment(positions, colors, previous, point, limit_color);
                    }
                    if (i % (k_circle_segments / 4) == 0)
                    {
                        add_segment(positions, colors, frame1.position, point, limit_color);
                    }
                    previous = point;
                }
                break;
            }
            case joint_type::fixed:
            case joint_type::distance:
            case joint_type::six_dof:
                break;
            }
        }

        // Vehicles: each wheel's rim, green on the ground and orange off it,
        // and its suspension from where it is attached to the wheel's centre.
        for (const auto& entry : self.vehicles)
        {
            if (entry->released || entry->constraint == nullptr)
            {
                continue;
            }
            const JPH::VehicleConstraint& vehicle = *entry->constraint;
            const JPH::RMat44 body_transform = bodies.GetWorldTransform(entry->body);
            for (JPH::uint index = 0; index < vehicle.GetWheels().size(); ++index)
            {
                const JPH::Wheel& wheel = *vehicle.GetWheel(index);
                const JPH::RMat44 transform =
                    vehicle.GetWheelWorldTransform(index, to_jolt(math::world_right), to_jolt(math::world_up));
                const math::vec3 center = from_jolt_position(transform.GetTranslation());
                const math::vec3 forward = from_jolt(transform.Multiply3x3(to_jolt(math::world_forward)));
                const math::vec3 up = from_jolt(transform.Multiply3x3(to_jolt(math::world_up)));
                const math::vec3 color = vehicle_color(wheel.HasContact());
                add_arc(positions,
                        colors,
                        center,
                        forward,
                        up,
                        wheel.GetSettings()->mRadius,
                        0.0f,
                        math::two_pi,
                        k_circle_segments,
                        color);
                add_segment(positions, colors, center, center + up * wheel.GetSettings()->mRadius, color);
                const math::vec3 attachment =
                    from_jolt_position(body_transform * JPH::RVec3{wheel.GetSettings()->mPosition});
                add_segment(positions, colors, attachment, center, color);
            }
        }

        self.soft_bodies.debug_lines(positions, colors);

        const math::vec3 contact_color{1.0f, 0.2f, 0.2f};
        for (const math::vec3& point : self.contact_points)
        {
            for (const math::vec3& axis :
                 {math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{0.0f, 1.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f}})
            {
                add_segment(positions,
                            colors,
                            point - axis * k_contact_marker_size,
                            point + axis * k_contact_marker_size,
                            contact_color);
            }
        }
    }

    void world::attach(runtime::node& owner, rigidbody_state& state)
    {
        if (state.attached != nullptr)
        {
            state.attached->detach(state);
        }
        state.owner = &owner;
        impl& self = *m_impl;
        if (!self.initialized)
        {
            LOG_WRN("Physics: rigidbody attached before the physics world is up; it is not simulated");
            return;
        }
        body_record& record = self.record_for(owner);
        if (record.rigidbody != nullptr && record.rigidbody != &state)
        {
            record.rigidbody->attached = nullptr;
        }
        record.rigidbody = &state;
        record.rebuild = true;
        state.attached = this;
    }

    void world::attach(runtime::node& owner, collider_state& state)
    {
        if (state.attached != nullptr)
        {
            state.attached->detach(state);
        }
        state.owner = &owner;
        impl& self = *m_impl;
        if (!self.initialized)
        {
            LOG_WRN("Physics: collider attached before the physics world is up; it is not simulated");
            return;
        }
        body_record& record = self.record_for(owner);
        if (record.collider != nullptr && record.collider != &state)
        {
            record.collider->attached = nullptr;
        }
        record.collider = &state;
        record.rebuild = true;
        state.attached = this;
    }

    void world::detach(rigidbody_state& state)
    {
        if (state.attached != this)
        {
            return;
        }
        state.attached = nullptr;
        const auto it = m_impl->by_owner.find(state.owner);
        if (it != m_impl->by_owner.end() && it->second->rigidbody == &state)
        {
            it->second->rigidbody = nullptr;
            m_impl->release_if_unused(state.owner);
        }
    }

    void world::detach(collider_state& state)
    {
        if (state.attached != this)
        {
            return;
        }
        state.attached = nullptr;
        const auto it = m_impl->by_owner.find(state.owner);
        if (it != m_impl->by_owner.end() && it->second->collider == &state)
        {
            it->second->collider = nullptr;
            m_impl->release_if_unused(state.owner);
        }
    }

    void world::attach(runtime::node& owner, character_state& state)
    {
        if (state.attached != nullptr)
        {
            state.attached->detach(state);
        }
        state.owner = &owner;
        impl& self = *m_impl;
        if (!self.initialized)
        {
            LOG_WRN("Physics: character controller attached before the physics world is up; it does not move");
            return;
        }
        self.characters.push_back(std::make_unique<character_record>());
        character_record& record = *self.characters.back();
        record.owner = &owner;
        record.state = &state;
        self.by_character[&state] = &record;
        state.attached = this;
    }

    void world::attach(runtime::node& owner, instance_collider_state& state)
    {
        if (state.attached != nullptr)
        {
            state.attached->detach(state);
        }
        state.owner = &owner;
        impl& self = *m_impl;
        if (!self.initialized)
        {
            LOG_WRN("Physics: instance colliders attached before the physics world is up; they do not collide");
            return;
        }
        self.instance_sets.push_back(std::make_unique<instance_set_record>());
        instance_set_record& record = *self.instance_sets.back();
        record.owner = &owner;
        record.state = &state;
        self.by_instance_set[&state] = &record;
        state.attached = this;
    }

    void world::detach(instance_collider_state& state)
    {
        if (state.attached != this)
        {
            return;
        }
        state.attached = nullptr;
        impl& self = *m_impl;
        const auto it = self.by_instance_set.find(&state);
        if (it == self.by_instance_set.end())
        {
            return;
        }
        instance_set_record& record = *it->second;
        self.destroy_instance_bodies(record);
        record.released = true;
        ++self.released_instance_sets;
        self.by_instance_set.erase(it);
    }

    void world::detach(character_state& state)
    {
        if (state.attached != this)
        {
            return;
        }
        state.attached = nullptr;
        impl& self = *m_impl;
        const auto it = self.by_character.find(&state);
        if (it == self.by_character.end())
        {
            return;
        }
        character_record& record = *it->second;
        self.destroy_character(record);
        record.released = true;
        ++self.released_characters;
        self.by_character.erase(it);
    }

    void world::refresh_active(character_state& state)
    {
        impl& self = *m_impl;
        const auto it = self.by_character.find(&state);
        if (!self.initialized || state.attached != this || it == self.by_character.end())
        {
            return;
        }
        character_record& record = *it->second;
        if (!state.active)
        {
            self.destroy_character(record);
            state.jump_requested = false;
            state.velocity_set = false;
        }
        else if (record.character == nullptr)
        {
            self.create_character(record, decompose(record.owner->world_matrix()).position);
        }
    }

    void world::refresh_active(runtime::node& owner)
    {
        impl& self = *m_impl;
        const auto it = self.by_owner.find(&owner);
        if (!self.initialized || it == self.by_owner.end() || it->second->body.IsInvalid())
        {
            return;
        }
        body_record& record = *it->second;
        self.set_added(record, record_active(record), decompose(owner.world_matrix()));
    }

    void world::attach(runtime::node& owner, joint_state& state)
    {
        if (state.attached != nullptr)
        {
            state.attached->detach(state);
        }
        state.owner = &owner;
        impl& self = *m_impl;
        if (!self.initialized)
        {
            LOG_WRN("Physics: joint attached before the physics world is up; it is not made");
            return;
        }
        self.joints.push_back(std::make_unique<joint_record>());
        joint_record& record = *self.joints.back();
        record.owner = &owner;
        record.state = &state;
        self.by_joint[&state] = &record;
        state.attached = this;
    }

    void world::detach(joint_state& state)
    {
        if (state.attached != this)
        {
            return;
        }
        state.attached = nullptr;
        impl& self = *m_impl;
        const auto it = self.by_joint.find(&state);
        if (it == self.by_joint.end())
        {
            return;
        }
        joint_record& record = *it->second;
        self.drop_joint(record);
        record.state = nullptr;
        record.released = true;
        ++self.released_joints;
        self.by_joint.erase(it);
    }

    void world::refresh_active(joint_state& state)
    {
        impl& self = *m_impl;
        const auto it = self.by_joint.find(&state);
        if (!self.initialized || state.attached != this || it == self.by_joint.end())
        {
            return;
        }
        if (!state.active)
        {
            self.drop_joint(*it->second);
        }
    }

    void world::attach(runtime::node& owner, ragdoll_state& state)
    {
        if (state.attached != nullptr)
        {
            state.attached->detach(state);
        }
        state.owner = &owner;
        impl& self = *m_impl;
        if (!self.initialized)
        {
            LOG_WRN("Physics: ragdoll attached before the physics world is up; it is not built");
            return;
        }
        self.ragdolls.push_back(std::make_unique<ragdoll_record>());
        ragdoll_record& record = *self.ragdolls.back();
        record.owner = &owner;
        record.state = &state;
        self.by_ragdoll[&state] = &record;
        state.attached = this;
    }

    void world::detach(ragdoll_state& state)
    {
        if (state.attached != this)
        {
            return;
        }
        state.attached = nullptr;
        impl& self = *m_impl;
        const auto it = self.by_ragdoll.find(&state);
        if (it == self.by_ragdoll.end())
        {
            return;
        }
        ragdoll_record& record = *it->second;
        self.destroy_ragdoll(record);
        record.state = nullptr;
        record.released = true;
        ++self.released_ragdolls;
        self.by_ragdoll.erase(it);
    }

    void world::refresh_active(ragdoll_state& state)
    {
        impl& self = *m_impl;
        const auto it = self.by_ragdoll.find(&state);
        if (!self.initialized || state.attached != this || it == self.by_ragdoll.end())
        {
            return;
        }
        if (!state.active)
        {
            self.destroy_ragdoll(*it->second);
        }
    }

    void world::attach(runtime::node& owner, vehicle_state& state)
    {
        if (state.attached != nullptr)
        {
            state.attached->detach(state);
        }
        state.owner = &owner;
        impl& self = *m_impl;
        if (!self.initialized)
        {
            LOG_WRN("Physics: vehicle attached before the physics world is up; it is not made");
            return;
        }
        self.vehicles.push_back(std::make_unique<vehicle_record>());
        vehicle_record& record = *self.vehicles.back();
        record.owner = &owner;
        record.state = &state;
        self.by_vehicle[&state] = &record;
        state.attached = this;
    }

    void world::detach(vehicle_state& state)
    {
        if (state.attached != this)
        {
            return;
        }
        state.attached = nullptr;
        impl& self = *m_impl;
        const auto it = self.by_vehicle.find(&state);
        if (it == self.by_vehicle.end())
        {
            return;
        }
        vehicle_record& record = *it->second;
        self.drop_vehicle(record);
        record.state = nullptr;
        record.released = true;
        ++self.released_vehicles;
        self.by_vehicle.erase(it);
    }

    void world::refresh_active(vehicle_state& state)
    {
        impl& self = *m_impl;
        const auto it = self.by_vehicle.find(&state);
        if (!self.initialized || state.attached != this || it == self.by_vehicle.end())
        {
            return;
        }
        if (!state.active)
        {
            self.drop_vehicle(*it->second);
        }
    }

    void world::attach(runtime::node& owner, soft_body_state& state)
    {
        if (state.attached != nullptr)
        {
            state.attached->detach(state);
        }
        state.owner = &owner;
        impl& self = *m_impl;
        if (!self.initialized)
        {
            LOG_WRN("Physics: soft body attached before the physics world is up; it is not built");
            return;
        }
        self.soft_bodies.attach(owner, state);
        state.attached = this;
    }

    void world::detach(soft_body_state& state)
    {
        if (state.attached != this)
        {
            return;
        }
        state.attached = nullptr;
        if (m_impl->system != nullptr)
        {
            m_impl->soft_bodies.detach(*m_impl->system, state);
        }
    }

    void world::refresh_active(soft_body_state& state)
    {
        if (m_impl->system != nullptr && state.attached == this)
        {
            m_impl->soft_bodies.refresh_active(*m_impl->system, state);
        }
    }
} // namespace runtime::physics
