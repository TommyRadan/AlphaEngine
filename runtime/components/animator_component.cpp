// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/animator_component.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

#include <core/event_engine.hpp>
#include <core/job_pool.hpp>
#include <core/log.hpp>
#include <core/math/aabb.hpp>
#include <core/math/frustum.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/animation/ik.hpp>
#include <runtime/components/drawn_bounds.hpp>
#include <runtime/components/mesh_component.hpp>

#include <runtime/engine_services.hpp>

#include <alpha/config.hpp>
#if ALPHA_WITH_PHYSICS
#include <runtime/components/character_controller_component.hpp>
#include <runtime/physics/physics_world.hpp>
#endif
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace runtime
{
    namespace
    {
        namespace math = core::math;
        using animation::animation_clip;
        using animation::no_joint;

        // Layers blended at once. A burst of cross-fades beyond this drops
        // the faintest outgoing layer rather than growing without bound.
        constexpr std::size_t max_layers = 8;

        // Below this total the blend weights carry no usable direction.
        constexpr float weight_epsilon = 1e-6f;

        // One clip playing at its own time, speed and blend weight. Both the
        // latest fixed step's values and the previous step's are kept so the
        // render-time sample can sit between them. A layer with no clip is
        // the bind pose.
        struct layer
        {
            std::size_t clip{no_clip};
            playback mode{playback::loop};
            float speed{1.0f};

            // Seconds; unwrapped for a loop (wrapped only when sampled) so
            // the render-time interpolation never runs backwards across the
            // loop point.
            double time{0.0};
            double previous_time{0.0};

            float weight{1.0f};
            float previous_weight{1.0f};
            float target_weight{1.0f};

            // Weight per second towards target_weight; 0 snaps.
            float fade_rate{0.0f};
        };

        struct node_binding
        {
            std::size_t joint{no_joint};
            node_handle target;
            math::quat pre_rotation{};
        };

        struct skin_binding
        {
            std::size_t skin{0};
            std::size_t mesh_joint{no_joint};
            node_handle mesh_node;
        };

        // A mesh whose morph-target weights follow a joint's weight
        // curves, and the weights it rests at where no clip drives them.
        struct morph_binding
        {
            std::size_t joint{no_joint};
            node_handle mesh_node;
            std::vector<float> rest;

            // The graph's weights for the mesh at the latest fixed step and
            // the one before it, and whether any clip it plays drives them.
            std::vector<float> graph_weights;
            std::vector<float> graph_previous_weights;
            bool graph_driven{false};

            // The mesh's targets' names, by which a graph layer's morph mask
            // finds them, and the target each shape of the face rig is,
            // taken on the main thread whenever the mesh's targets change.
            std::vector<std::string> names;
            assets::face_targets face;
        };

        struct machine_state
        {
            std::string name;
            std::size_t clip{no_clip};
            playback mode{playback::loop};
            float speed{1.0f};
        };

        struct transition
        {
            // no_clip: from any state.
            std::size_t from{no_clip};
            std::string trigger;
            std::size_t to{no_clip};
            float fade_seconds{0.0f};
        };

        bool interpolating(const layer& l)
        {
            return l.time != l.previous_time || l.weight != l.previous_weight;
        }
    } // namespace

    namespace
    {
        // A camera an animator's update interval is measured from.
        struct animator_view
        {
            math::vec3 eye{0.0f, 0.0f, 0.0f};
            const math::frustum* frustum{nullptr};
            // The render origin the camera's eye and frustum are relative to.
            math::dvec3 origin{};
        };

        // The cameras of @p world that render: the active camera, and every
        // enabled camera with a view of its own.
        void collect_animator_views(const rendering_engine::render_world* world, std::vector<animator_view>& views)
        {
            if (world == nullptr)
            {
                return;
            }
            const rendering_engine::camera_proxy_handle active = world->active_camera();
            const std::span<const rendering_engine::camera_proxy> cameras = world->cameras();
            for (std::size_t i = 0; i < cameras.size(); ++i)
            {
                const rendering_engine::camera_proxy& camera = cameras[i];
                if (!camera.enabled || (!camera.own_view() && !(world->camera_at(i) == active)))
                {
                    continue;
                }
                views.push_back(animator_view{math::vec3{camera.world.m[12], camera.world.m[13], camera.world.m[14]},
                                              &camera.frustum,
                                              world->render_origin()});
            }
        }

        // The distance from @p point to the nearest point of @p box (0 inside it).
        float distance_to(const math::aabb& box, const math::vec3& point)
        {
            const math::vec3 nearest{std::clamp(point.x, box.min.x, box.max.x),
                                     std::clamp(point.y, box.min.y, box.max.y),
                                     std::clamp(point.z, box.min.z, box.max.z)};
            return math::distance(point, nearest);
        }
    } // namespace

    struct animator_component::impl
    {
        std::shared_ptr<const animation::skeleton> skeleton;
        std::vector<std::shared_ptr<const animation_clip>> clips;

        // The joints some clip drives: the only ones that are blended and
        // written to bound nodes. Every other joint holds its bind pose.
        std::vector<std::size_t> animated_joints;
        std::vector<bool> animated;

        // The joints whose morph-target weights some clip drives: the only
        // ones whose bound meshes are given weights.
        std::vector<bool> weights_animated;

        std::vector<layer> layers;
        std::vector<node_binding> node_bindings;

        // The face layer: the face asset's expressions and the shapes'
        // weights they give at the frame being applied, and the joints the
        // face turns (the jaw, the left eye, the right eye; no_joint where
        // the face rig maps none), found once the face is set.
        animation::face_state face;
        animation::lip_sync lip;
        animation::face_shape_weights face_shapes{};
        std::array<std::size_t, 3> face_joints{no_joint, no_joint, no_joint};

        // Per IK solver of the graph: the target game code gave it, and for
        // foot placement the eased offset of the ground under it from the
        // character's floor, with the latest step's floor (empty unless that
        // step found ground under the foot) and the ground it found: the
        // node it belongs to (empty when none), the point in world space and
        // in that node's frame, and the normal in world space.
        struct ik_goal
        {
            enum class kind : uint8_t
            {
                none,
                position,
                node,
            };
            kind source{kind::none};
            math::vec3 position{0.0f, 0.0f, 0.0f};
            node_handle target;
            float weight{1.0f};
            // A world-space rotation for a full-body effector's joint.
            std::optional<math::quat> rotation;
            float ground_offset{0.0f};
            std::optional<math::vec3> floor;
            node_handle ground;
            math::vec3 ground_point{0.0f, 0.0f, 0.0f};
            math::vec3 ground_local{0.0f, 0.0f, 0.0f};
            math::vec3 ground_normal{0.0f, 0.0f, 1.0f};
            // How high the tip stood above the planted foot's tip at the latest
            // step, in the skeleton's model space, as it was animated.
            std::optional<float> lift;
        };
        std::vector<ik_goal> ik_goals;
        float pelvis_drop{0.0f};
        // Each joint's model-space place in the bind pose, the turn a foot's
        // heel and toe turn from; filled when foot placement first needs it.
        std::vector<math::trs> bind_model;

        // The node the animator sits on: the frame IK falls back to.
        node_handle owner;

        // Where root motion goes, and what it moved the target by last.
        node_handle root_target;
        root_motion_mode root_mode{root_motion_mode::none};
        math::trs applied_root_motion{};
        std::vector<skin_binding> skin_bindings;
        std::vector<morph_binding> morph_bindings;
        std::vector<machine_state> states;
        std::vector<transition> transitions;
        std::size_t current_state{no_clip};

        // The graph playing in place of the layers, when one is set, and
        // the local poses it evaluated to at the latest fixed step and the
        // one before it.
        animation::graph_instance graph;
        std::vector<math::trs> graph_pose;
        std::vector<math::trs> graph_previous_pose;

        // Motion matching: per graph motion, the database it loads; what
        // game code asks for, a velocity and facing or a trajectory; and the
        // spring that predicts the trajectory from the velocity, with the
        // facing it heads for.
        std::vector<std::shared_ptr<const animation::motion_database_asset>> motion_databases;
        std::optional<math::vec3> desired_velocity;
        std::optional<math::vec3> desired_facing;
        std::vector<animator_component::trajectory_point> trajectory;
        animation::trajectory_spring spring;
        bool spring_started{false};
        float goal_yaw{0.0f};
        std::vector<animation::motion_trajectory_point> motion_points;

        // The rig run over the graph's pose, the world positions of its
        // point inputs, and per joint whether it moves the joint.
        animation::rig_instance rig;
        std::vector<std::pair<std::string, math::dvec3>> rig_points;
        std::vector<bool> rig_moved;

        // The pose override: the joints it poses, their model-space poses
        // and its weight; per joint, its index in the override (or none),
        // and whether the override wrote the joint's bound node, which goes
        // back to its bind pose when the override ends.
        std::vector<std::size_t> override_joints;
        std::vector<math::trs> override_poses;
        // Per override slot, the joint's own weight (empty: 1 each).
        std::vector<float> override_joint_weights;
        float override_weight{0.0f};
        std::vector<std::size_t> override_slot;
        std::vector<bool> override_written;

        // The clip events the latest step crossed.
        std::vector<animation::fired_clip_event> fired;
        std::vector<const animation::clip_event*> crossed;

        // The update LOD: the animator's own override of the setting, the
        // interval the latest step chose, the steps counted against it, the
        // seconds the steps skipped since the latest update let pass, and
        // how many times the animator has advanced.
        std::optional<bool> update_lod;
        unsigned int interval{1};
        std::uint64_t steps{0};
        double pending_seconds{0.0};
        std::uint64_t updates{0};

        // Set whenever the sampled pose may differ from the one last
        // written; apply() is a no-op otherwise.
        bool needs_apply{true};

        // Scratch reused across frames.
        std::vector<math::trs> pose;
        std::vector<math::trs> layer_pose;

        // The joint each clip's drift is taken off, and the drift per clip,
        // in the skeleton's model space per second (set_root_drift).
        std::size_t drift_joint{no_joint};
        std::vector<math::vec3> drift;
        std::vector<math::vec3> sum_translation;
        std::vector<math::quat> sum_rotation;
        std::vector<math::vec3> sum_scale;
        std::vector<math::mat4> model;
        std::vector<math::mat4> palette;
        std::vector<float> weights;
        std::vector<animation::weighted_clip_sample> weight_samples;

        impl() = default;

        impl(std::shared_ptr<const animation::skeleton> in_skeleton,
             std::vector<std::shared_ptr<const animation_clip>> in_clips)
            : skeleton{std::move(in_skeleton)}, clips{std::move(in_clips)}
        {
            const std::size_t count = skeleton ? skeleton->joint_count() : 0;
            animated.assign(count, false);
            weights_animated.assign(count, false);
            for (const auto& clip : clips)
            {
                note_animated(clip.get());
            }
        }

        // Marks the joints @p clip poses and the joints whose weights it
        // drives.
        void note_animated(const animation_clip* clip)
        {
            if (clip == nullptr)
            {
                return;
            }
            const std::size_t count = animated.size();
            for (const animation::joint_track& track : clip->tracks())
            {
                const bool posed = !track.translation.empty() || !track.rotation.empty() || !track.scale.empty();
                if (!track.weights.empty() && track.joint < count)
                {
                    weights_animated[track.joint] = true;
                }
                if (posed && track.joint < count && !animated[track.joint])
                {
                    animated[track.joint] = true;
                    animated_joints.push_back(track.joint);
                }
            }
        }

        const animation_clip* clip_at(std::size_t index) const
        {
            return index < clips.size() ? clips[index].get() : nullptr;
        }

        double duration(std::size_t clip) const
        {
            const animation_clip* c = clip_at(clip);
            return c != nullptr ? static_cast<double>(c->duration()) : 0.0;
        }

        // Where on the clip an (unwrapped) layer time falls.
        double wrapped_time(const layer& l, double time) const
        {
            const double length = duration(l.clip);
            if (length <= 0.0)
            {
                return 0.0;
            }
            if (l.mode == playback::once)
            {
                return std::clamp(time, 0.0, length);
            }
            const double wrapped = std::fmod(time, length);
            return wrapped < 0.0 ? wrapped + length : wrapped;
        }

        bool finished(const layer& l) const
        {
            if (l.clip == no_clip || l.mode != playback::once)
            {
                return false;
            }
            return l.speed >= 0.0f ? l.time >= duration(l.clip) : l.time <= 0.0;
        }

        void start(std::size_t clip, float fade_seconds, playback mode, float speed)
        {
            layer fresh;
            fresh.clip = clip;
            fresh.mode = mode;
            fresh.speed = speed;
            // Played backwards, a clip starts from its end.
            fresh.time = speed < 0.0f ? duration(clip) : 0.0;
            fresh.previous_time = fresh.time;

            if (!(fade_seconds > 0.0f))
            {
                layers.clear();
                layers.push_back(fresh);
                needs_apply = true;
                return;
            }

            if (layers.empty())
            {
                // Nothing playing: fade in from the bind pose.
                layers.push_back(layer{});
            }
            const float rate = 1.0f / fade_seconds;
            for (layer& l : layers)
            {
                l.target_weight = 0.0f;
                l.fade_rate = rate;
            }
            fresh.weight = 0.0f;
            fresh.previous_weight = 0.0f;
            fresh.target_weight = 1.0f;
            fresh.fade_rate = rate;
            layers.push_back(fresh);

            while (layers.size() > max_layers)
            {
                // Drop the faintest outgoing layer (never the new one).
                const auto faintest =
                    std::min_element(layers.begin(),
                                     layers.end() - 1,
                                     [](const layer& a, const layer& b) { return a.weight < b.weight; });
                layers.erase(faintest);
            }
            needs_apply = true;
        }

        // Plays the graph on by a step and evaluates it, keeping the
        // previous evaluation for apply() to blend from.
        void advance_graph(double delta_seconds)
        {
            graph.advance(static_cast<float>(delta_seconds));
            std::swap(graph_previous_pose, graph_pose);
            graph.evaluate(graph_pose);
            if (rig.is_valid())
            {
                rig.evaluate(graph_pose, &graph, static_cast<float>(delta_seconds));
            }
            for (morph_binding& binding : morph_bindings)
            {
                std::swap(binding.graph_previous_weights, binding.graph_weights);
                binding.graph_driven =
                    graph.evaluate_weights(binding.joint, binding.rest, binding.graph_weights, binding.names);
                if (binding.graph_previous_weights.size() != binding.graph_weights.size())
                {
                    binding.graph_previous_weights = binding.graph_weights;
                }
            }
            needs_apply = true;
        }

        // Evaluates the graph where it stands as both the latest and the
        // previous step, so the next apply() writes it without a blend.
        void settle_graph()
        {
            graph.evaluate(graph_pose);
            if (rig.is_valid())
            {
                rig.evaluate(graph_pose, &graph);
            }
            graph_previous_pose = graph_pose;
            for (morph_binding& binding : morph_bindings)
            {
                binding.graph_driven =
                    graph.evaluate_weights(binding.joint, binding.rest, binding.graph_weights, binding.names);
                binding.graph_previous_weights = binding.graph_weights;
            }
            needs_apply = true;
        }

        void advance(double delta_seconds)
        {
            // A layer that has faded all the way out contributes nothing to
            // the interval about to start; drop it (the newest layer stays).
            if (layers.size() > 1)
            {
                const std::size_t before = layers.size();
                layers.erase(std::remove_if(layers.begin(),
                                            layers.end() - 1,
                                            [](const layer& l) { return l.weight <= 0.0f && l.target_weight <= 0.0f; }),
                             layers.end() - 1);
                needs_apply = needs_apply || layers.size() != before;
            }

            for (layer& l : layers)
            {
                l.previous_time = l.time;
                l.previous_weight = l.weight;

                const double length = duration(l.clip);
                if (l.clip != no_clip && length > 0.0)
                {
                    l.time += delta_seconds * static_cast<double>(l.speed);
                    if (l.mode == playback::once)
                    {
                        l.time = std::clamp(l.time, 0.0, length);
                    }
                    else
                    {
                        // Keep both times in step but bounded: shift whole
                        // loops out once the earlier of the two has passed
                        // one, so hours of looping lose no precision.
                        const double shift = std::floor(std::min(l.time, l.previous_time) / length) * length;
                        l.time -= shift;
                        l.previous_time -= shift;
                    }
                }

                if (l.weight != l.target_weight)
                {
                    if (l.fade_rate <= 0.0f)
                    {
                        l.weight = l.target_weight;
                    }
                    else
                    {
                        const float step = l.fade_rate * static_cast<float>(delta_seconds);
                        l.weight = l.weight < l.target_weight ? std::min(l.weight + step, l.target_weight)
                                                              : std::max(l.weight - step, l.target_weight);
                    }
                }
                needs_apply = needs_apply || interpolating(l);
            }
        }

        // The events the clip layers' playheads crossed over the latest
        // step, each layer with weight (at either end of the step) firing
        // its own.
        void collect_layer_events()
        {
            float total = 0.0f;
            for (const layer& l : layers)
            {
                total += l.weight;
            }
            for (const layer& l : layers)
            {
                const animation_clip* c = clip_at(l.clip);
                if (c == nullptr || (l.weight <= 0.0f && l.previous_weight <= 0.0f))
                {
                    continue;
                }
                const float share = layers.size() == 1 || total <= weight_epsilon ? 1.0f : l.weight / total;
                crossed.clear();
                c->collect_events(l.previous_time, l.time, l.mode == playback::loop, crossed);
                for (const animation::clip_event* event : crossed)
                {
                    fired.push_back(animation::fired_clip_event{event, c, share});
                }
            }
        }

        // Takes the travel clip @p clip has made by @p clip_time off the drift
        // joint in @p out, a local pose: the drift is a model-space move, so
        // it reaches the joint's translation through its parents' matrix.
        void remove_drift(std::size_t clip, float clip_time, std::vector<math::trs>& out) const
        {
            if (drift_joint >= out.size() || clip >= drift.size())
            {
                return;
            }
            const math::vec3 travel = drift[clip] * clip_time;
            if (math::dot(travel, travel) <= 0.0f)
            {
                return;
            }
            const std::vector<animation::skeleton_joint>& joints = skeleton->joints();
            math::mat4 parents{1.0f};
            for (std::size_t p = joints[drift_joint].parent; p < out.size(); p = joints[p].parent)
            {
                parents = math::to_mat4(out[p]) * parents;
            }
            const math::vec4 local = math::inverse(parents) * math::vec4{-travel.x, -travel.y, -travel.z, 0.0f};
            out[drift_joint].translation += math::vec3{local.x, local.y, local.z};
        }

        // Fills `pose` with the blended pose alpha of the way between the
        // previous and the latest fixed step.
        void evaluate(double alpha)
        {
            const std::vector<animation::skeleton_joint>& joints = skeleton->joints();
            pose.resize(joints.size());
            for (std::size_t j = 0; j < joints.size(); ++j)
            {
                pose[j] = joints[j].bind_pose;
            }
            if (layers.empty() || animated_joints.empty())
            {
                return;
            }

            const auto sample_layer = [&](const layer& l, std::vector<math::trs>& out)
            {
                const animation_clip* c = clip_at(l.clip);
                if (c == nullptr)
                {
                    return;
                }
                const double time = l.previous_time + (l.time - l.previous_time) * alpha;
                const auto clip_time = static_cast<float>(wrapped_time(l, time));
                c->sample(clip_time, out);
                remove_drift(l.clip, clip_time, out);
            };

            float total = 0.0f;
            for (const layer& l : layers)
            {
                total += math::lerp(l.previous_weight, l.weight, static_cast<float>(alpha));
            }
            if (layers.size() == 1 || total <= weight_epsilon)
            {
                // One layer is the whole pose, whatever its weight.
                sample_layer(layers.back(), pose);
                return;
            }

            sum_translation.assign(animated_joints.size(), math::vec3{0.0f, 0.0f, 0.0f});
            sum_rotation.assign(animated_joints.size(), math::quat{0.0f, 0.0f, 0.0f, 0.0f});
            sum_scale.assign(animated_joints.size(), math::vec3{0.0f, 0.0f, 0.0f});
            for (const layer& l : layers)
            {
                const float weight = math::lerp(l.previous_weight, l.weight, static_cast<float>(alpha)) / total;
                if (weight <= 0.0f)
                {
                    continue;
                }
                layer_pose = pose;
                sample_layer(l, layer_pose);
                for (std::size_t k = 0; k < animated_joints.size(); ++k)
                {
                    const math::trs& local = layer_pose[animated_joints[k]];
                    sum_translation[k] += local.translation * weight;
                    sum_scale[k] += local.scale * weight;
                    // q and -q are one rotation: add each in the hemisphere
                    // of what has been summed so far, or they cancel.
                    const math::quat rotation =
                        math::dot(sum_rotation[k], local.rotation) < 0.0f ? -local.rotation : local.rotation;
                    sum_rotation[k] = sum_rotation[k] + rotation * weight;
                }
            }
            for (std::size_t k = 0; k < animated_joints.size(); ++k)
            {
                math::trs& local = pose[animated_joints[k]];
                local.translation = sum_translation[k];
                local.scale = sum_scale[k];
                if (math::dot(sum_rotation[k], sum_rotation[k]) > weight_epsilon)
                {
                    local.rotation = math::normalize(sum_rotation[k]);
                }
            }
        }

        // Fills `weights` with the morph-target weights of binding @p b,
        // blended over the layers like the pose, alpha of the way between
        // the previous and the latest fixed step (animation::blend_clip_weights).
        void evaluate_weights(const morph_binding& b, std::size_t count, double alpha)
        {
            weight_samples.clear();
            for (const layer& l : layers)
            {
                const double time = l.previous_time + (l.time - l.previous_time) * alpha;
                weight_samples.push_back(animation::weighted_clip_sample{
                    clip_at(l.clip),
                    static_cast<float>(wrapped_time(l, time)),
                    math::lerp(l.previous_weight, l.weight, static_cast<float>(alpha))});
            }
            animation::blend_clip_weights(weight_samples, b.joint, b.rest, count, weights);
        }

        // The face layer's shapes @p alpha of the way between the last two
        // steps: the expressions' and the lip sync's visemes', held to 1.
        void face_frame_shapes(float alpha, animation::face_shape_weights& out) const
        {
            face.shapes(alpha, out);
            lip.pose(face.asset().get(), alpha, out);
            for (float& weight : out)
            {
                weight = std::clamp(weight, 0.0f, 1.0f);
            }
        }

        // Whether @p joint is one the face turns.
        bool is_face_joint(std::size_t joint) const noexcept
        {
            return joint != no_joint && std::find(face_joints.begin(), face_joints.end(), joint) != face_joints.end();
        }

        // Finds the joints the skeleton's face rig turns.
        void find_face_joints()
        {
            face_joints.fill(no_joint);
            if (!skeleton)
            {
                return;
            }
            const assets::face_map& map = skeleton->face();
            const std::array<const assets::face_joint*, 3> joints{&map.jaw, &map.left_eye, &map.right_eye};
            for (std::size_t k = 0; k < joints.size(); ++k)
            {
                if (!joints[k]->joint.empty())
                {
                    face_joints[k] = skeleton->find_joint(joints[k]->joint);
                }
            }
        }

        // Turns the jaw and the eyes in `pose` by the face's shapes: the jaw
        // open and to the face's left, each eye up and to the face's left.
        void turn_face_joints()
        {
            using assets::face_shape;
            const auto at = [this](face_shape shape) { return face_shapes[static_cast<std::size_t>(shape)]; };
            const assets::face_map& map = skeleton->face();
            const std::array<const assets::face_joint*, 3> joints{&map.jaw, &map.left_eye, &map.right_eye};
            const std::array<float, 3> pitch{at(face_shape::jaw_open),
                                             at(face_shape::eye_look_up_left) - at(face_shape::eye_look_down_left),
                                             at(face_shape::eye_look_up_right) - at(face_shape::eye_look_down_right)};
            const std::array<float, 3> yaw{at(face_shape::jaw_left) - at(face_shape::jaw_right),
                                           at(face_shape::eye_look_out_left) - at(face_shape::eye_look_in_left),
                                           at(face_shape::eye_look_in_right) - at(face_shape::eye_look_out_right)};
            for (std::size_t k = 0; k < joints.size(); ++k)
            {
                const std::size_t joint = face_joints[k];
                if (joint < pose.size() && (pitch[k] != 0.0f || yaw[k] != 0.0f))
                {
                    pose[joint].rotation =
                        pose[joint].rotation * animation::face_joint_turn(*joints[k], pitch[k], yaw[k]);
                }
            }
        }

        // Takes the names of @p mesh's targets into @p binding and resolves
        // the skeleton's face rig against them.
        void take_targets(morph_binding& binding, const mesh_component& mesh) const
        {
            const std::span<const std::string> names = mesh.morph_target_names();
            binding.names.assign(names.begin(), names.end());
            binding.names.resize(mesh.morph_target_count());
            binding.face = skeleton && skeleton->face().present
                               ? assets::resolve_face_targets(skeleton->face(), binding.names)
                               : assets::face_targets{};
        }

        void apply(double alpha)
        {
            if (!skeleton || !needs_apply)
            {
                return;
            }
            // Updated less often than every step, the latest pose is written
            // once and held until the next update.
            if (interval > 1)
            {
                alpha = 1.0;
            }
            const bool graph_playing = graph.is_valid();
            if (graph_playing)
            {
                const float t = static_cast<float>(std::clamp(alpha, 0.0, 1.0));
                pose.resize(graph_pose.size());
                for (std::size_t j = 0; j < graph_pose.size(); ++j)
                {
                    pose[j] = j < graph_previous_pose.size() ? math::lerp(graph_previous_pose[j], graph_pose[j], t)
                                                             : graph_pose[j];
                }
            }
            else
            {
                evaluate(std::clamp(alpha, 0.0, 1.0));
            }

            const bool overridden = !override_joints.empty() && pose.size() == skeleton->joint_count();
            if (overridden)
            {
                blend_override();
            }

            // The face layer: its shapes' weights at this frame, and its jaw
            // and eyes turned by them over the pose.
            const bool face_on = face.asset() != nullptr || lip.active();
            const bool face_changing = face_on && (face.changing() || lip.active());
            if (face_on)
            {
                face_frame_shapes(static_cast<float>(std::clamp(alpha, 0.0, 1.0)), face_shapes);
                turn_face_joints();
            }

            for (const node_binding& binding : node_bindings)
            {
                node* target = binding.target.get();
                if (target == nullptr || binding.joint >= pose.size())
                {
                    continue;
                }
                const bool is_animated = (binding.joint < animated.size() && animated[binding.joint]) ||
                                         (binding.joint < rig_moved.size() && rig_moved[binding.joint]) ||
                                         (face_on && is_face_joint(binding.joint));
                const bool posed_by_override = overridden && override_slot[binding.joint] != no_joint;
                const bool released =
                    !posed_by_override && binding.joint < override_written.size() && override_written[binding.joint];
                if (!is_animated && !posed_by_override && !released)
                {
                    continue;
                }
                math::trs local = pose[binding.joint];
                local.translation = binding.pre_rotation * local.translation;
                local.rotation = binding.pre_rotation * local.rotation;
                target->transform.set_trs(local);
            }
            if (!overridden)
            {
                std::fill(override_written.begin(), override_written.end(), false);
            }
            else
            {
                for (std::size_t joint : override_joints)
                {
                    override_written[joint] = true;
                }
            }

            if (!skin_bindings.empty())
            {
                if (!overridden)
                {
                    skeleton->model_matrices(pose, model);
                }
                for (const skin_binding& binding : skin_bindings)
                {
                    node* mesh_node = binding.mesh_node.get();
                    if (mesh_node == nullptr)
                    {
                        continue;
                    }
                    mesh_component* mesh = mesh_node->get_component<mesh_component>();
                    if (mesh == nullptr || mesh->is_empty())
                    {
                        continue;
                    }
                    skeleton->skin_matrices(binding.skin, model, binding.mesh_joint, palette);
                    mesh->set_joint_matrices(palette);
                }
            }

            for (morph_binding& binding : morph_bindings)
            {
                node* mesh_node = binding.mesh_node.get();
                mesh_component* mesh = mesh_node != nullptr ? mesh_node->get_component<mesh_component>() : nullptr;
                if (mesh == nullptr || mesh->is_empty() || mesh->morph_target_count() == 0)
                {
                    continue;
                }
                const std::size_t count = mesh->morph_target_count();
                if (binding.names.size() != count)
                {
                    take_targets(binding, *mesh);
                }
                const bool faced =
                    face_on && (face.active() || lip.active() || face_changing) && binding.face.count() > 0;
                bool driven = false;
                if (!graph_playing)
                {
                    driven = binding.joint < weights_animated.size() && weights_animated[binding.joint];
                    if (driven)
                    {
                        evaluate_weights(binding, count, std::clamp(alpha, 0.0, 1.0));
                    }
                }
                else
                {
                    if (binding.rest.size() != count)
                    {
                        // A mesh that had no targets when it was bound: its rest
                        // weights are what it holds now, which the graph's next
                        // step evaluates against.
                        binding.rest.assign(mesh->morph_weights().begin(), mesh->morph_weights().end());
                        binding.rest.resize(count, 0.0f);
                        continue;
                    }
                    driven = binding.graph_driven && binding.graph_weights.size() == binding.rest.size();
                    if (driven)
                    {
                        const float t = static_cast<float>(std::clamp(alpha, 0.0, 1.0));
                        weights.resize(binding.graph_weights.size());
                        for (std::size_t w = 0; w < weights.size(); ++w)
                        {
                            weights[w] = math::lerp(binding.graph_previous_weights[w], binding.graph_weights[w], t);
                        }
                    }
                }
                if (!driven && !faced)
                {
                    continue;
                }
                if (!driven)
                {
                    weights.assign(binding.rest.begin(), binding.rest.end());
                    weights.resize(count, 0.0f);
                }
                if (faced)
                {
                    animation::add_face_shapes(face_shapes, binding.face, weights);
                }
                mesh->set_morph_weights(weights);
            }

            // While a layer is between two different fixed states the next
            // render frame samples at another alpha, so keep applying; a
            // graph is evaluated anew at every step. A held pose is written
            // once; a pose override is laid over it at every step.
            needs_apply =
                overridden || face_changing ||
                (interval <= 1 && (graph_playing || std::any_of(layers.begin(), layers.end(), interpolating)));
        }

        // Lays the pose override over `pose`: each overridden joint's
        // model-space pose blended towards its override, every other joint
        // kept at its local pose under its parent, parents first; `model`
        // receives the result and `pose` the local poses that make it.
        void blend_override()
        {
            const std::vector<animation::skeleton_joint>& joints = skeleton->joints();
            skeleton->model_matrices(pose, model);
            const float weight = std::clamp(override_weight, 0.0f, 1.0f);
            for (const std::size_t joint : skeleton->evaluation_order())
            {
                const std::size_t parent = joints[joint].parent;
                const bool has_parent = parent < joints.size();
                const std::size_t slot = override_slot[joint];
                if (slot == no_joint)
                {
                    model[joint] = has_parent ? model[parent] * math::to_mat4(pose[joint]) : math::to_mat4(pose[joint]);
                    continue;
                }
                const math::trs animated_pose = math::to_trs(model[joint]);
                const math::trs& target = override_poses[slot];
                const float joint_weight = slot < override_joint_weights.size()
                                               ? weight * std::clamp(override_joint_weights[slot], 0.0f, 1.0f)
                                               : weight;
                math::trs blended = animated_pose;
                blended.translation = math::lerp(animated_pose.translation, target.translation, joint_weight);
                blended.rotation = math::nlerp(animated_pose.rotation, target.rotation, joint_weight);
                model[joint] = math::to_mat4(blended);
                pose[joint] = has_parent ? math::to_trs(math::inverse(model[parent]) * model[joint]) : blended;
            }
        }

        // The skeleton's model space in the world for the tree @p joint is in.
        math::dmat4 model_to_world(std::size_t joint) const
        {
            const std::vector<animation::skeleton_joint>& joints = skeleton->joints();
            std::size_t top = joint;
            for (std::size_t depth = 0; top < joints.size() && joints[top].parent != no_joint && depth < joints.size();
                 ++depth)
            {
                top = joints[top].parent;
            }
            for (const node_binding& binding : node_bindings)
            {
                node* bound = binding.joint == top ? binding.target.get() : nullptr;
                if (bound == nullptr)
                {
                    continue;
                }
                const node* parent = bound->parent();
                const math::dmat4 above = parent != nullptr ? parent->world_matrix() : math::dmat4{1.0};
                return above * math::to_mat4(binding.pre_rotation);
            }
            const node* owner_node = owner.get();
            return owner_node != nullptr ? owner_node->world_matrix() : math::dmat4{1.0};
        }

        std::size_t find_state(std::string_view name) const
        {
            for (std::size_t s = 0; s < states.size(); ++s)
            {
                if (states[s].name == name)
                {
                    return s;
                }
            }
            return no_clip;
        }

        void enter(std::size_t state, float fade_seconds)
        {
            const machine_state& target = states[state];
            start(target.clip, fade_seconds, target.mode, target.speed);
            current_state = state;
        }
    };

    animator_component::animator_component() : m_impl{std::make_unique<impl>()} {}

    animator_component::animator_component(std::shared_ptr<const animation::skeleton> skeleton,
                                           std::vector<std::shared_ptr<const animation::animation_clip>> clips)
        : m_impl{std::make_unique<impl>(std::move(skeleton), std::move(clips))}
    {
    }

    animator_component::~animator_component() = default;
    animator_component::animator_component(animator_component&& other) noexcept = default;
    animator_component& animator_component::operator=(animator_component&& other) noexcept = default;

    struct animator_component::playback_state
    {
        std::vector<layer> layers;
        std::vector<machine_state> states;
        std::vector<transition> transitions;
        std::size_t current_state{no_clip};
        animation::graph_instance graph;
        std::optional<bool> update_lod;
        animation::face_state face;
    };

    std::shared_ptr<const animator_component::playback_state> animator_component::playback_snapshot() const
    {
        if (!m_impl)
        {
            return nullptr;
        }
        return std::make_shared<const playback_state>(playback_state{m_impl->layers,
                                                                     m_impl->states,
                                                                     m_impl->transitions,
                                                                     m_impl->current_state,
                                                                     m_impl->graph,
                                                                     m_impl->update_lod,
                                                                     m_impl->face});
    }

    void animator_component::restore_playback(const std::shared_ptr<const playback_state>& state)
    {
        if (!m_impl || state == nullptr)
        {
            return;
        }
        m_impl->states = state->states;
        m_impl->transitions = state->transitions;
        m_impl->current_state = state->current_state;
        // Same layers, so this animator samples the same pose the one the
        // state was taken from does; apply() re-runs once a skin or node is
        // bound to it.
        m_impl->layers = state->layers;
        m_impl->graph = state->graph;
        m_impl->update_lod = state->update_lod;
        m_impl->face = state->face;
        m_impl->find_face_joints();
        m_impl->ik_goals.assign(m_impl->graph.ik_count(), impl::ik_goal{});
        if (m_impl->graph.is_valid())
        {
            m_impl->settle_graph();
        }
        m_impl->needs_apply = true;
    }

    void animator_component::bind_node(std::size_t joint, node& target, const core::math::quat& pre_rotation)
    {
        m_impl->node_bindings.push_back(node_binding{joint, target.handle(), pre_rotation});
        m_impl->needs_apply = true;
    }

    void animator_component::bind_skin(std::size_t skin, std::size_t mesh_joint, node& mesh_node)
    {
        m_impl->skin_bindings.push_back(skin_binding{skin, mesh_joint, mesh_node.handle()});
        m_impl->needs_apply = true;
    }

    void animator_component::bind_morph(std::size_t joint, node& mesh_node)
    {
        morph_binding binding{joint, mesh_node.handle(), {}};
        if (const mesh_component* mesh = mesh_node.get_component<mesh_component>(); mesh != nullptr)
        {
            binding.rest.assign(mesh->morph_weights().begin(), mesh->morph_weights().end());
            m_impl->take_targets(binding, *mesh);
        }
        m_impl->morph_bindings.push_back(std::move(binding));
        m_impl->needs_apply = true;
    }

    void animator_component::set_face(std::shared_ptr<const assets::face_asset> face)
    {
        m_impl->face.set_asset(std::move(face));
        m_impl->find_face_joints();
        m_impl->needs_apply = true;
    }

    const std::shared_ptr<const assets::face_asset>& animator_component::face() const noexcept
    {
        return m_impl->face.asset();
    }

    bool animator_component::set_expression(std::string_view name, float weight, float seconds)
    {
        if (!m_impl->face.set_expression(name, weight, seconds))
        {
            return false;
        }
        m_impl->needs_apply = true;
        return true;
    }

    float animator_component::expression(std::string_view name) const noexcept
    {
        return m_impl->face.expression(name);
    }

    void animator_component::play_line(std::shared_ptr<const assets::viseme_track> track)
    {
        m_impl->lip.play(std::move(track));
        m_impl->needs_apply = true;
    }

    void animator_component::play_line_estimated(std::shared_ptr<const void> owner,
                                                 std::span<const float> samples,
                                                 std::uint32_t channels,
                                                 std::uint32_t sample_rate)
    {
        m_impl->lip.play_estimated(std::move(owner), samples, channels, sample_rate);
        m_impl->needs_apply = true;
    }

    void animator_component::set_line_time(float seconds) noexcept
    {
        m_impl->lip.set_time(seconds);
    }

    void animator_component::stop_line()
    {
        m_impl->lip.stop();
    }

    bool animator_component::speaking() const noexcept
    {
        return m_impl->lip.playing();
    }

    float animator_component::viseme_weight(assets::viseme v) const noexcept
    {
        return m_impl->lip.weight(v);
    }

    float animator_component::face_shape(assets::face_shape shape) const
    {
        animation::face_shape_weights shapes{};
        m_impl->face_frame_shapes(1.0f, shapes);
        return shapes[static_cast<std::size_t>(shape)];
    }

    bool animator_component::set_graph(std::shared_ptr<const animation::animation_graph> graph)
    {
        if (graph == nullptr)
        {
            m_impl->graph = animation::graph_instance{};
            m_impl->ik_goals.clear();
            m_impl->graph_pose.clear();
            m_impl->graph_previous_pose.clear();
            m_impl->needs_apply = true;
            return true;
        }
        if (!m_impl->skeleton || !graph->validate())
        {
            return false;
        }
        m_impl->graph = animation::graph_instance{std::move(graph), m_impl->skeleton, m_impl->clips};
        m_impl->motion_databases.clear();
        m_impl->spring_started = false;
        m_impl->ik_goals.assign(m_impl->graph.ik_count(), impl::ik_goal{});
        m_impl->pelvis_drop = 0.0f;
        if (!m_impl->graph.is_valid())
        {
            return false;
        }
        m_impl->settle_graph();
        return true;
    }

    animation::graph_instance* animator_component::graph() noexcept
    {
        return m_impl && m_impl->graph.is_valid() ? &m_impl->graph : nullptr;
    }

    const animation::graph_instance* animator_component::graph() const noexcept
    {
        return m_impl && m_impl->graph.is_valid() ? &m_impl->graph : nullptr;
    }

    void animator_component::set_root_motion_target(node& target, root_motion_mode mode)
    {
        m_impl->root_target = target.handle();
        m_impl->root_mode = mode;
    }

    namespace
    {
        math::vec3 transform_point(const math::mat4& m, const math::vec3& p)
        {
            const math::vec4 out = m * math::vec4{p.x, p.y, p.z, 1.0f};
            return math::vec3{out.x, out.y, out.z};
        }

        math::vec3 transform_direction(const math::mat4& m, const math::vec3& d)
        {
            const math::vec4 out = m * math::vec4{d.x, d.y, d.z, 0.0f};
            return math::vec3{out.x, out.y, out.z};
        }

        // How far above the planted foot a foot must have stood for its
        // coming down to be a landing: below it, the foot is planted too, and
        // its ground eases in with time alone.
        constexpr float k_landing_lift = 0.005f;

        // The ground under a foot whose tip stands at @p tip (world space):
        // a ray down under the tip, and under the heel and the toe, along
        // @p pointing (unit, along the ground; zero for neither), when the
        // setting reaches them. Each hit's plane is taken where it lies
        // under the tip, and the highest is the ground, its point the one
        // under the tip; a plane too steep to stand on (a riser met at its
        // edge) stands for its hit's own height.
        std::optional<ground_hit> ground_under_foot(const ground_query& query,
                                                    const animation::ik_ground& ground,
                                                    const math::vec3& tip,
                                                    const math::vec3& up,
                                                    const math::vec3& pointing)
        {
            // Under the tip, then under the heel and the toe where they reach.
            std::array<float, 3> offsets{0.0f, 0.0f, 0.0f};
            std::size_t rays = 1;
            if (math::dot(pointing, pointing) > 0.0f)
            {
                for (const float offset : {-ground.heel, ground.toe})
                {
                    if (offset != 0.0f)
                    {
                        offsets[rays++] = offset;
                    }
                }
            }
            const float reach = ground.ray_up + ground.ray_down;
            std::optional<ground_hit> best;
            float best_height = 0.0f;
            for (std::size_t k = 0; k < rays; ++k)
            {
                const math::vec3 under = tip + pointing * offsets[k];
                const std::optional<ground_hit> hit = query(under + up * ground.ray_up, -up, reach, ground.layer_mask);
                if (!hit)
                {
                    continue;
                }
                const math::vec3 normal = math::normalize(hit->normal);
                const float facing = math::dot(normal, up);
                const float height = facing > 0.5f ? math::dot(tip, up) + math::dot(hit->point - tip, normal) / facing
                                                   : math::dot(hit->point, up);
                if (!best.has_value() || height > best_height)
                {
                    best_height = height;
                    best = ground_hit{tip + up * (height - math::dot(tip, up)), normal, hit->node};
                }
            }
            return best;
        }
    } // namespace

    bool animator_component::set_ik_target(std::string_view name, const core::math::vec3& position, float weight)
    {
        const std::size_t ik = m_impl->graph.find_ik(name);
        if (ik == animation::no_graph_index || ik >= m_impl->ik_goals.size())
        {
            return false;
        }
        impl::ik_goal& goal = m_impl->ik_goals[ik];
        goal.source = impl::ik_goal::kind::position;
        goal.position = position;
        goal.target = node_handle{};
        goal.weight = std::clamp(weight, 0.0f, 1.0f);
        return true;
    }

    bool animator_component::set_ik_target(std::string_view name, node& target, float weight)
    {
        const std::size_t ik = m_impl->graph.find_ik(name);
        if (ik == animation::no_graph_index || ik >= m_impl->ik_goals.size())
        {
            return false;
        }
        impl::ik_goal& goal = m_impl->ik_goals[ik];
        goal.source = impl::ik_goal::kind::node;
        goal.target = target.handle();
        goal.weight = std::clamp(weight, 0.0f, 1.0f);
        return true;
    }

    bool animator_component::clear_ik_target(std::string_view name)
    {
        const std::size_t ik = m_impl->graph.find_ik(name);
        if (ik == animation::no_graph_index || ik >= m_impl->ik_goals.size())
        {
            return false;
        }
        m_impl->ik_goals[ik].source = impl::ik_goal::kind::none;
        m_impl->ik_goals[ik].target = node_handle{};
        m_impl->ik_goals[ik].rotation.reset();
        return true;
    }

    bool animator_component::set_ik_rotation(std::string_view name, const core::math::quat* rotation)
    {
        const std::size_t ik = m_impl->graph.find_ik(name);
        if (ik == animation::no_graph_index || ik >= m_impl->ik_goals.size())
        {
            return false;
        }
        m_impl->ik_goals[ik].rotation.reset();
        if (rotation != nullptr)
        {
            m_impl->ik_goals[ik].rotation = math::normalize(*rotation);
        }
        return true;
    }

    bool animator_component::set_rig(std::shared_ptr<const animation::rig_graph> rig)
    {
        if (!m_impl || !m_impl->skeleton)
        {
            return false;
        }
        impl& state = *m_impl;
        state.rig_points.clear();
        if (rig == nullptr)
        {
            state.rig = animation::rig_instance{};
            state.rig_moved.clear();
        }
        else
        {
            state.rig = animation::rig_instance{std::move(rig), state.skeleton};
            state.rig_moved = state.rig.moved_joints();
        }
        if (state.graph.is_valid())
        {
            state.settle_graph();
        }
        return true;
    }

    animation::rig_instance* animator_component::rig() noexcept
    {
        return m_impl && m_impl->rig.is_valid() ? &m_impl->rig : nullptr;
    }

    bool animator_component::set_rig_input(std::string_view name, float value)
    {
        return m_impl && m_impl->rig.is_valid() && m_impl->rig.set_input(name, value);
    }

    bool animator_component::set_rig_input(std::string_view name, const math::dvec3& value)
    {
        if (!m_impl || !m_impl->rig.is_valid())
        {
            return false;
        }
        impl& state = *m_impl;
        const std::size_t input = state.rig.find_input(name);
        if (input == animation::rig_graph::npos)
        {
            return false;
        }
        const animation::rig_input_type type = state.rig.graph()->inputs[input].type;
        if (type == animation::rig_input_type::scalar)
        {
            return false;
        }
        if (type == animation::rig_input_type::vector)
        {
            return state.rig.set_input(name, math::vec3{value});
        }
        for (auto& [point, at] : state.rig_points)
        {
            if (point == name)
            {
                at = value;
                return true;
            }
        }
        state.rig_points.emplace_back(std::string{name}, value);
        return true;
    }

    void animator_component::prepare_rig()
    {
        if (!m_impl || !m_impl->rig.is_valid() || !m_impl->skeleton)
        {
            return;
        }
        impl& state = *m_impl;
        const math::dmat4 to_world = state.model_to_world(0);
        if (state.rig.has_springs())
        {
            state.rig.set_model_to_world(to_world);
        }
        if (state.rig_points.empty())
        {
            return;
        }
        const math::dmat4 to_model = math::inverse(to_world);
        for (const auto& [name, at] : state.rig_points)
        {
            state.rig.set_input(name, math::vec3{math::transform_point(to_model, at)});
        }
    }

    void animator_component::set_desired_velocity(const math::vec3& velocity, const std::optional<math::vec3>& facing)
    {
        m_impl->desired_velocity = velocity;
        m_impl->desired_facing = facing;
    }

    void animator_component::clear_desired_velocity()
    {
        m_impl->desired_velocity.reset();
        m_impl->desired_facing.reset();
    }

    std::optional<math::vec3> animator_component::desired_velocity() const noexcept
    {
        return m_impl ? m_impl->desired_velocity : std::nullopt;
    }

    void animator_component::set_trajectory(std::span<const trajectory_point> points)
    {
        m_impl->trajectory.assign(points.begin(), points.end());
        std::stable_sort(m_impl->trajectory.begin(),
                         m_impl->trajectory.end(),
                         [](const trajectory_point& a, const trajectory_point& b) { return a.time < b.time; });
    }

    animation::trajectory_spring& animator_component::trajectory_spring() noexcept
    {
        return m_impl->spring;
    }

    void animator_component::prepare_motion_matching(const engine_services* services,
                                                     double delta_seconds,
                                                     const std::optional<math::vec3>& fallback_velocity)
    {
        if (!m_impl || !m_impl->graph.is_valid() || !m_impl->skeleton)
        {
            return;
        }
        impl& state = *m_impl;
        animation::graph_instance& graph = state.graph;
        const std::span<const std::size_t> motions = graph.motion_matching_motions();
        if (motions.empty())
        {
            return;
        }

        // The databases: loaded once, handed over once built.
        const animation::animation_graph& source = *graph.graph();
        state.motion_databases.resize(source.motions.size());
        const assets::motion_database* table = nullptr;
        for (const std::size_t motion : motions)
        {
            if (graph.motion_database(motion) == nullptr)
            {
                auto& asset = state.motion_databases[motion];
                if (asset == nullptr)
                {
                    asset = animation::load_motion_database(source.motions[motion].database,
                                                            services != nullptr ? services->asset_database : nullptr,
                                                            services != nullptr ? services->jobs : nullptr);
                }
                if (asset->done() && asset->database() != nullptr)
                {
                    graph.set_motion_database(motion, asset->database());
                }
            }
            if (table == nullptr)
            {
                table = graph.motion_database(motion);
            }
        }
        if (table == nullptr)
        {
            return;
        }
        const std::size_t root = state.skeleton->find_joint(table->root);
        const std::optional<math::vec3> velocity = state.desired_velocity ? state.desired_velocity : fallback_velocity;
        if (root == no_joint || (state.trajectory.empty() && !velocity.has_value()))
        {
            graph.set_motion_trajectory({});
            return;
        }

        // The character's frame: the database's root on the ground, facing
        // the way it faces across it, in the world.
        std::vector<math::trs> pose =
            state.graph_pose.size() == state.skeleton->joint_count() ? state.graph_pose : state.skeleton->bind_pose();
        std::vector<math::mat4> model;
        state.skeleton->model_matrices(pose, model);
        const math::trs root_model = math::to_trs(model[root]);
        const math::vec3 up = math::normalize(table->up);
        math::vec3 facing = root_model.rotation * table->forward;
        facing = facing - up * math::dot(facing, up);
        if (math::length(facing) < 1e-5f)
        {
            facing = table->forward;
        }
        const math::vec3 ground = root_model.translation - up * math::dot(root_model.translation, up);
        const math::dmat4 to_world = state.model_to_world(root);
        const math::dvec3 origin = math::transform_point(to_world, ground);
        const auto direction = [&to_world](const math::vec3& v)
        {
            const math::dvec3 moved =
                math::transform_point(to_world, v) - math::transform_point(to_world, math::vec3{});
            return math::normalize(math::vec3{moved});
        };
        const math::vec3 world_up = direction(up);
        const math::vec3 world_facing = direction(math::normalize(facing));

        // A fixed frame over the world's ground, which the spring runs in.
        math::vec3 reference{1.0f, 0.0f, 0.0f};
        if (std::abs(math::dot(reference, world_up)) > 0.9f)
        {
            reference = math::vec3{0.0f, 1.0f, 0.0f};
        }
        const math::vec3 ahead = math::normalize(reference - world_up * math::dot(reference, world_up));
        const math::vec3 across = math::cross(world_up, ahead);
        const auto flat = [&ahead, &across](const math::vec3& v)
        { return math::vec2{math::dot(v, across), math::dot(v, ahead)}; };
        const auto yaw_of = [](const math::vec2& v) { return std::atan2(v.x, v.y); };
        const float yaw = yaw_of(flat(world_facing));
        const float cos_yaw = std::cos(yaw);
        const float sin_yaw = std::sin(yaw);
        // From the world's ground frame to the character's: across and forward of its facing.
        const auto to_character = [cos_yaw, sin_yaw](const math::vec2& v)
        { return math::vec2{v.x * cos_yaw - v.y * sin_yaw, v.x * sin_yaw + v.y * cos_yaw}; };
        const auto facing_at = [yaw](float angle) { return math::vec2{std::sin(angle - yaw), std::cos(angle - yaw)}; };

        state.motion_points.clear();
        if (!state.trajectory.empty())
        {
            for (const trajectory_point& point : state.trajectory)
            {
                const math::vec3 offset{point.position - origin};
                state.motion_points.push_back(animation::motion_trajectory_point{
                    point.time, to_character(flat(offset)), facing_at(yaw_of(flat(point.facing)))});
            }
            graph.set_motion_trajectory(state.motion_points);
            return;
        }

        const math::vec2 goal_velocity = flat(*velocity);
        if (state.desired_velocity && state.desired_facing.has_value())
        {
            state.goal_yaw = yaw_of(flat(*state.desired_facing));
        }
        else if (math::length(goal_velocity) > 0.1f)
        {
            state.goal_yaw = yaw_of(goal_velocity);
        }
        else if (!state.spring_started)
        {
            state.goal_yaw = yaw;
        }
        if (!state.spring_started)
        {
            state.spring.reset(math::vec2{0.0f, 0.0f}, yaw);
            state.spring_started = true;
        }
        state.spring.update(goal_velocity, state.goal_yaw, static_cast<float>(delta_seconds));
        std::vector<float> times;
        for (const assets::motion_feature& feature : table->features)
        {
            if ((feature.kind == assets::motion_feature_kind::trajectory_position ||
                 feature.kind == assets::motion_feature_kind::trajectory_facing) &&
                std::find(times.begin(), times.end(), feature.time) == times.end())
            {
                times.push_back(feature.time);
            }
        }
        std::sort(times.begin(), times.end());
        for (const float time : times)
        {
            math::vec2 offset;
            float predicted = 0.0f;
            state.spring.predict(goal_velocity, state.goal_yaw, time, offset, predicted);
            state.motion_points.push_back(
                animation::motion_trajectory_point{time, to_character(offset), facing_at(predicted)});
        }
        graph.set_motion_trajectory(state.motion_points);
    }

    void animator_component::prepare_ik(const ground_query& query, double delta_seconds)
    {
        if (!m_impl || !m_impl->graph.is_valid() || !m_impl->skeleton)
        {
            return;
        }
        impl& state = *m_impl;
        animation::graph_instance& graph = state.graph;
        const animation::animation_graph& source = *graph.graph();
        state.ik_goals.resize(graph.ik_count());

        // The skeleton's model space in the world: the parent of the node
        // its top joint is bound to, turned by that binding's pre-rotation.
        const auto model_to_world = [&state](std::size_t joint) -> math::mat4 { return state.model_to_world(joint); };

        const animation::foot_placement_settings& feet = source.foot_placement;
        const float ease = delta_seconds > 0.0
                               ? 1.0f - std::exp(-std::max(feet.speed, 0.0f) * static_cast<float>(delta_seconds))
                               : 0.0f;
        // The feet's height at rest: the lowest a foot on the ground stands
        // as animated (the planted one's), in the skeleton's model space.
        const math::vec3 model_up = math::normalize(feet.up);
        std::optional<float> rest;
        for (std::size_t i = 0; i < state.ik_goals.size(); ++i)
        {
            const math::trs* placed = graph.ik_source(i);
            if (source.ik[i].ground.enabled && state.ik_goals[i].source == impl::ik_goal::kind::none &&
                placed != nullptr)
            {
                const float height = math::dot(placed->translation, model_up);
                rest = rest ? std::min(*rest, height) : height;
            }
        }

        float lowest = 0.0f;
        bool grounded = false;
        for (std::size_t i = 0; i < state.ik_goals.size(); ++i)
        {
            impl::ik_goal& goal = state.ik_goals[i];
            const animation::ik_setting& setting = source.ik[i];
            const std::size_t joint = graph.ik_joint(i);
            if (joint == no_joint)
            {
                continue;
            }
            const math::mat4 to_world = model_to_world(joint);
            const math::mat4 to_model = math::inverse(to_world);

            if (goal.source != impl::ik_goal::kind::none)
            {
                goal.floor.reset();
                goal.lift.reset();
                const node* target = goal.target.get();
                if (goal.source == impl::ik_goal::kind::node && target == nullptr)
                {
                    graph.set_ik_target(i, math::vec3{0.0f, 0.0f, 0.0f}, 0.0f);
                    continue;
                }
                const math::vec3 world =
                    goal.source == impl::ik_goal::kind::node
                        ? math::vec3{transform_point(target->world_matrix(), math::vec3{0.0f, 0.0f, 0.0f})}
                        : goal.position;
                graph.set_ik_target(i, transform_point(to_model, world), goal.weight);
                graph.set_ik_normal(i, nullptr);
                if (goal.rotation)
                {
                    const math::quat model = math::normalize(math::to_trs(to_model).rotation * *goal.rotation);
                    graph.set_ik_rotation(i, &model);
                }
                else
                {
                    graph.set_ik_rotation(i, nullptr);
                }
                continue;
            }

            const math::trs* placed = graph.ik_source(i);
            if (!setting.ground.enabled || !query || placed == nullptr)
            {
                goal.floor.reset();
                goal.lift.reset();
                graph.set_ik_target(i, math::vec3{0.0f, 0.0f, 0.0f}, 0.0f);
                continue;
            }
            // How far the ground under the foot lies above or below the
            // character's floor (its model space's origin), eased.
            const math::vec3 foot = transform_point(to_world, placed->translation);
            const math::vec3 floor = transform_point(to_world, math::vec3{0.0f, 0.0f, 0.0f});
            const math::vec3 up = math::normalize(transform_direction(to_world, feet.up));
            const math::vec3 origin = foot + up * setting.ground.ray_up;
            const float reach = setting.ground.ray_up + setting.ground.ray_down;
            if (state.bind_model.size() != state.skeleton->joint_count())
            {
                animation::model_pose(*state.skeleton, state.skeleton->bind_pose(), state.bind_model);
            }
            // The way the foot points along the ground: its forward in the
            // bind pose, turned as the foot turned from there.
            math::vec3 pointing{0.0f, 0.0f, 0.0f};
            if (setting.ground.heel > 0.0f || setting.ground.toe > 0.0f)
            {
                const math::quat turned = placed->rotation * math::inverse(state.bind_model[joint].rotation);
                math::vec3 along = transform_direction(to_world, turned * setting.ground.forward);
                along = along - math::dot(along, up) * up;
                if (math::length(along) > 1e-4f)
                {
                    pointing = math::normalize(along);
                }
            }
            const std::optional<ground_hit> hit = ground_under_foot(query, setting.ground, foot, up, pointing);
            const float wanted = hit ? math::dot(hit->point - floor, up) : 0.0f;

            // Over the ground the offset eases in world space. The latest
            // step's ground predicts the ground under the foot: the plane the
            // ray met then, moved with its node since (a lift), where this
            // step's ray crosses it. As far as the floor rose past that
            // prediction (a character climbing stairs or a slope) comes off
            // the offset at once, so a planted foot stays on the ground and
            // only a step in the ground under the foot eases in. Off the
            // ground, or when the floor moved further than the ray reaches
            // (a teleport), the offset eases relative to the floor.
            if (hit && goal.floor)
            {
                const node* under = goal.ground.get();
                const math::vec3 point = under != nullptr
                                             ? math::vec3{transform_point(under->world_matrix(), goal.ground_local)}
                                             : goal.ground_point;
                // A plane nearly along the ray (a riser met at its edge)
                // predicts its point's height.
                const float facing = math::dot(goal.ground_normal, up);
                const float expected =
                    facing > 0.1f ? math::dot(origin, up) - math::dot(origin - point, goal.ground_normal) / facing
                                  : math::dot(point, up);
                const float climbed =
                    math::dot(floor - *goal.floor, up) - (expected - math::dot(goal.ground_point, up));
                if (std::abs(climbed) <= reach)
                {
                    goal.ground_offset -= climbed;
                }
            }
            // A foot coming down closes as much of the rest of the way as it
            // comes down towards the planted foot's height this step, so it
            // lands on the ground it meets, however late it swung over a
            // step's edge.
            const float lift = math::dot(placed->translation, model_up) - rest.value_or(0.0f);
            float closing = ease;
            if (hit && goal.lift && *goal.lift > k_landing_lift && lift < *goal.lift)
            {
                closing = std::max(closing, 1.0f - std::max(lift, 0.0f) / *goal.lift);
            }
            goal.lift = lift;
            goal.ground_offset += (wanted - goal.ground_offset) * closing;
            if (hit)
            {
                const node* on = hit->node;
                goal.floor = floor;
                goal.ground = on != nullptr ? on->handle() : node_handle{};
                goal.ground_point = hit->point;
                goal.ground_local = on != nullptr
                                        ? math::vec3{transform_point(math::inverse(on->world_matrix()), hit->point)}
                                        : hit->point;
                goal.ground_normal = math::normalize(hit->normal);
            }
            else
            {
                goal.floor.reset();
            }

            graph.set_ik_target(i, transform_point(to_model, foot + up * goal.ground_offset), 1.0f);
            if (hit)
            {
                const math::vec3 normal = math::normalize(transform_direction(to_model, hit->normal));
                graph.set_ik_normal(i, &normal);
            }
            else
            {
                graph.set_ik_normal(i, nullptr);
            }
            lowest = std::min(lowest, goal.ground_offset);
            grounded = true;
        }

        // The pelvis goes down as far as the lowest foot's ground, so that
        // leg reaches it.
        state.pelvis_drop = grounded ? std::max(lowest, -std::max(feet.max_drop, 0.0f)) : 0.0f;
        graph.set_pelvis_offset(feet.up * state.pelvis_drop);
    }

    void animator_component::clear_root_motion_target()
    {
        m_impl->root_target = node_handle{};
        m_impl->root_mode = root_motion_mode::none;
    }

    root_motion_mode animator_component::root_motion_target_mode() const noexcept
    {
        return m_impl && m_impl->root_target.get() != nullptr ? m_impl->root_mode : root_motion_mode::none;
    }

    core::math::trs animator_component::root_motion() const
    {
        return m_impl ? m_impl->applied_root_motion : core::math::trs{};
    }

    void animator_component::apply_root_motion(double delta_seconds)
    {
        if (!m_impl)
        {
            return;
        }
        impl& state = *m_impl;
        state.applied_root_motion = math::trs{};
        const std::size_t joint = state.graph.root_motion_joint();
        if (!state.graph.is_valid() || !state.skeleton || joint == no_joint)
        {
            return;
        }

        // From the root joint's parent space to the target's local frame:
        // the joint's ancestors' bind rotations, then the pre-rotation the
        // skeleton's root is bound to its node with.
        const std::vector<animation::skeleton_joint>& joints = state.skeleton->joints();
        math::quat into_target{};
        std::size_t ancestor = joints[joint].parent;
        std::size_t top = joint;
        for (std::size_t depth = 0; ancestor != no_joint && depth < joints.size(); ++depth)
        {
            into_target = joints[ancestor].bind_pose.rotation * into_target;
            top = ancestor;
            ancestor = joints[ancestor].parent;
        }
        for (const node_binding& binding : state.node_bindings)
        {
            if (binding.joint == top)
            {
                into_target = binding.pre_rotation * into_target;
                break;
            }
        }
        const math::trs& measured = state.graph.root_motion();
        math::trs local;
        local.translation = into_target * measured.translation;
        local.rotation = math::normalize(into_target * measured.rotation * math::inverse(into_target));
        state.applied_root_motion = local;

        node* target = state.root_target.get();
        if (target == nullptr || state.root_mode == root_motion_mode::none)
        {
            return;
        }
        math::trs pose = target->transform.get_trs();
        if (state.root_mode == root_motion_mode::transform)
        {
            pose.translation += pose.rotation * (pose.scale * local.translation);
            pose.rotation = math::normalize(pose.rotation * local.rotation);
            target->transform.set_trs(pose);
            return;
        }
#if ALPHA_WITH_PHYSICS
        // The controller owns the position: walk it at the speed the root
        // moved, in world space, and turn the node.
        if (auto* controller = target->get_component<character_controller_component>();
            controller != nullptr && delta_seconds > 0.0)
        {
            const math::vec4 world = target->world_matrix() *
                                     math::vec4{local.translation.x, local.translation.y, local.translation.z, 0.0f};
            const float inverse_step = static_cast<float>(1.0 / delta_seconds);
            controller->move(math::vec3{world.x, world.y, world.z} * inverse_step);
        }
#else
        (void)delta_seconds;
#endif
        pose.rotation = math::normalize(pose.rotation * local.rotation);
        target->transform.set_trs(pose);
    }

    std::span<const animation::graph_transition_event> animator_component::graph_transitions() const noexcept
    {
        if (!m_impl || !m_impl->graph.is_valid())
        {
            return {};
        }
        return m_impl->graph.transitions_taken();
    }

    const std::shared_ptr<const animation::skeleton>& animator_component::skeleton() const noexcept
    {
        return m_impl->skeleton;
    }

    const std::vector<std::shared_ptr<const animation::animation_clip>>& animator_component::clips() const noexcept
    {
        return m_impl->clips;
    }

    std::size_t animator_component::find_clip(std::string_view name) const noexcept
    {
        for (std::size_t c = 0; c < m_impl->clips.size(); ++c)
        {
            if (m_impl->clips[c] && m_impl->clips[c]->name() == name)
            {
                return c;
            }
        }
        return no_clip;
    }

    void animator_component::add_clips(std::vector<std::shared_ptr<const animation::animation_clip>> clips)
    {
        for (std::shared_ptr<const animation::animation_clip>& clip : clips)
        {
            if (clip)
            {
                m_impl->note_animated(clip.get());
                m_impl->clips.push_back(std::move(clip));
            }
        }
        m_impl->needs_apply = true;
    }

    bool animator_component::retarget_clips(const std::shared_ptr<const animation::skeleton>& source,
                                            std::span<const std::shared_ptr<const animation::animation_clip>> clips,
                                            std::string& error,
                                            const animation::retarget_settings& settings)
    {
        if (!m_impl->skeleton)
        {
            error = "the animator has no skeleton";
            return false;
        }
        const std::optional<animation::retargeter> retargeter =
            animation::retargeter::create(source, m_impl->skeleton, settings, error);
        if (!retargeter.has_value())
        {
            return false;
        }
        std::vector<std::shared_ptr<const animation::animation_clip>> retargeted;
        retargeted.reserve(clips.size());
        for (const std::shared_ptr<const animation::animation_clip>& clip : clips)
        {
            if (clip)
            {
                retargeted.push_back(retargeter->retarget(*clip));
            }
        }
        add_clips(std::move(retargeted));
        return true;
    }

    bool animator_component::play(std::size_t clip, float fade_seconds, playback mode, float speed)
    {
        if (m_impl->clip_at(clip) == nullptr)
        {
            return false;
        }
        m_impl->start(clip, fade_seconds, mode, speed);
        return true;
    }

    bool animator_component::play(std::string_view clip, float fade_seconds, playback mode, float speed)
    {
        return play(find_clip(clip), fade_seconds, mode, speed);
    }

    void animator_component::stop(float fade_seconds)
    {
        m_impl->start(no_clip, fade_seconds, playback::loop, 1.0f);
        m_impl->current_state = no_clip;
    }

    void animator_component::set_speed(float speed)
    {
        if (!m_impl->layers.empty())
        {
            m_impl->layers.back().speed = speed;
        }
    }

    std::size_t animator_component::current_clip() const noexcept
    {
        return m_impl->layers.empty() ? no_clip : m_impl->layers.back().clip;
    }

    float animator_component::current_time() const noexcept
    {
        if (m_impl->layers.empty())
        {
            return 0.0f;
        }
        const layer& current = m_impl->layers.back();
        return static_cast<float>(m_impl->wrapped_time(current, current.time));
    }

    bool animator_component::seek(float seconds)
    {
        if (m_impl->layers.empty() || m_impl->layers.back().clip == no_clip)
        {
            return false;
        }
        layer& current = m_impl->layers.back();
        current.time = seconds;
        current.previous_time = seconds;
        m_impl->needs_apply = true;
        return true;
    }

    void animator_component::set_root_drift(std::size_t joint, std::vector<math::vec3> drift_per_second)
    {
        m_impl->drift_joint = m_impl->skeleton && joint < m_impl->skeleton->joint_count() ? joint : animation::no_joint;
        m_impl->drift = std::move(drift_per_second);
        m_impl->needs_apply = true;
    }

    bool animator_component::is_playing() const noexcept
    {
        return !m_impl->layers.empty() && m_impl->layers.back().clip != no_clip &&
               !m_impl->finished(m_impl->layers.back());
    }

    bool animator_component::add_state(std::string name, std::size_t clip, playback mode, float speed)
    {
        if (m_impl->clip_at(clip) == nullptr || m_impl->find_state(name) != no_clip)
        {
            return false;
        }
        m_impl->states.push_back(machine_state{std::move(name), clip, mode, speed});
        return true;
    }

    bool animator_component::add_transition(std::string_view from,
                                            std::string trigger_name,
                                            std::string_view to,
                                            float fade_seconds)
    {
        const std::size_t from_state = from.empty() ? no_clip : m_impl->find_state(from);
        const std::size_t to_state = m_impl->find_state(to);
        if ((!from.empty() && from_state == no_clip) || to_state == no_clip)
        {
            return false;
        }
        m_impl->transitions.push_back(transition{from_state, std::move(trigger_name), to_state, fade_seconds});
        return true;
    }

    bool animator_component::set_state(std::string_view name, float fade_seconds)
    {
        const std::size_t state = m_impl->find_state(name);
        if (state == no_clip)
        {
            return false;
        }
        m_impl->enter(state, fade_seconds);
        return true;
    }

    bool animator_component::trigger(std::string_view name)
    {
        // A transition out of the current state takes precedence over an
        // any-state one with the same trigger.
        const transition* chosen = nullptr;
        for (const transition& candidate : m_impl->transitions)
        {
            if (candidate.trigger != name)
            {
                continue;
            }
            if (candidate.from == m_impl->current_state && candidate.from != no_clip)
            {
                chosen = &candidate;
                break;
            }
            if (candidate.from == no_clip && chosen == nullptr)
            {
                chosen = &candidate;
            }
        }
        if (chosen == nullptr)
        {
            return false;
        }
        m_impl->enter(chosen->to, chosen->fade_seconds);
        return true;
    }

    const std::string& animator_component::current_state() const noexcept
    {
        static const std::string none;
        return m_impl->current_state < m_impl->states.size() ? m_impl->states[m_impl->current_state].name : none;
    }

    void animator_component::advance(double delta_seconds)
    {
        if (m_impl)
        {
            impl& state = *m_impl;
            ++state.updates;
            state.fired.clear();
            state.advance(std::max(delta_seconds, 0.0));
            if (state.face.asset() != nullptr)
            {
                state.face.advance(static_cast<float>(std::max(delta_seconds, 0.0)));
                state.needs_apply = state.needs_apply || state.face.changing();
            }
            if (state.lip.active())
            {
                state.lip.advance(static_cast<float>(std::max(delta_seconds, 0.0)));
                state.needs_apply = true;
            }
            if (state.graph.is_valid())
            {
                state.advance_graph(std::max(delta_seconds, 0.0));
                const std::span<const animation::fired_clip_event> crossed = state.graph.events();
                state.fired.assign(crossed.begin(), crossed.end());
            }
            else
            {
                state.collect_layer_events();
            }
        }
    }

    std::span<const animation::fired_clip_event> animator_component::events() const noexcept
    {
        if (!m_impl)
        {
            return {};
        }
        return m_impl->fired;
    }

    void animator_component::apply(double alpha)
    {
        if (m_impl)
        {
            m_impl->apply(alpha);
        }
    }

    void animator_component::set_pose_override(std::span<const std::size_t> joints,
                                               std::span<const core::math::trs> poses,
                                               float weight,
                                               std::span<const float> joint_weights)
    {
        if (!m_impl || !m_impl->skeleton)
        {
            return;
        }
        impl& state = *m_impl;
        const std::size_t count = state.skeleton->joint_count();
        state.override_slot.assign(count, no_joint);
        state.override_written.resize(count, false);
        state.override_joints.clear();
        state.override_poses.clear();
        state.override_joint_weights.clear();
        for (std::size_t i = 0; i < joints.size() && i < poses.size(); ++i)
        {
            if (joints[i] >= count || state.override_slot[joints[i]] != no_joint)
            {
                continue;
            }
            state.override_slot[joints[i]] = state.override_joints.size();
            state.override_joints.push_back(joints[i]);
            state.override_poses.push_back(poses[i]);
            if (!joint_weights.empty())
            {
                state.override_joint_weights.push_back(i < joint_weights.size() ? joint_weights[i] : 1.0f);
            }
        }
        state.override_weight = weight;
        state.needs_apply = true;
    }

    void animator_component::clear_pose_override()
    {
        if (!m_impl || m_impl->override_joints.empty())
        {
            return;
        }
        m_impl->override_joints.clear();
        m_impl->override_poses.clear();
        m_impl->override_joint_weights.clear();
        std::fill(m_impl->override_slot.begin(), m_impl->override_slot.end(), no_joint);
        m_impl->needs_apply = true;
    }

    bool animator_component::has_pose_override() const noexcept
    {
        return m_impl && !m_impl->override_joints.empty();
    }

    void animator_component::animated_model_pose(std::vector<core::math::mat4>& out)
    {
        if (!m_impl || !m_impl->skeleton)
        {
            out.clear();
            return;
        }
        impl& state = *m_impl;
        if (state.graph.is_valid() && state.graph_pose.size() == state.skeleton->joint_count())
        {
            state.skeleton->model_matrices(state.graph_pose, out);
            return;
        }
        // The layers at the latest step; apply samples them again.
        state.evaluate(1.0);
        state.skeleton->model_matrices(state.pose, out);
    }

    core::math::dmat4 animator_component::model_to_world(std::size_t joint) const
    {
        if (!m_impl || !m_impl->skeleton)
        {
            const node* owner = m_impl ? m_impl->owner.get() : nullptr;
            return owner != nullptr ? owner->world_matrix() : core::math::dmat4{1.0};
        }
        return m_impl->model_to_world(joint);
    }

    node* animator_component::bound_node(std::size_t joint) const
    {
        if (!m_impl)
        {
            return nullptr;
        }
        for (const node_binding& binding : m_impl->node_bindings)
        {
            if (binding.joint == joint)
            {
                return binding.target.get();
            }
        }
        return nullptr;
    }

    void animator_component::set_update_lod(std::optional<bool> enabled) noexcept
    {
        m_impl->update_lod = enabled;
    }

    std::optional<bool> animator_component::update_lod() const noexcept
    {
        return m_impl->update_lod;
    }

    unsigned int animator_component::update_interval() const noexcept
    {
        return m_impl->interval;
    }

    std::uint64_t animator_component::update_count() const noexcept
    {
        return m_impl->updates;
    }

    std::optional<double> animator_component::pace(unsigned int interval, double delta_seconds) noexcept
    {
        impl& state = *m_impl;
        const unsigned int previous = state.interval;
        state.interval = std::clamp(interval, 1u, animation::max_update_interval);
        if (state.interval == 1 && previous > 1)
        {
            // Back to every step: blend on from the held pose.
            state.needs_apply = true;
        }
        state.pending_seconds += std::max(delta_seconds, 0.0);
        // The node's slot spreads a crowd over the steps of an interval.
        const std::uint64_t phase = state.owner.slot;
        const bool due = state.interval == 1 || (state.steps + phase) % state.interval == 0;
        ++state.steps;
        if (!due)
        {
            state.fired.clear();
            return std::nullopt;
        }
        const double seconds = state.pending_seconds;
        state.pending_seconds = 0.0;
        return seconds;
    }

    std::optional<core::math::aabb> animator_component::world_bounds() const
    {
        std::optional<math::aabb> box;
        for (const skin_binding& binding : m_impl->skin_bindings)
        {
            node* mesh = binding.mesh_node.get();
            if (mesh == nullptr)
            {
                continue;
            }
            if (const std::optional<math::aabb> local = drawn_bounds(*mesh))
            {
                const math::aabb world = math::transform(*local, mesh->world_matrix());
                box = box.has_value() ? math::merge(*box, world) : world;
            }
        }
        if (box.has_value())
        {
            return box;
        }
        if (const node* owner = m_impl->owner.get())
        {
            const math::vec3 position = owner->world_position();
            const math::vec3 reach{1.0f, 1.0f, 1.0f};
            return math::aabb{position - reach, position + reach};
        }
        return std::nullopt;
    }

    void animator_component::on_attach(node& owner)
    {
        if (!m_impl)
        {
            return;
        }
        m_impl->owner = owner.handle();
        // Bound skins get a palette before their first draw.
        m_impl->needs_apply = true;
        m_impl->apply(0.0);
    }
    namespace
    {
        // The interval @p animator advances at under @p lod, or its own
        // override of it, measured from @p views.
        unsigned int animator_interval(const animator_component& animator,
                                       const std::vector<animator_view>& views,
                                       const animation::update_lod_settings& lod)
        {
            animation::update_lod_settings settings = lod;
            if (const std::optional<bool> own = animator.update_lod())
            {
                settings.enabled = *own;
            }
            if (!settings.enabled || views.empty())
            {
                return 1;
            }
            const std::optional<math::aabb> box = animator.world_bounds();
            if (!box.has_value())
            {
                return 1;
            }
            float nearest = std::numeric_limits<float>::max();
            bool visible = false;
            for (const animator_view& view : views)
            {
                // The box in the camera's render space.
                const math::aabb seen = math::transform(*box, math::translate(-math::vec3{view.origin}));
                nearest = std::min(nearest, distance_to(seen, view.eye));
                visible = visible || view.frustum->intersects(seen);
            }
            return animation::update_interval(settings, nearest, visible);
        }
    } // namespace

    void advance_animators(scene_manager& scenes,
                           core::job_pool* jobs,
                           core::event_bus* events,
                           double delta_seconds,
                           const animation::update_lod_settings& lod)
    {
        struct entry
        {
            node* owner;
            animator_component* animator;
            // The seconds it advances by on this step; none when it skips it.
            std::optional<double> seconds;
        };
        std::vector<entry> animators;
        std::vector<animator_view> views;
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scene& walked = scenes.scene_at(index);
            views.clear();
            collect_animator_views(walked.world(), views);
            walked.each_visited<animator_component>(
                [&animators, &views, &lod, delta_seconds](node& owner, animator_component& animator)
                {
                    const unsigned int interval = animator_interval(animator, views, lod);
                    animators.push_back(entry{&owner, &animator, animator.pace(interval, delta_seconds)});
                });
        }
        // Only the animators due on this step go on.
        std::erase_if(animators, [](const entry& stepped) { return !stepped.seconds.has_value(); });

        // The IK targets, read from the scene and the physics world here on
        // the calling thread, which the jobs below must not touch.
        for (const entry& stepped : animators)
        {
            ground_query query;
#if ALPHA_WITH_PHYSICS
            const engine_services* services = services_of(*stepped.owner);
            if (const physics::world* world = services != nullptr ? services->physics : nullptr; world != nullptr)
            {
                // The rays pass through the animator's own node's bodies:
                // the parts of a ragdoll laid over the skeleton.
                query = [world, owner = stepped.owner](const math::vec3& origin,
                                                       const math::vec3& direction,
                                                       float distance,
                                                       std::uint32_t mask) -> std::optional<ground_hit>
                {
                    const runtime::node* ignore[] = {owner};
                    const std::optional<physics::raycast_hit> hit =
                        world->raycast(math::ray{origin, direction}, distance, false, mask, ignore);
                    if (!hit)
                    {
                        return std::nullopt;
                    }
                    return ground_hit{hit->point, hit->normal, hit->node};
                };
            }
#endif
            stepped.animator->prepare_ik(query, *stepped.seconds);
            stepped.animator->prepare_rig();

            // A character controller the animation does not walk walks at the velocity it is asked for.
            std::optional<math::vec3> walking;
#if ALPHA_WITH_PHYSICS
            if (stepped.animator->root_motion_target_mode() != root_motion_mode::character_controller)
            {
                if (const auto* controller = stepped.owner->get_component<character_controller_component>();
                    controller != nullptr)
                {
                    walking = controller->move_velocity();
                }
            }
            stepped.animator->prepare_motion_matching(services, *stepped.seconds, walking);
#else
            stepped.animator->prepare_motion_matching(services_of(*stepped.owner), *stepped.seconds, walking);
#endif
        }

        // An animator's step touches its own state alone (its layers, or its
        // graph's evaluation), so every character steps at once.
        const auto step = [&animators](std::size_t i) { animators[i].animator->advance(*animators[i].seconds); };
        if (jobs != nullptr)
        {
            jobs->parallel_for(animators.size(), step, 1);
        }
        else
        {
            for (std::size_t i = 0; i < animators.size(); ++i)
            {
                step(i);
            }
        }

        for (const entry& stepped : animators)
        {
            stepped.animator->apply_root_motion(*stepped.seconds);
        }

        if (events == nullptr)
        {
            return;
        }
        // Gathered before any listener runs: a listener may add components,
        // which can move the animators within their pool.
        std::vector<animation_clip_event> crossed;
        for (const entry& stepped : animators)
        {
            for (const animation::fired_clip_event& fired : stepped.animator->events())
            {
                crossed.push_back(animation_clip_event{stepped.owner, fired});
            }
        }
        for (const entry& stepped : animators)
        {
            const animation::graph_instance* graph = stepped.animator->graph();
            if (graph == nullptr)
            {
                continue;
            }
            for (const animation::graph_transition_event& taken : stepped.animator->graph_transitions())
            {
                events->emit<animation_transition_event>(
                    animation_transition_event{stepped.owner, graph->graph().get(), taken});
            }
        }
        for (const animation_clip_event& event : crossed)
        {
            events->emit<animation_clip_event>(event);
        }
    }
} // namespace runtime
