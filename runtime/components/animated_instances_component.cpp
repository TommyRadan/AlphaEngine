// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "animation"

#include <runtime/components/animated_instances_component.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <filesystem>
#include <utility>

#include <assets/animation_texture.hpp>
#include <assets/gltf_importer.hpp>
#include <assets/vertex.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/math/dmat4.hpp>
#include <core/math/quat.hpp>
#include <core/os/os.hpp>
#include <core/time.hpp>
#include <rendering_engine/animated_instances.hpp>
#include <rendering_engine/materials/animated_instance_material.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/gltf_model.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/animation_textures.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/gltf_instantiate.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>

namespace runtime
{
    namespace detail
    {
        // Keeps the model a hand-off character draws with alive for as long
        // as the character's nodes live: they draw with its materials.
        struct animated_instances_model_holder
        {
            std::shared_ptr<const rendering_engine::gltf_model> model;
        };
    } // namespace detail

    namespace
    {
        namespace math = core::math;

        // glTF's +Y up turned to the engine's +Z up, as instantiate_gltf
        // stands a model upright.
        constexpr float k_half_sqrt2 = 0.70710678118f;
        constexpr math::quat k_gltf_to_engine{k_half_sqrt2, k_half_sqrt2, 0.0f, 0.0f};

        math::mat4 local_matrix(const assets::gltf_node& node)
        {
            return math::translate(node.translation) * math::to_mat4(node.rotation) * math::scale(node.scale);
        }

        // The node drawing the model's skinned primitives: the one named
        // @p name, else the first with a skin and a skinned primitive.
        std::size_t find_mesh_node(const assets::gltf_document& document, const std::string& name)
        {
            for (std::size_t n = 0; n < document.nodes.size(); ++n)
            {
                const assets::gltf_node& node = document.nodes[n];
                if (!name.empty() && node.name != name)
                {
                    continue;
                }
                const bool skinned = std::any_of(
                    node.primitives.begin(),
                    node.primitives.end(),
                    [&](std::size_t p) { return p < document.primitives.size() && document.primitives[p].skinned; });
                if (skinned && (node.skin != assets::gltf_npos || !name.empty()))
                {
                    return n;
                }
            }
            return assets::gltf_npos;
        }

        // Where the mesh node sits under a node the model is instantiated
        // under: the upright turn, then its rest pose up its parents.
        math::mat4 model_root(const assets::gltf_document& document, std::size_t mesh_node)
        {
            math::mat4 world = local_matrix(document.nodes[mesh_node]);
            for (std::size_t parent = document.nodes[mesh_node].parent; parent != assets::gltf_npos;
                 parent = document.nodes[parent].parent)
            {
                world = local_matrix(document.nodes[parent]) * world;
            }
            return math::to_mat4(k_gltf_to_engine) * world;
        }

        // A clip's own time at @p time seconds into it, wrapped into a loop
        // or held within the clip.
        float wrap_clip_time(const assets::animation_texture_clip& clip, float time, bool loop)
        {
            if (clip.duration <= 0.0f)
            {
                return 0.0f;
            }
            if (!loop)
            {
                return std::clamp(time, 0.0f, clip.duration);
            }
            const float wrapped = std::fmod(time, clip.duration);
            return wrapped < 0.0f ? wrapped + clip.duration : wrapped;
        }

        math::aabb box_of(const rendering_engine::instance_animation& animation)
        {
            return math::aabb{math::vec3{animation.bounds_min.x, animation.bounds_min.y, animation.bounds_min.z},
                              math::vec3{animation.bounds_max.x, animation.bounds_max.y, animation.bounds_max.z}};
        }
    } // namespace

    struct animated_instances_component::instance
    {
        math::trs placement{};
        math::vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};
        std::size_t clip{0};
        float speed{1.0f};
        // The clip's time at animation time 0, in seconds, unwrapped.
        float phase{0.0f};
        bool loop{true};

        // A cross-fade from what it played before, over fade_seconds from
        // fade_start in animation time.
        bool fading{false};
        std::size_t from_clip{0};
        float from_speed{1.0f};
        float from_phase{0.0f};
        bool from_loop{true};
        double fade_start{0.0};
        float fade_seconds{0.0f};

        // The character slot drawing it, while handed.
        std::optional<std::size_t> slot;
    };

    struct animated_instances_component::draw
    {
        std::shared_ptr<rendering_engine::mesh_asset> mesh;
        std::unique_ptr<rendering_engine::material> material;
        rendering_engine::mesh_proxy_handle proxy{};
    };

    struct animated_instances_component::character_slot
    {
        // The node placed where its instance stands, at the scene's root so
        // a clone of the crowd's node copies none, and the model's root under
        // it, which carries the animator.
        node_handle node;
        node_handle root;
        std::optional<std::size_t> instance;

        // Whether both nodes still live: a character something destroyed is
        // spawned again.
        bool alive() const noexcept
        {
            return node.get() != nullptr && root.get() != nullptr;
        }
    };

    struct animated_instances_component::state
    {
        std::shared_ptr<const assets::animation_texture> texture;
        std::shared_ptr<const rendering_engine::gltf_model> model;
        // The key the texture uploads under in the asset cache.
        std::string texture_key;
        // Whether the texture and the model the references name were asked
        // for, each once its reference is set.
        bool texture_tried{false};
        bool model_tried{false};

        std::vector<instance> instances;
        double time{0.0};
        std::optional<math::vec3> viewer;

        // The node the component is on, which places a handed character
        // when code moves its instance.
        node_handle owner;
        rendering_engine::render_world* world{nullptr};
        bool active{true};
        std::vector<draw> draws;
        bool draws_failed{false};
        math::mat4 root{1.0f};

        // The records last written, which change only when an instance does,
        // the node moves or the render origin moves.
        bool records_dirty{true};
        uint64_t owner_version{0};
        math::dvec3 origin{};
        std::vector<rendering_engine::mesh_instance> records;
        std::vector<rendering_engine::instance_animation> animations;
        std::optional<math::aabb> world_bounds;

        std::vector<character_slot> slots;
        // Whether a spawn of the pool waits for the scene's deferred
        // commands, and whether the model gave no animator to spawn with.
        bool spawn_pending{false};
        bool spawn_failed{false};
        // What each update's hand-off reuses: the free slots and the copies
        // within reach, by distance.
        std::vector<std::size_t> free_slots;
        std::vector<std::pair<float, std::size_t>> nearest;
    };

    namespace
    {
        // The keys of uploads made for sources handed over with no
        // reference: one apiece, never reused.
        std::atomic<std::uint64_t> next_source_key{1};
    } // namespace

    animated_instances_component::animated_instances_component() : m_state(std::make_unique<state>()) {}

    animated_instances_component::~animated_instances_component() = default;

    animated_instances_component::animated_instances_component(animated_instances_component&& other) noexcept = default;

    animated_instances_component&
    animated_instances_component::operator=(animated_instances_component&& other) noexcept = default;

    void animated_instances_component::set_sources(std::shared_ptr<const assets::animation_texture> texture,
                                                   std::shared_ptr<const rendering_engine::gltf_model> model_source,
                                                   std::string_view reference)
    {
        destroy_draws();
        if (texture == nullptr)
        {
            m_state->texture_key.clear();
        }
        else if (!reference.empty())
        {
            m_state->texture_key = std::string{reference};
        }
        else
        {
            m_state->texture_key = "animated-instances:" + std::to_string(next_source_key.fetch_add(1));
        }
        const bool same_model = model_source == m_state->model;
        m_state->texture = std::move(texture);
        m_state->model = std::move(model_source);
        m_state->texture_tried = true;
        m_state->model_tried = true;
        m_state->draws_failed = false;
        if (same_model)
        {
            // The pool's characters stay, holding in place on the new clips.
            for (const character_slot& character : m_state->slots)
            {
                node* root = character.root.get();
                if (auto* animator = root != nullptr ? root->get_component<animator_component>() : nullptr)
                {
                    hold_in_place(*animator);
                }
            }
        }
        else
        {
            // Characters of another model: the copies go back to the draw and
            // the pool is spawned again from the new one.
            for (std::size_t index = 0; index < m_state->instances.size(); ++index)
            {
                take_back(index);
            }
            destroy_characters();
            m_state->spawn_failed = false;
        }
        mark_changed();
    }

    const assets::animation_texture* animated_instances_component::texture() const noexcept
    {
        return m_state->texture.get();
    }

    bool animated_instances_component::can_draw() const noexcept
    {
        return m_state->texture != nullptr && m_state->model != nullptr && !m_state->draws_failed;
    }

    std::size_t animated_instances_component::find_clip(std::string_view name) const noexcept
    {
        if (m_state->texture == nullptr)
        {
            return no_clip;
        }
        const std::optional<std::size_t> found = m_state->texture->find_clip(name);
        return found.value_or(no_clip);
    }

    std::size_t animated_instances_component::add_instance(
        const math::trs& placement, std::size_t clip, float speed, float time, bool loop)
    {
        if (m_state->texture != nullptr && clip >= m_state->texture->clips.size())
        {
            return no_instance;
        }
        instance data;
        data.placement = placement;
        data.clip = clip;
        data.speed = speed;
        data.loop = loop;
        data.phase = time - static_cast<float>(m_state->time) * speed;
        m_state->instances.push_back(data);
        mark_changed();
        return m_state->instances.size() - 1;
    }

    void animated_instances_component::clear_instances()
    {
        for (std::size_t index = 0; index < m_state->instances.size(); ++index)
        {
            if (m_state->instances[index].slot.has_value())
            {
                take_back(index);
            }
        }
        m_state->instances.clear();
        mark_changed();
    }

    bool animated_instances_component::remove_instance(std::size_t index)
    {
        state& s = *m_state;
        if (index >= s.instances.size())
        {
            return false;
        }
        take_back(index);
        if (index + 1 != s.instances.size())
        {
            s.instances[index] = s.instances.back();
            // A handed instance moved into the place keeps its character.
            if (const std::optional<std::size_t> slot = s.instances[index].slot; slot.has_value())
            {
                s.slots[*slot].instance = index;
            }
        }
        s.instances.pop_back();
        mark_changed();
        return true;
    }

    std::size_t animated_instances_component::instance_count() const noexcept
    {
        return m_state->instances.size();
    }

    bool animated_instances_component::set_instance_placement(std::size_t index, const math::trs& placement)
    {
        if (index >= m_state->instances.size())
        {
            return false;
        }
        instance& data = m_state->instances[index];
        data.placement = placement;
        if (node* owner = m_state->owner.get(); owner != nullptr && data.slot.has_value())
        {
            place_character(*owner, index);
        }
        mark_changed();
        return true;
    }

    math::trs animated_instances_component::instance_placement(std::size_t index) const
    {
        return index < m_state->instances.size() ? m_state->instances[index].placement : math::trs{};
    }

    bool animated_instances_component::set_instance_tint(std::size_t index, const math::vec4& tint)
    {
        if (index >= m_state->instances.size())
        {
            return false;
        }
        m_state->instances[index].tint = tint;
        mark_changed();
        return true;
    }

    bool animated_instances_component::play_instance(
        std::size_t index, std::size_t clip, float fade_seconds, float time, bool loop)
    {
        if (index >= m_state->instances.size() ||
            (m_state->texture != nullptr && clip >= m_state->texture->clips.size()))
        {
            return false;
        }
        instance& data = m_state->instances[index];
        const auto now = static_cast<float>(m_state->time);
        if (fade_seconds > 0.0f)
        {
            data.fading = true;
            data.from_clip = data.clip;
            data.from_speed = data.speed;
            data.from_phase = data.phase;
            data.from_loop = data.loop;
            data.fade_start = m_state->time;
            data.fade_seconds = fade_seconds;
        }
        else
        {
            data.fading = false;
        }
        data.clip = clip;
        data.loop = loop;
        data.phase = time - now * data.speed;
        if (data.slot.has_value() && m_state->texture != nullptr)
        {
            node* root = m_state->slots[*data.slot].root.get();
            if (auto* animator = root != nullptr ? root->get_component<animator_component>() : nullptr)
            {
                const std::size_t played = animator->find_clip(m_state->texture->clips[clip].name);
                if (animator->play(played, fade_seconds, loop ? playback::loop : playback::once, data.speed))
                {
                    animator->seek(time);
                }
            }
        }
        mark_changed();
        return true;
    }

    bool animated_instances_component::set_instance_speed(std::size_t index, float speed)
    {
        if (index >= m_state->instances.size())
        {
            return false;
        }
        instance& data = m_state->instances[index];
        const auto now = static_cast<float>(m_state->time);
        // The clip carries on from where it is.
        data.phase = now * data.speed + data.phase - now * speed;
        data.speed = speed;
        if (data.slot.has_value())
        {
            node* root = m_state->slots[*data.slot].root.get();
            if (auto* animator = root != nullptr ? root->get_component<animator_component>() : nullptr)
            {
                animator->set_speed(speed);
            }
        }
        mark_changed();
        return true;
    }

    std::size_t animated_instances_component::instance_clip(std::size_t index) const
    {
        if (index >= m_state->instances.size())
        {
            return no_clip;
        }
        const instance& data = m_state->instances[index];
        if (data.slot.has_value() && m_state->texture != nullptr)
        {
            node* root = m_state->slots[*data.slot].root.get();
            if (const auto* animator = root != nullptr ? root->get_component<animator_component>() : nullptr)
            {
                const std::size_t playing = animator->current_clip();
                if (playing < animator->clips().size() && animator->clips()[playing] != nullptr)
                {
                    const std::size_t found = find_clip(animator->clips()[playing]->name());
                    if (found != no_clip)
                    {
                        return found;
                    }
                }
            }
        }
        return data.clip;
    }

    float animated_instances_component::instance_time(std::size_t index) const
    {
        if (index >= m_state->instances.size())
        {
            return 0.0f;
        }
        const instance& data = m_state->instances[index];
        if (data.slot.has_value())
        {
            node* root = m_state->slots[*data.slot].root.get();
            if (const auto* animator = root != nullptr ? root->get_component<animator_component>() : nullptr)
            {
                return animator->current_time();
            }
        }
        return clip_time(data);
    }

    float animated_instances_component::instance_speed(std::size_t index) const
    {
        return index < m_state->instances.size() ? m_state->instances[index].speed : 0.0f;
    }

    bool animated_instances_component::is_handed(std::size_t index) const
    {
        return index < m_state->instances.size() && m_state->instances[index].slot.has_value();
    }

    node* animated_instances_component::character(std::size_t index) const
    {
        if (!is_handed(index))
        {
            return nullptr;
        }
        return m_state->slots[*m_state->instances[index].slot].node.get();
    }

    double animated_instances_component::animation_time() const noexcept
    {
        return m_state->time;
    }

    float animated_instances_component::clip_time(const instance& data) const
    {
        const float time = static_cast<float>(m_state->time) * data.speed + data.phase;
        if (m_state->texture == nullptr || data.clip >= m_state->texture->clips.size())
        {
            return time;
        }
        return wrap_clip_time(m_state->texture->clips[data.clip], time, data.loop);
    }

    void animated_instances_component::advance(double seconds)
    {
        m_state->time += seconds;
        for (instance& data : m_state->instances)
        {
            if (!data.fading)
            {
                continue;
            }
            // A fade's blend weight moves every frame, so its record does.
            if (m_state->time - data.fade_start >= data.fade_seconds)
            {
                data.fading = false;
            }
            m_state->records_dirty = true;
        }
    }

    void animated_instances_component::set_viewer(std::optional<math::vec3> position)
    {
        m_state->viewer = position;
    }

    math::vec3 animated_instances_component::clip_velocity(std::size_t clip) const noexcept
    {
        if (m_state->texture == nullptr || clip >= m_state->texture->clips.size())
        {
            return math::vec3{};
        }
        // The model stands under the upright turn, so its drift does too.
        return k_gltf_to_engine * m_state->texture->clips[clip].drift;
    }

    void animated_instances_component::update_hand_offs(node& owner, const math::vec3& viewer)
    {
        state& s = *m_state;
        if (s.model == nullptr || s.texture == nullptr)
        {
            return;
        }

        // A character something destroyed gives its copy back to the GPU and
        // is spawned again.
        free_dead_characters();
        std::size_t alive = 0;
        for (std::size_t slot = 0; slot < std::min<std::size_t>(s.slots.size(), near_count); ++slot)
        {
            alive += s.slots[slot].alive() ? 1 : 0;
        }
        if (alive < near_count && !s.spawn_pending && !s.spawn_failed)
        {
            request_characters(owner);
        }

        // The instances' distances from the viewer, measured in the owner's
        // matrix relative to it, so a far-off crowd keeps its precision.
        const math::mat4 owner_matrix = math::relative_to(owner.world_matrix(), math::dvec3{viewer});
        const auto distance_of = [&](const instance& data)
        {
            const math::vec4 placed = owner_matrix * math::vec4{data.placement.translation, 1.0f};
            return math::length(math::vec3{placed.x, placed.y, placed.z});
        };
        // A copy is handed back no nearer than it is handed over, so it never
        // goes back and forth at one distance.
        const float release = std::max(release_distance, near_distance);

        for (std::size_t index = 0; index < s.instances.size(); ++index)
        {
            const instance& data = s.instances[index];
            if (!data.slot.has_value())
            {
                continue;
            }
            if (*data.slot >= near_count || distance_of(data) > release)
            {
                take_back(index);
            }
            else
            {
                place_character(owner, index);
            }
        }

        s.free_slots.clear();
        for (std::size_t slot = 0; slot < std::min<std::size_t>(s.slots.size(), near_count); ++slot)
        {
            if (!s.slots[slot].instance.has_value() && s.slots[slot].alive())
            {
                s.free_slots.push_back(slot);
            }
        }
        if (s.free_slots.empty())
        {
            return;
        }
        s.nearest.clear();
        for (std::size_t index = 0; index < s.instances.size(); ++index)
        {
            const instance& data = s.instances[index];
            if (!data.slot.has_value())
            {
                const float distance = distance_of(data);
                if (distance <= near_distance)
                {
                    s.nearest.emplace_back(distance, index);
                }
            }
        }
        // The nearest of them, as many as there are free characters.
        const std::size_t taken = std::min(s.nearest.size(), s.free_slots.size());
        if (taken < s.nearest.size())
        {
            std::nth_element(
                s.nearest.begin(), s.nearest.begin() + static_cast<std::ptrdiff_t>(taken), s.nearest.end());
        }
        for (std::size_t k = 0; k < taken; ++k)
        {
            hand_to_character(owner, s.nearest[k].second, s.free_slots[k]);
        }
    }

    void animated_instances_component::free_dead_characters()
    {
        state& s = *m_state;
        for (character_slot& character : s.slots)
        {
            if (!character.alive() && character.instance.has_value())
            {
                s.instances[*character.instance].slot.reset();
                character.instance.reset();
                mark_changed();
            }
        }
    }

    void animated_instances_component::request_characters(node& owner)
    {
        scene* owner_scene = owner.scene();
        if (owner_scene == nullptr)
        {
            return;
        }
        m_state->spawn_pending = true;
        owner_scene->defer(
            [handle = owner.handle()]
            {
                node* target = handle.get();
                auto* crowd = target != nullptr ? target->get_component<animated_instances_component>() : nullptr;
                if (crowd != nullptr)
                {
                    crowd->spawn_characters(*target);
                }
            });
    }

    void animated_instances_component::spawn_characters(node& owner)
    {
        state& s = *m_state;
        s.spawn_pending = false;
        scene* owner_scene = owner.scene();
        if (owner_scene == nullptr || s.model == nullptr)
        {
            return;
        }
        // Up to the pool's count, in the place of any character that went.
        for (std::size_t slot = 0; slot < near_count; ++slot)
        {
            if (slot < s.slots.size() && s.slots[slot].alive())
            {
                continue;
            }
            // At the scene's root, placed where its copy stands as it is
            // handed one, so the crowd's node holds none of the pool.
            node& placed = owner_scene->create_node(core::string_id{"animated_instance_character"});
            placed.add_component<detail::animated_instances_model_holder>(
                detail::animated_instances_model_holder{s.model});
            const std::vector<node*> roots = instantiate_gltf(*s.model, placed);
            character_slot made;
            made.node = placed.handle();
            if (!roots.empty())
            {
                if (auto* animator = roots.front()->get_component<animator_component>())
                {
                    made.root = roots.front()->handle();
                    hold_in_place(*animator);
                }
            }
            placed.set_active(false);
            if (made.root.get() == nullptr)
            {
                LOG_WRN("animated instances: the model '%s' has no animator to hand instances to", model.c_str());
                owner_scene->destroy_node(placed);
                s.spawn_failed = true;
                return;
            }
            if (slot < s.slots.size())
            {
                s.slots[slot] = made;
            }
            else
            {
                s.slots.push_back(made);
            }
        }
    }

    void animated_instances_component::hold_in_place(animator_component& animator) const
    {
        const state& s = *m_state;
        if (animator.skeleton() == nullptr)
        {
            return;
        }
        // The animator's clips, by name, each with the drift its baked clip
        // lost: none for a texture not baked in place, and none without a
        // texture, which clears what an earlier texture held.
        std::vector<math::vec3> drift(animator.clips().size());
        bool any = false;
        for (std::size_t c = 0; s.texture != nullptr && c < drift.size(); ++c)
        {
            const std::size_t baked = animator.clips()[c] != nullptr ? find_clip(animator.clips()[c]->name()) : no_clip;
            if (baked != no_clip)
            {
                drift[c] = s.texture->clips[baked].drift;
                any = any || math::dot(drift[c], drift[c]) > 0.0f;
            }
        }
        const std::size_t held = any ? root_joint() : animation::no_joint;
        if (any && held >= animator.skeleton()->joint_count())
        {
            LOG_WRN("animated instances: the model '%s' has no skinned root joint to hold in place", model.c_str());
        }
        animator.set_root_drift(held, held != animation::no_joint ? std::move(drift) : std::vector<math::vec3>{});
    }

    std::size_t animated_instances_component::root_joint() const
    {
        // The skin's root joint, as the bake holds it: the first of the mesh
        // node's skin whose parent is not one of its joints. The skeleton a
        // model instantiates with makes each joint's index its node's index
        // (gltf_skeleton), so the node's index is the joint's, whatever its
        // name and whether another node shares it.
        if (m_state->model == nullptr)
        {
            return animation::no_joint;
        }
        const assets::gltf_document& document = m_state->model->document;
        const std::size_t mesh_node = find_mesh_node(document, mesh);
        if (mesh_node == assets::gltf_npos || document.nodes[mesh_node].skin >= document.skins.size())
        {
            return animation::no_joint;
        }
        const std::vector<std::size_t>& joints = document.skins[document.nodes[mesh_node].skin].joints;
        for (const std::size_t joint : joints)
        {
            if (joint < document.nodes.size() &&
                std::find(joints.begin(), joints.end(), document.nodes[joint].parent) == joints.end())
            {
                return joint;
            }
        }
        return animation::no_joint;
    }

    void animated_instances_component::place_character(node& owner, std::size_t index)
    {
        state& s = *m_state;
        const instance& data = s.instances[index];
        if (!data.slot.has_value())
        {
            return;
        }
        character_slot& character = s.slots[*data.slot];
        node* target = character.node.get();
        node* root = character.root.get();
        if (target == nullptr || root == nullptr)
        {
            return;
        }
        // The owner's matrix and the copy's placement, about the owner's own
        // position, which the character's keeps in doubles.
        const math::dvec3 origin = owner.world_position();
        const math::trs pose =
            math::to_trs(math::relative_to(owner.world_matrix(), origin) * math::to_mat4(data.placement));
        target->transform.set_trs(pose);
        target->transform.set_position(origin + math::dvec3{pose.translation});
    }

    void animated_instances_component::hand_to_character(node& owner, std::size_t index, std::size_t slot)
    {
        state& s = *m_state;
        instance& data = s.instances[index];
        character_slot& character = s.slots[slot];
        node* target = character.node.get();
        node* root = character.root.get();
        auto* animator = root != nullptr ? root->get_component<animator_component>() : nullptr;
        if (target == nullptr || animator == nullptr || data.clip >= s.texture->clips.size())
        {
            return;
        }
        const std::size_t played = animator->find_clip(s.texture->clips[data.clip].name);
        if (!animator->play(played, 0.0f, data.loop ? playback::loop : playback::once, data.speed))
        {
            return;
        }
        animator->seek(clip_time(data));
        data.fading = false;
        data.slot = slot;
        character.instance = index;
        place_character(owner, index);
        if (scene* owner_scene = target->scene(); owner_scene != nullptr && owner_scene->is_traversing())
        {
            owner_scene->defer_set_active(*target, true);
        }
        else
        {
            target->set_active(true);
        }
        mark_changed();
    }

    void animated_instances_component::take_back(std::size_t index)
    {
        state& s = *m_state;
        instance& data = s.instances[index];
        if (!data.slot.has_value())
        {
            return;
        }
        character_slot& character = s.slots[*data.slot];
        node* target = character.node.get();
        node* root = character.root.get();
        if (const auto* animator = root != nullptr ? root->get_component<animator_component>() : nullptr;
            animator != nullptr && s.texture != nullptr)
        {
            // The clip and time the character plays now, by name: one the
            // texture lacks keeps the instance's own clip.
            const std::size_t playing = animator->current_clip();
            if (playing < animator->clips().size() && animator->clips()[playing] != nullptr)
            {
                const std::size_t found = find_clip(animator->clips()[playing]->name());
                if (found != no_clip)
                {
                    data.clip = found;
                    data.phase = animator->current_time() - static_cast<float>(s.time) * data.speed;
                }
            }
        }
        if (target != nullptr)
        {
            if (scene* owner_scene = target->scene(); owner_scene != nullptr && owner_scene->is_traversing())
            {
                owner_scene->defer_set_active(*target, false);
            }
            else
            {
                target->set_active(false);
            }
        }
        if (character.instance == index)
        {
            character.instance.reset();
        }
        data.slot.reset();
        mark_changed();
    }

    std::optional<math::aabb> animated_instances_component::world_bounds() const noexcept
    {
        return m_state->world_bounds;
    }

    void animated_instances_component::mark_changed() noexcept
    {
        m_state->records_dirty = true;
    }

    void animated_instances_component::on_attach(node& owner)
    {
        scene* owner_scene = owner.scene();
        m_state->world = owner_scene != nullptr ? owner_scene->world() : nullptr;
        m_state->owner = owner.handle();
        // Loaded now, so a script that adds the component can name the
        // texture's clips at once.
        load_sources(services_of(owner));
    }

    void animated_instances_component::on_update(node& owner)
    {
        const engine_services* services = services_of(owner);
        if (services != nullptr && services->time != nullptr)
        {
            advance(services->time->delta_time());
        }
        if (near_count == 0 && m_state->slots.empty())
        {
            return;
        }
        std::optional<math::vec3> viewer = m_state->viewer;
        if (!viewer.has_value() && m_state->world != nullptr)
        {
            const rendering_engine::render_world& world = *m_state->world;
            if (const rendering_engine::camera_proxy* camera = world.camera(world.active_camera()))
            {
                const math::dvec3 origin = world.render_origin();
                viewer = math::vec3{static_cast<float>(camera->world.m[12] + origin.x),
                                    static_cast<float>(camera->world.m[13] + origin.y),
                                    static_cast<float>(camera->world.m[14] + origin.z)};
            }
        }
        if (viewer.has_value())
        {
            update_hand_offs(owner, *viewer);
        }
    }

    void animated_instances_component::on_destroy()
    {
        destroy_draws();
        destroy_characters();
        m_state->world = nullptr;
    }

    void animated_instances_component::destroy_characters()
    {
        for (character_slot& character : m_state->slots)
        {
            if (node* target = character.node.get(); target != nullptr && target->scene() != nullptr)
            {
                target->scene()->destroy_node(*target);
            }
        }
        m_state->slots.clear();
    }

    void animated_instances_component::on_active_changed(node& /*owner*/, bool active)
    {
        m_state->active = active;
        if (!active)
        {
            destroy_draws();
            // The characters stand at the scene's root, so they go with the
            // crowd only by being handed back.
            for (std::size_t index = 0; index < m_state->instances.size(); ++index)
            {
                take_back(index);
            }
        }
    }

    void animated_instances_component::load_sources(const engine_services* services)
    {
        state& s = *m_state;
        if (services == nullptr)
        {
            return;
        }
        if (!s.texture_tried && !animation.empty())
        {
            s.texture_tried = true;
            std::string error;
            s.texture = animation::load_animation_texture(animation, services->asset_database, &error);
            if (s.texture == nullptr)
            {
                LOG_WRN("animated instances: the animation texture '%s' did not load: %s",
                        animation.c_str(),
                        error.c_str());
            }
            s.texture_key = animation;
        }
        if (!s.model_tried && !model.empty() && services->assets != nullptr)
        {
            s.model_tried = true;
            try
            {
                if (const std::optional<core::guid> id = core::guid::parse(model); id.has_value())
                {
                    s.model = std::make_shared<rendering_engine::gltf_model>(services->assets->load_gltf(*id));
                }
                else
                {
                    s.model = std::make_shared<rendering_engine::gltf_model>(
                        services->assets->load_gltf(core::os::utf8_path(model)));
                }
            }
            catch (const std::exception& error)
            {
                LOG_WRN("animated instances: the model '%s' did not load: %s", model.c_str(), error.what());
            }
        }
    }

    void animated_instances_component::make_draws(const engine_services* services)
    {
        state& s = *m_state;
        if (!s.draws.empty() || s.draws_failed || s.world == nullptr || s.texture == nullptr || s.model == nullptr ||
            services == nullptr || services->renderer == nullptr || services->assets == nullptr)
        {
            return;
        }
        const assets::gltf_document& document = s.model->document;
        const std::size_t mesh_node = find_mesh_node(document, mesh);
        if (mesh_node == assets::gltf_npos)
        {
            LOG_WRN("animated instances: the model '%s' has no skinned node%s%s",
                    model.c_str(),
                    mesh.empty() ? "" : " named ",
                    mesh.c_str());
            s.draws_failed = true;
            return;
        }
        s.root = model_root(document, mesh_node);
        std::shared_ptr<rendering_engine::texture_asset> animation_map =
            services->assets->load_animation_texture(s.texture_key, *s.texture);
        if (animation_map == nullptr)
        {
            s.draws_failed = true;
            return;
        }
        const std::shared_ptr<rendering_engine::material_template> tmpl =
            rendering_engine::animated_instance_material_template(services->renderer->materials());
        if (tmpl == nullptr)
        {
            s.draws_failed = true;
            return;
        }
        namespace names = rendering_engine::animated_instance_material_names;
        for (const std::size_t p : document.nodes[mesh_node].primitives)
        {
            if (p >= document.primitives.size() || !document.primitives[p].skinned || p >= s.model->meshes.size() ||
                s.model->meshes[p] == nullptr)
            {
                continue;
            }
            // A vertex texture holds the first skinned primitive's vertices
            // alone, so it draws that one.
            if (s.texture->kind == assets::animation_texture_kind::vertices)
            {
                if (!s.draws.empty())
                {
                    break;
                }
                if (s.model->meshes[p]->vertex_count != s.texture->entries)
                {
                    LOG_WRN("animated instances: the animation texture '%s' holds %u vertices and the model '%s' draws "
                            "%u: it was baked from another mesh",
                            animation.c_str(),
                            s.texture->entries,
                            model.c_str(),
                            s.model->meshes[p]->vertex_count);
                    s.draws_failed = true;
                    return;
                }
            }
            draw made;
            made.mesh = s.model->meshes[p];
            made.material = rendering_engine::make_animated_instance_material(tmpl, *s.texture, animation_map);
            const std::size_t material_index = document.primitives[p].material;
            if (material_index != assets::gltf_npos && material_index < document.materials.size())
            {
                const assets::gltf_material& description = document.materials[material_index];
                made.material->set_vector(names::color, description.base_color_factor);
                made.material->set_vector(
                    names::surface, math::vec4{description.roughness_factor, description.metallic_factor, 0.0f, 0.0f});
                if (description.base_color_texture != assets::gltf_npos &&
                    description.base_color_texture < s.model->textures.size() &&
                    s.model->textures[description.base_color_texture] != nullptr)
                {
                    made.material->set_texture(names::albedo_map, s.model->textures[description.base_color_texture]);
                }
            }
            s.draws.push_back(std::move(made));
        }
        if (s.draws.empty())
        {
            LOG_WRN("animated instances: the model '%s' has no skinned primitive to draw", model.c_str());
            s.draws_failed = true;
        }
        s.records_dirty = true;
    }

    void animated_instances_component::destroy_draws()
    {
        state& s = *m_state;
        if (s.world != nullptr)
        {
            for (draw& made : s.draws)
            {
                if (made.proxy.valid())
                {
                    s.world->destroy_mesh(made.proxy);
                }
            }
        }
        s.draws.clear();
        s.records_dirty = true;
    }

    void animated_instances_component::prepare(node& owner)
    {
        if (!m_state->active || m_state->world == nullptr)
        {
            return;
        }
        const engine_services* services = services_of(owner);
        load_sources(services);
        make_draws(services);
    }

    void animated_instances_component::extract(node& owner)
    {
        state& s = *m_state;
        if (!s.active || s.world == nullptr)
        {
            return;
        }
        prepare(owner);
        if (s.draws.empty())
        {
            return;
        }
        // A character destroyed since the update gives its copy back to this
        // frame's draw.
        free_dead_characters();
        rendering_engine::render_world& world = *s.world;
        for (draw& made : s.draws)
        {
            rendering_engine::set_animation_time(*made.material, static_cast<float>(s.time));
        }

        const uint64_t version = owner.world_version();
        if (version != s.owner_version || world.render_origin() != s.origin)
        {
            s.owner_version = version;
            s.origin = world.render_origin();
            s.records_dirty = true;
        }
        if (!s.records_dirty)
        {
            return;
        }
        s.records_dirty = false;

        // The instances the GPU draws, in render space, each with its clips
        // and the box their poses keep within.
        const math::mat4 owner_matrix = render_matrix(owner, world);
        s.records.clear();
        s.animations.clear();
        s.world_bounds.reset();
        for (const instance& data : s.instances)
        {
            if (data.slot.has_value())
            {
                continue;
            }
            rendering_engine::mesh_instance record;
            record.model = owner_matrix * math::to_mat4(data.placement) * s.root;
            record.color = data.tint;
            rendering_engine::instance_animation animation_record;
            if (data.fading)
            {
                const float weight =
                    data.fade_seconds > 0.0f
                        ? std::clamp(static_cast<float>(s.time - data.fade_start) / data.fade_seconds, 0.0f, 1.0f)
                        : 1.0f;
                animation_record = rendering_engine::make_instance_animation(
                    *s.texture, data.from_clip, data.from_speed, data.from_phase, data.from_loop);
                rendering_engine::blend_instance_animation(
                    animation_record, *s.texture, data.clip, data.speed, data.phase, data.loop, weight);
            }
            else
            {
                animation_record =
                    rendering_engine::make_instance_animation(*s.texture, data.clip, data.speed, data.phase, data.loop);
            }
            const math::aabb box = math::transform(box_of(animation_record), record.model);
            s.world_bounds = s.world_bounds.has_value() ? math::merge(*s.world_bounds, box) : box;
            s.records.push_back(record);
            s.animations.push_back(animation_record);
        }

        for (draw& made : s.draws)
        {
            rendering_engine::mesh_description description;
            description.mesh = made.mesh;
            description.mat = made.material.get();
            description.bounds = s.world_bounds;
            description.casts_shadow = casts_shadow;
            description.placed = false;
            description.instanced = true;
            description.name = "animated instances";
            if (!made.proxy.valid())
            {
                made.proxy = world.create_mesh(description, math::mat4{1.0f});
            }
            else
            {
                world.set_mesh_source(made.proxy, description);
            }
            rendering_engine::mesh_indirect_args args{};
            args.index_count = made.mesh->index_count;
            args.instance_count = static_cast<uint32_t>(s.records.size());
            world.write_mesh_instances(
                made.proxy, s.records, s.animations, 0, static_cast<uint32_t>(s.records.size()), args);
        }
    }
} // namespace runtime
