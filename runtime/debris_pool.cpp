// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "physics"

#include <runtime/debris_pool.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <utility>

#include <assets/fracture.hpp>
#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/math/mat4.hpp>
#include <core/math/quat.hpp>
#include <core/math/trs.hpp>
#include <core/subscription.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/destructible_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/components/rigidbody_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/physics/physics_events.hpp>
#include <runtime/scene.hpp>

namespace runtime
{
    namespace
    {
        namespace math = core::math;

        // The lightest a piece is, so a sliver still has a mass the solver takes.
        constexpr float k_min_piece_mass = 0.01f;

        struct pending_break
        {
            node_handle target;
            math::dvec3 point;
            math::vec3 impulse;
        };

        struct piece_entry
        {
            node_handle piece;
            std::shared_ptr<const fracture_asset> fracture;
            std::size_t index{0};
            float age{0.0f};
            float lifetime{0.0f};
        };

        // The pieces of one fracture uploaded on one device, shared by every
        // piece drawn from them.
        struct piece_meshes
        {
            std::weak_ptr<const fracture_asset> fracture;
            const rendering_engine::gpu::device* device{nullptr};
            std::vector<std::shared_ptr<rendering_engine::mesh_asset>> meshes;
        };

        float piece_mass(const assets::fracture_piece& piece, float scaled, float density)
        {
            return std::max(piece.volume * scaled * density, k_min_piece_mass);
        }

        float volume_scale(const math::vec3& scale)
        {
            return std::abs(scale.x * scale.y * scale.z);
        }
    } // namespace

    struct debris_pool::impl
    {
        core::subscription collisions;
        std::vector<pending_break> pending;
        std::deque<piece_entry> live;
        std::deque<piece_entry> pooled;
        std::vector<piece_meshes> uploaded;
        std::size_t max_pieces{default_max_pieces};
        std::size_t breaks{0};

        // The uploaded meshes of @p fracture's pieces on @p device.
        const std::vector<std::shared_ptr<rendering_engine::mesh_asset>>&
        meshes_of(const std::shared_ptr<const fracture_asset>& fracture, rendering_engine::gpu::device& device)
        {
            std::erase_if(uploaded, [](const piece_meshes& entry) { return entry.fracture.expired(); });
            for (const piece_meshes& entry : uploaded)
            {
                if (entry.device == &device && entry.fracture.lock() == fracture)
                {
                    return entry.meshes;
                }
            }
            piece_meshes entry;
            entry.fracture = fracture;
            entry.device = &device;
            for (const assets::fracture_piece& piece : fracture->mesh.pieces)
            {
                const assets::mesh_data data = assets::fracture_piece_mesh(piece);
                entry.meshes.push_back(rendering_engine::upload_mesh(device, data, data.format));
            }
            uploaded.push_back(std::move(entry));
            return uploaded.back().meshes;
        }

        // A kept piece of piece @p index of @p fracture in @p owner, taken
        // out of the pool; null when none is kept.
        node* take_pooled(const scene& owner, const std::shared_ptr<const fracture_asset>& fracture, std::size_t index)
        {
            for (auto it = pooled.begin(); it != pooled.end(); ++it)
            {
                node* piece = it->piece.get();
                if (piece != nullptr && it->fracture == fracture && it->index == index && piece->scene() == &owner &&
                    !piece->is_destroy_pending())
                {
                    pooled.erase(it);
                    return piece;
                }
            }
            return nullptr;
        }

        void retire(piece_entry entry)
        {
            node* piece = entry.piece.get();
            if (piece == nullptr)
            {
                return;
            }
            piece->set_active(false);
            pooled.push_back(std::move(entry));
        }

        void break_node(node& target, destructible_component& destructible, const pending_break& blow)
        {
            scene* owner = target.scene();
            const std::shared_ptr<const fracture_asset>& fracture = destructible.fracture();
            if (owner == nullptr || fracture == nullptr)
            {
                return;
            }
            const destructible_settings& settings = destructible.settings();
            // The node's place in doubles, and the pieces about it in floats.
            const math::dmat4 world = target.world_matrix();
            const math::dvec3 origin = math::get_translation(world);
            const math::trs pose = math::to_trs(math::relative_to(world, origin));
            const math::vec3 blow_point = math::relative_to(blow.point, origin);
            const float scaled = volume_scale(pose.scale);

            // What the node was moving with, and what it is drawn and collides with.
            math::vec3 carried{};
            if (const rigidbody_component* body = target.get_component<rigidbody_component>())
            {
                carried = body->linear_velocity();
            }
            const engine_services* services = services_of(target);
            const mesh_component* drawn = target.get_component<mesh_component>();
            const bool draws = services != nullptr && services->gpu != nullptr && drawn != nullptr &&
                               (drawn->owned_material() != nullptr || drawn->material() != nullptr);
            physics::collider_settings shape;
            shape.shape = physics::collider_shape::convex_hull;
            shape.fit_to_mesh = false;
            std::shared_ptr<const physics::physics_material> surface;
            if (const collider_component* collider = target.get_component<collider_component>())
            {
                shape.layer = collider->layer();
                surface = collider->material();
            }

            const std::vector<assets::fracture_piece>& pieces = fracture->mesh.pieces;
            std::vector<math::vec3> centers;
            centers.reserve(pieces.size());
            float reach = 0.0f;
            for (const assets::fracture_piece& piece : pieces)
            {
                centers.push_back(pose.translation + pose.rotation * (pose.scale * piece.center));
                reach = std::max(reach, math::distance(centers.back(), blow_point));
            }
            reach = std::max(reach, 1.0e-3f);
            // The blow's momentum goes to the pieces near it, each weighted
            // by how near, so the pieces together carry all of it.
            std::vector<float> weights(pieces.size());
            float weighted_mass = 0.0f;
            for (std::size_t index = 0; index < pieces.size(); ++index)
            {
                const float nearness =
                    std::clamp(1.0f - math::distance(centers[index], blow_point) / reach, 0.0f, 1.0f);
                weights[index] = nearness * nearness;
                weighted_mass += weights[index] * piece_mass(pieces[index], scaled, settings.density);
            }
            const math::vec3 push = weighted_mass > 0.0f ? blow.impulse / weighted_mass : math::vec3{};

            for (std::size_t index = 0; index < pieces.size(); ++index)
            {
                const assets::fracture_piece& piece = pieces[index];
                node* debris = take_pooled(*owner, fracture, index);
                const bool fresh = debris == nullptr;
                if (fresh)
                {
                    debris = &owner->create_node(core::string_id{"debris"});
                }
                debris->transform.set_trs(math::trs{math::vec3{}, pose.rotation, pose.scale});
                debris->transform.set_position(origin + centers[index]);
                const float mass = piece_mass(piece, scaled, settings.density);
                if (fresh)
                {
                    if (draws)
                    {
                        const std::shared_ptr<rendering_engine::mesh_asset>& mesh =
                            meshes_of(fracture, *services->gpu)[index];
                        if (mesh != nullptr)
                        {
                            if (drawn->owned_material() != nullptr)
                            {
                                debris->add_component(mesh_component{drawn->owned_material(), mesh});
                            }
                            else
                            {
                                debris->add_component(mesh_component{drawn->material(), mesh});
                            }
                        }
                    }
                    physics::collider_settings hull = shape;
                    hull.points = piece.hull;
                    collider_component collider{hull};
                    collider.set_material(surface);
                    debris->add_component(std::move(collider));
                    debris->add_component(rigidbody_component{physics::body_type::dynamic_body, mass});
                }
                else
                {
                    debris->set_active(true);
                }
                if (rigidbody_component* body = debris->get_component<rigidbody_component>())
                {
                    body->set_mass(mass);
                    const math::vec3 away = centers[index] - blow_point;
                    const float apart = math::length(away);
                    math::vec3 velocity = carried + push * weights[index];
                    if (apart > 1.0e-6f)
                    {
                        velocity += away * (settings.burst_speed / apart);
                    }
                    body->set_linear_velocity(velocity);
                    body->set_angular_velocity(math::vec3{});
                }
                live.push_back(piece_entry{debris->handle(), fracture, index, 0.0f, settings.debris_lifetime});
            }
            target.set_active(false);
            ++breaks;
            LOG_DBG("debris: broke '%s' into %zu pieces", target.name().c_str(), pieces.size());
        }
    };

    debris_pool::debris_pool() : m_impl{std::make_unique<impl>()} {}

    debris_pool::~debris_pool() = default;

    void debris_pool::init(core::event_bus* events)
    {
        quit();
        if (events == nullptr)
        {
            return;
        }
        m_impl->collisions = events->subscribe<physics::collision_event>(
            [this](const physics::collision_event& event)
            {
                if (event.impulse <= 0.0f || event.self == nullptr || event.other == nullptr)
                {
                    return;
                }
                // The blow on each side pushes it away from the other.
                const auto consider = [&](node& hit, const math::vec3& towards_other)
                {
                    const destructible_component* destructible = hit.get_component<destructible_component>();
                    if (destructible != nullptr && !destructible->is_broken() && destructible->break_impulse() > 0.0f &&
                        event.impulse >= destructible->break_impulse())
                    {
                        request_break(hit, event.point, towards_other * -event.impulse);
                    }
                };
                consider(*event.self, event.normal);
                consider(*event.other, -event.normal);
            });
    }

    void debris_pool::quit()
    {
        m_impl->collisions = core::subscription{};
        m_impl->pending.clear();
        m_impl->live.clear();
        m_impl->pooled.clear();
        m_impl->uploaded.clear();
        m_impl->breaks = 0;
    }

    bool debris_pool::request_break(node& target, const core::math::dvec3& point, const core::math::vec3& impulse)
    {
        destructible_component* destructible = target.get_component<destructible_component>();
        if (destructible == nullptr || destructible->is_broken() || destructible->fracture() == nullptr ||
            destructible->fracture()->mesh.pieces.empty())
        {
            return false;
        }
        destructible->mark_broken();
        m_impl->pending.push_back(pending_break{target.handle(), point, impulse});
        return true;
    }

    void debris_pool::update(float delta_seconds)
    {
        impl& self = *m_impl;
        std::vector<pending_break> breaking;
        breaking.swap(self.pending);
        for (const pending_break& blow : breaking)
        {
            node* target = blow.target.get();
            destructible_component* destructible =
                target != nullptr ? target->get_component<destructible_component>() : nullptr;
            if (destructible != nullptr && !target->is_destroy_pending())
            {
                self.break_node(*target, *destructible, blow);
            }
        }

        const float step = std::isfinite(delta_seconds) ? std::max(delta_seconds, 0.0f) : 0.0f;
        std::deque<piece_entry> kept;
        for (piece_entry& entry : self.live)
        {
            if (entry.piece.get() == nullptr)
            {
                continue;
            }
            entry.age += step;
            if (entry.age >= entry.lifetime)
            {
                self.retire(std::move(entry));
            }
            else
            {
                kept.push_back(std::move(entry));
            }
        }
        self.live = std::move(kept);
        while (self.live.size() > self.max_pieces)
        {
            piece_entry oldest = std::move(self.live.front());
            self.live.pop_front();
            self.retire(std::move(oldest));
        }
        std::erase_if(self.pooled, [](const piece_entry& entry) { return entry.piece.get() == nullptr; });
        while (self.pooled.size() > self.max_pieces)
        {
            if (node* piece = self.pooled.front().piece.get())
            {
                if (scene* owner = piece->scene())
                {
                    owner->destroy_node(*piece);
                }
            }
            self.pooled.pop_front();
        }
    }

    void debris_pool::set_max_pieces(std::size_t count)
    {
        m_impl->max_pieces = std::max<std::size_t>(count, 1);
    }

    std::size_t debris_pool::max_pieces() const noexcept
    {
        return m_impl->max_pieces;
    }

    std::size_t debris_pool::live_pieces() const noexcept
    {
        return m_impl->live.size();
    }

    std::size_t debris_pool::pooled_pieces() const noexcept
    {
        return m_impl->pooled.size();
    }

    std::size_t debris_pool::breaks() const noexcept
    {
        return m_impl->breaks;
    }

    std::vector<node*> debris_pool::pieces() const
    {
        std::vector<node*> out;
        out.reserve(m_impl->live.size());
        for (const piece_entry& entry : m_impl->live)
        {
            if (node* piece = entry.piece.get())
            {
                out.push_back(piece);
            }
        }
        return out;
    }
} // namespace runtime
