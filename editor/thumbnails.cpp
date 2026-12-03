// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file thumbnails.cpp
 * @brief The Assets panel's thumbnails: a texture shows its own image,
 *        loaded through the asset cache; a model is rendered off-screen,
 *        one at a time, by a camera of the editor's scene that renders into
 *        a render texture of its own (a view of the renderer, as any camera
 *        with a target is). Each thumbnail is kept, by asset path, for the
 *        key it was made for (@ref editor::thumbnail_key), so an edited file
 *        or changed import settings ask for a new one.
 *
 * The model, its camera and a light stand on a stage far below the scene,
 * out of reach of the scene's cameras' far planes and of its local lights;
 * the camera's far plane in turn ends at the model, so the scene is out of
 * its picture. The stage lives a few frames — until the model has loaded
 * and its materials have drawn — and is destroyed once its picture is in
 * the render texture, which keeps it.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/color.hpp>
#include <core/math/aabb.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <rendering_engine/gpu/overlay_renderer.hpp>
#include <rendering_engine/lighting/point_light.hpp>
#include <rendering_engine/render_texture.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/gltf_model.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/gltf_instantiate.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

namespace editor
{
    namespace
    {
        // The side of a model thumbnail's render texture, in pixels.
        constexpr uint32_t k_thumbnail_size = 128;
        // Where the stage stands: far below anything a scene draws.
        constexpr core::math::vec3 k_stage_position{0.0f, 0.0f, -100000.0f};
        // The thumbnail camera's vertical field of view, in radians.
        constexpr float k_field_of_view = 0.6f;
        // Frames the model is drawn after it is placed before its picture
        // is taken: its textures and pipelines settle in that time.
        constexpr int k_settle_frames = 4;
        // Frames a model may take to load before its thumbnail is given up.
        constexpr int k_load_timeout_frames = 600;
        // Frames a finished job's model is kept, past its stage's destroy.
        constexpr int k_retire_frames = 8;
    } // namespace

    rendering_engine::gpu::overlay_texture editor_layer::show_texture(rendering_engine::gpu::texture handle)
    {
        if (m_overlay == nullptr || !handle.valid())
        {
            return {};
        }
        rendering_engine::gpu::overlay_texture shown = m_overlay->texture(handle);
        if (shown.id != 0)
        {
            m_shown_textures.push_back(handle.id);
        }
        return shown;
    }

    const thumbnail_entry* editor_layer::request_thumbnail(const assets::asset_database& database,
                                                           const assets::asset_record& record)
    {
        if (m_engine->assets == nullptr || (record.importer != "texture" && record.importer != "model"))
        {
            return nullptr;
        }
        const std::string key = thumbnail_key(database, record);
        thumbnail_entry& entry = m_thumbnails.entries[record.path];
        if (entry.key != key)
        {
            entry = thumbnail_entry{};
            entry.key = key;
            if (record.importer == "texture")
            {
                const assets::color_space space = record.settings.value("color_space", std::string{"srgb"}) == "linear"
                                                      ? assets::color_space::linear
                                                      : assets::color_space::srgb;
                entry.texture = m_engine->assets->load_texture_async(record.path, space);
            }
            else if (std::find(m_thumbnails.queue.begin(), m_thumbnails.queue.end(), record.path) ==
                     m_thumbnails.queue.end())
            {
                m_thumbnails.queue.push_back(record.path);
            }
        }
        if (entry.texture != nullptr && !entry.ready && !entry.failed)
        {
            entry.ready = entry.texture->is_ready();
            entry.failed = entry.texture->state == rendering_engine::texture_asset::load_state::failed;
        }
        return entry.ready ? &entry : nullptr;
    }

    void editor_layer::end_thumbnail_job()
    {
        if (!m_thumbnails.job.has_value())
        {
            return;
        }
        if (runtime::node* stage = m_thumbnails.job->stage.get(); stage != nullptr && stage->scene() != nullptr)
        {
            // Out of the frame at once; gone at the next drain of deferred commands.
            stage->set_active(false);
            stage->scene()->destroy_node(*stage);
        }
        m_thumbnails.retiring.emplace_back(k_retire_frames, std::move(m_thumbnails.job->model));
        m_thumbnails.job.reset();
    }

    void editor_layer::update_thumbnails()
    {
        // Model thumbnails render in the standalone editor's own scene; the
        // overlay over a running game shows textures' alone.
        std::erase_if(m_thumbnails.retiring, [](auto& retired) { return --retired.first <= 0; });
        runtime::scene* scene = m_scene_view.scene;
        if (scene == nullptr || m_engine->assets == nullptr || m_engine->gpu == nullptr)
        {
            return;
        }
        if (!m_thumbnails.job.has_value())
        {
            if (m_thumbnails.queue.empty())
            {
                return;
            }
            const std::string path = m_thumbnails.queue.front();
            m_thumbnails.queue.pop_front();
            const auto entry = m_thumbnails.entries.find(path);
            if (entry == m_thumbnails.entries.end())
            {
                return;
            }
            thumbnail_job job;
            job.path = path;
            job.key = entry->second.key;
            job.target =
                std::make_shared<rendering_engine::render_texture>(*m_engine->gpu, k_thumbnail_size, k_thumbnail_size);
            job.model = m_engine->assets->load_gltf_async(path);
            runtime::node& stage = scene->create_node("Thumbnail stage");
            stage.transform.set_position(k_stage_position);
            job.stage = stage.handle();
            m_thumbnails.job = std::move(job);
            return;
        }

        thumbnail_job& job = *m_thumbnails.job;
        ++job.frames;
        runtime::node* stage = job.stage.get();
        const auto entry = m_thumbnails.entries.find(job.path);
        // Asked for again under another key, or dropped, while it rendered.
        if (stage == nullptr || entry == m_thumbnails.entries.end() || entry->second.key != job.key)
        {
            end_thumbnail_job();
            return;
        }
        if (job.model->state == rendering_engine::gltf_asset::load_state::failed ||
            (job.frames_placed < 0 && job.frames > k_load_timeout_frames))
        {
            entry->second.failed = true;
            end_thumbnail_job();
            return;
        }
        if (job.frames_placed < 0)
        {
            if (!job.model->is_ready())
            {
                return;
            }
            runtime::instantiate_gltf(job.model->model, *stage);
            const std::optional<core::math::aabb> bounds = runtime::gltf_model_bounds(job.model->model);
            const core::math::vec3 center = bounds.has_value() ? bounds->center() : core::math::vec3{0.0f};
            const core::math::vec3 extents = bounds.has_value() ? bounds->extents() : core::math::vec3{1.0f};
            const float radius =
                std::max(std::sqrt(extents.x * extents.x + extents.y * extents.y + extents.z * extents.z), 0.001f);
            // Far enough for the bounding sphere to fill the frame, seen
            // from the front, a little to the side and from above.
            const float distance = radius / std::sin(k_field_of_view * 0.5f) * 1.05f;
            const core::math::vec3 direction = core::math::normalize(core::math::vec3{-1.0f, -0.6f, 0.55f});
            const core::math::vec3 eye = center + direction * distance;

            runtime::node& camera = scene->create_node("Thumbnail camera", stage);
            auto lens = std::make_unique<rendering_engine::perspective_camera>(
                k_field_of_view, 1.0f, distance * 0.01f, distance + radius * 2.0f);
            lens->set_target(job.target);
            camera.add_component<runtime::camera_component>(runtime::camera_component{std::move(lens)});
            camera.transform.set_position(eye);
            camera.transform.look_at(center);

            runtime::node& light = scene->create_node("Thumbnail light", stage);
            auto point = std::make_unique<rendering_engine::point_light>();
            point->range = distance * 4.0f;
            point->intensity = distance * distance * 2.0f;
            light.add_component<runtime::light_component>(runtime::light_component{std::move(point)});
            light.transform.set_position(eye + core::math::vec3{0.0f, 0.0f, radius});
            job.frames_placed = 0;
            return;
        }
        if (++job.frames_placed < k_settle_frames)
        {
            return;
        }
        entry->second.target = job.target;
        entry->second.ready = true;
        end_thumbnail_job();
    }

    void editor_layer::release_thumbnails()
    {
        end_thumbnail_job();
        m_thumbnails.retiring.clear();
        m_thumbnails.queue.clear();
        m_thumbnails.entries.clear();
        m_placed_models.clear();
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
