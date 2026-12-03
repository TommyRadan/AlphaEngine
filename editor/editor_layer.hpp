// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file editor_layer.hpp
 * @brief @ref editor::editor_layer, the editor object: the ImGui context,
 *        its backends and the state of every panel.
 *
 * Internal to the editor module and included only by its translation
 * units, which compile only with @c ALPHAENGINE_HAS_IMGUI (it names ImGui
 * and ImGuizmo types). The core — context, backends, event filter,
 * dockspace and frame — is in @c editor.cpp; each panel's drawing is in
 * a file of its own, as the member list below groups it.
 */

#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <imgui.h>
#include <ImGuizmo.h>

#include <core/log.hpp>
#include <core/math/trs.hpp>
#include <editor/asset_catalog.hpp>
#include <editor/command_stack.hpp>
#include <editor/editor_camera.hpp>
#include <editor/play_session.hpp>
#include <editor/scene_commands.hpp>
#include <editor/ui_designer.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/overlay_renderer.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/reflection.hpp>
#include <runtime/tool.hpp>

namespace rendering_engine
{
    class render_texture;
    struct gltf_asset;
    struct gltf_model;
    struct texture_asset;
} // namespace rendering_engine

namespace assets
{
    struct asset_database;
    struct asset_record;
} // namespace assets

namespace runtime
{
    struct camera_component;
    struct engine;
    struct node;
    struct scene;
    struct scheduler;
} // namespace runtime

namespace editor
{
    /**
     * @brief What the editor is drawn for: the lightweight overlay over a
     *        running game, or the standalone editor of @c AlphaEditor.
     */
    enum class editor_mode
    {
        overlay,
        standalone,
    };

    /** @brief The standalone editor's scene view: its camera node and the controller that moves it. */
    struct scene_view_state
    {
        // The scene the editor's own nodes live in, never saved and left
        // out of the Hierarchy; null until the first frame creates it.
        runtime::scene* scene{nullptr};
        runtime::node_handle camera;
        fly_camera controller;
        // Set while the right mouse button, pressed over the viewport,
        // is held: the fly controls own the mouse and keyboard until it
        // is released.
        bool flying{false};
    };

    /**
     * @brief The camera component behind the camera the renderer's world
     *        arbitrated, and the node carrying it, or nulls when no camera
     *        renders (gizmo.cpp).
     */
    struct camera_rig
    {
        runtime::node* owner{nullptr};
        const runtime::camera_component* camera{nullptr};
    };

    camera_rig find_active_camera(runtime::engine& engine);

    /**
     * @brief Accepts an asset dragged from the Assets panel onto the ImGui
     *        item just drawn: the dropped asset's path and importer, or
     *        @c std::nullopt (asset_placement.cpp).
     */
    std::optional<std::pair<std::string, std::string>> accept_asset_drop();

    /**
     * @brief The undo history and the edits still in progress.
     *
     * A continuous edit — a gizmo drag, a dragged number in the Inspector —
     * changes the node live, frame after frame, and becomes one command
     * once no widget is active any more: the pose or value it started
     * from, and the one it ended on (@ref editor_layer::commit_edits).
     */
    struct edit_state
    {
        // A pose edit in progress: the node and the pose it started from.
        struct pending_pose
        {
            runtime::node_handle node;
            core::math::trs before;
        };

        // A field edit in progress: the field, its value when the edit
        // started and the latest value written.
        struct pending_property
        {
            runtime::node_handle node;
            property_target target;
            runtime::field_value before;
            runtime::field_value after;
        };

        command_stack history;
        std::optional<pending_pose> pose;
        std::vector<pending_property> properties;
        // Where deleted nodes wait for an undo: an inactive node in the
        // editor's scene. Empty in the overlay, which makes no structural
        // edits.
        runtime::node_handle trash;
    };

    /**
     * @brief The standalone editor's document: the scenes it saves, the
     *        Save As field, and an action waiting on the "save changes?"
     *        prompt.
     */
    struct document_state
    {
        // What waits for the unsaved-changes prompt to be answered.
        enum class pending_action
        {
            none,
            quit,
            open_scene,
            new_scene,
        };

        pending_action pending{pending_action::none};
        // The scene file an open_scene action opens.
        std::string pending_path;
        // Set once the prompt let a quit through, so the guard does too.
        bool quit_confirmed{false};
        // Opens the prompt on the next frame.
        bool show_prompt{false};
        // Opens the Save As popup on the next frame.
        bool show_save_as{false};
        std::array<char, 512> save_as_path{};
        // The node Make Prefab turns into a prefab, and the file it writes.
        runtime::node_handle prefab_node;
        bool show_make_prefab{false};
        std::array<char, 512> prefab_path{};
    };

    /** @brief The Assets panel's folder, filters, selection, field buffers and last message. */
    struct asset_browser_state
    {
        // The folder shown, relative to the content root ("" for the root).
        std::string folder;
        // The search field and the kinds the type filter lets through.
        std::array<char, 128> search{};
        uint32_t kinds{~0u};
        // The side of a tile's thumbnail, in pixels; 0 lists the entries as rows.
        float tile_size{72.0f};
        // The entry selected, whose import settings the panel edits.
        std::string selected;
        // The import settings being edited for `settings_path`, as they
        // will be written by Apply.
        std::string settings_path;
        nlohmann::json settings = nlohmann::json::object();
        // The entry being renamed or moved, and the path typed for it.
        std::string renaming;
        std::array<char, 512> rename_path{};
        std::array<char, 512> import_path{};
        std::array<char, 256> new_folder{};
        // What the last operation did, or why it failed.
        std::string message;
    };

    /**
     * @brief One asset's thumbnail: a texture's own image, or a model
     *        rendered off-screen, for the key it was made for.
     */
    struct thumbnail_entry
    {
        // The asset's thumbnail_key when the thumbnail was asked for.
        std::string key;
        // A texture's image, loaded through the asset cache.
        std::shared_ptr<rendering_engine::texture_asset> texture;
        // A model's picture, rendered by the thumbnail stage's camera.
        std::shared_ptr<rendering_engine::render_texture> target;
        bool ready{false};
        bool failed{false};
    };

    /**
     * @brief The model thumbnail being rendered: a stage far below the
     *        scene, in the editor's scene, holding the model, a camera
     *        rendering into the thumbnail's texture and a light
     *        (thumbnails.cpp).
     */
    struct thumbnail_job
    {
        std::string path;
        std::string key;
        std::shared_ptr<rendering_engine::gltf_asset> model;
        std::shared_ptr<rendering_engine::render_texture> target;
        runtime::node_handle stage;
        // Frames since the job started, and since the model was placed (-1 before).
        int frames{0};
        int frames_placed{-1};
    };

    /** @brief Every thumbnail the Assets panel asked for, by asset path, and the queue of models to render. */
    struct thumbnail_cache
    {
        std::unordered_map<std::string, thumbnail_entry> entries;
        std::deque<std::string> queue;
        std::optional<thumbnail_job> job;
        // The models of finished jobs, with the frames left until they go:
        // a stage's nodes draw with its model's materials until their
        // destroy has run.
        std::vector<std::pair<int, std::shared_ptr<rendering_engine::gltf_asset>>> retiring;
    };

    /** @brief The UI Designer panel: the document it edits, its field buffers and the canvas's state. */
    struct ui_designer_state
    {
        ui_designer design;
        // The file Open and Save As use, as typed.
        std::array<char, 512> path{};
        // The selected widget's text fields, as typed, and the widget they were filled from.
        std::array<char, 128> name{};
        std::array<char, 512> text{};
        std::array<char, 512> font{};
        widget_path fields_for;
        bool fields_valid{false};
        // The preview resolution, an index into the panel's list of them.
        int resolution{0};
        // Whether the canvas outlines groups and labels' boxes.
        bool show_boxes{true};
        // A drag of the selected widget on the canvas: where it started, in screen points, and the widget's position
        // then.
        bool dragging{false};
        float drag_start_x{0.0f};
        float drag_start_y{0.0f};
        core::math::vec2 drag_position{0.0f, 0.0f};
        // The name typed for a new style.
        std::array<char, 64> new_style{};
        // What the last file operation did, or why it failed.
        std::string message;
    };

    /** @brief Which of the optional panels are open; toggled from the FPS overlay's context menu. */
    struct panel_visibility
    {
        bool settings{true};
        bool profiler{true};
        bool timeline{false};
        bool demo{false};
        bool helpers{true};
        bool scene{true};
        bool post{true};
        bool render_targets{true};
        bool console{true};
        bool hierarchy{true};
        bool inspector{true};
        bool memory{true};
        bool assets{false};
        bool ui_designer{false};
    };

    /**
     * @brief The transform gizmo's mode, shared between the Inspector's
     *        controls, the W/E/R shortcuts and the gizmo drawn over the
     *        viewport, so all three agree on what is shown.
     */
    struct gizmo_state
    {
        ImGuizmo::OPERATION operation{ImGuizmo::TRANSLATE};
        ImGuizmo::MODE mode{ImGuizmo::WORLD};
        bool snap_enabled{false};
        float snap_translate{1.0f};
        float snap_rotate_degrees{15.0f};
        float snap_scale{0.1f};
    };

    /**
     * @brief Which built-in visualisations the editor draws each frame
     *        through the debug-draw functions; toggled from the Helpers
     *        panel. The ground grid's toggle is the grid's own visibility
     *        (@c renderer::editor_grid).
     */
    struct debug_visuals
    {
        // The world axes at the origin.
        bool axes{true};
        // The physics world's colliders and contacts.
        bool physics{true};
        // A gizmo per enabled directional, point and spot light.
        bool lights{false};
        // The view frustum of every enabled camera but the one rendering.
        bool cameras{false};
    };

    /** @brief The Console panel's filters. */
    struct console_state
    {
        // Minimum level shown, as a core::logging::verbosity value.
        int level_filter{static_cast<int>(core::logging::verbosity::trace)};
        // Only records whose category contains this text are shown.
        std::array<char, 64> category_filter{};
        bool auto_scroll{true};
    };

    /** @brief The Inspector panel's name field. */
    struct inspector_state
    {
        // The node whose name name_buffer was filled from; the buffer is
        // refilled when the selection changes.
        runtime::node_handle name_node;
        std::array<char, 128> name_buffer{};
    };

    /** @brief The Profiler panel's rolling frame-time history. */
    struct profiler_state
    {
        static constexpr int frame_history = 120;
        // Milliseconds per frame, used as a ring buffer.
        std::array<float, frame_history> frame_times{};
        int frame_cursor{0};
    };

    /**
     * @brief CPU time of the latest complete frame's scheduler stages, in
     *        milliseconds: every stage's time summed (profiler_panel.cpp).
     */
    double cpu_stage_milliseconds(const runtime::scheduler& systems);

    /** @brief The CPU Timeline panel's settings and its last export's outcome. */
    struct timeline_state
    {
        static constexpr int max_frames_shown = 8;
        // How many of the last complete frames the timeline spans.
        int frames_shown{1};
        // What the last "Export trace" wrote, or why it could not.
        std::string export_message;
    };

    /**
     * @brief Edit buffer of the Post panel's colour-grading LUT path. It
     *        mirrors the live path while the field is not being edited,
     *        and an edit is applied when committed with Enter.
     */
    struct post_panel_state
    {
        std::array<char, 512> grading_lut_input{};
        bool grading_lut_editing{false};
    };

    /**
     * @brief The debug editor, as a tool the engine drives
     *        (runtime/tool.hpp).
     *
     * @ref init creates the ImGui context, brings up the SDL3 platform
     * backend and the GPU device's overlay renderer, which it attaches to
     * the renderer's debug pass to record every frame; @ref handle_event
     * feeds every OS event to ImGui and captures the input classes a
     * focused panel wants; @ref begin_frame starts the ImGui frame and builds
     * every panel; @ref end_frame, once the render extraction has written
     * the frame's proxies, draws the debug visualisations and the
     * debug-draw text labels and ends in @c ImGui::Render; @ref shutdown
     * undoes @ref init in reverse. Every piece of panel state lives in this
     * object.
     */
    struct editor_layer final : runtime::tool
    {
        explicit editor_layer(editor_mode mode = editor_mode::overlay);
        ~editor_layer() override;

        editor_layer(const editor_layer&) = delete;
        editor_layer& operator=(const editor_layer&) = delete;

        void init(runtime::tool_context& context) override;
        platform::input_capture handle_event(const void* native_event) override;
        void begin_frame() override;
        void end_frame() override;
        void shutdown() override;

    private:
        // -- Core (editor.cpp) --------------------------------------------

        // Brings the SDL3 platform backend and the device's overlay
        // renderer up; false, with the reason logged, when either failed.
        bool init_backends();
        // True while a focused panel captures the keyboard / mouse.
        bool wants_keyboard() const;
        bool wants_mouse() const;
        // Hosts the full-viewport dockspace every panel docks into, and
        // returns its id (the gizmo draws over its central node).
        ImGuiID setup_dockspace();
        void build_panels();

        // -- Standalone editor (standalone.cpp) ---------------------------

        // The main menu bar: File (save, quit) and View (the panels).
        void draw_main_menu();
        // Creates the editor's scene and its camera on the first frame,
        // placed where the game's rendering camera stands.
        void ensure_scene_view();
        // Moves the editor camera by the viewport's fly controls.
        void update_scene_view(ImGuiID dockspace_id);
        // True for a scene the editor owns rather than the project.
        bool is_editor_scene(const runtime::scene& scene) const noexcept;

        // -- Document (document.cpp) ----------------------------------------

        // The File menu's items: new, save, save as, quit.
        void draw_file_menu_items();
        // Saves every project scene and marks the history saved.
        void save_document();
        // Runs @p action now when nothing is unsaved, otherwise after the
        // "save changes?" prompt; @p path is the scene an open names.
        void request(document_state::pending_action action, std::string path = {});
        // Carries out @p action, saved or not.
        void perform(document_state::pending_action action, const std::string& path);
        // The quit guard: lets a quit through when nothing is unsaved.
        bool allow_quit();
        // The unsaved-changes prompt and the Save As popup.
        void draw_document_popups();

        // asset_browser_panel.cpp
        void draw_asset_browser_window();
        // The folder tree, the entries of the shown folder or search as
        // tiles or rows, and the selected asset's import settings.
        void draw_asset_folder_tree(assets::asset_database& database);
        void draw_asset_entries(assets::asset_database& database);
        void draw_asset_entry(assets::asset_database& database, const folder_entry& entry);
        void draw_asset_entry_menu(assets::asset_database& database, const folder_entry& entry);
        void draw_import_settings(assets::asset_database& database);
        // Reimports the asset at @p path and drops its thumbnail.
        void reimport(assets::asset_database& database, const std::string& path);
        // Moves the asset or folder @p from to @p to, keeping every GUID.
        void move_asset_to(assets::asset_database& database, const std::string& from, const std::string& to);
        // With ALPHAENGINE_EDITOR_ASSET_REHEARSAL set, shows the models'
        // and the textures' thumbnails, places the crate model in the
        // active scene and undoes it on fixed frames, so a headless smoke
        // run renders thumbnails and places a model.
        void rehearse_assets();

        // -- Thumbnails (thumbnails.cpp) ------------------------------------

        // The thumbnail of @p record, asking for one when it has none or
        // its file or settings changed; null while there is none to show.
        const thumbnail_entry* request_thumbnail(const assets::asset_database& database,
                                                 const assets::asset_record& record);
        // Starts, advances and finishes the model thumbnail being rendered.
        void update_thumbnails();
        // Ends the job in progress, its stage destroyed.
        void end_thumbnail_job();
        // Drops every thumbnail and the job in progress.
        void release_thumbnails();
        // @p handle as ImGui's image widgets draw it, kept registered for
        // this frame (see m_shown_textures).
        rendering_engine::gpu::overlay_texture show_texture(rendering_engine::gpu::texture handle);

        // -- Asset placement and drops (asset_placement.cpp) ----------------

        // Places the asset at @p path under @p parent through the history:
        // a model as its node tree, at its import scale; a prefab as an
        // instance. @p position, when set, is where the new node stands in
        // @p parent's space. False, with a warning, for an asset that is
        // not placed so.
        bool place_asset(const std::string& path, runtime::node& parent, const core::math::vec3* position = nullptr);
        // Takes an asset dropped on the viewport: placed in the active
        // scene in front of the editor camera, or, for a scene, opened.
        void handle_viewport_drop(ImGuiID dockspace_id);

        // ui_designer_panel.cpp
        void draw_ui_designer_window();
        // Opens the UI document @p path (a VFS path) in the UI Designer and shows it.
        void open_ui_document(const std::string& path);
        // The designer's parts: its hierarchy (false once an edit changed the tree it walks), canvas, inspector and
        // styles.
        bool draw_ui_designer_hierarchy(const std::vector<rendering_engine::ui::widget>& widgets, widget_path& path);
        void draw_ui_designer_canvas();
        void draw_ui_designer_inspector();
        void draw_ui_designer_styles();

        // -- Play mode (play.cpp) -------------------------------------------

        // Play / Stop, Pause / Resume and Step, in the main menu bar.
        void draw_play_controls();
        // Plays the edited scenes as copies, through the game's cameras.
        void start_play();
        // Goes back to the edited scenes as they were before Play.
        void stop_play();
        // With ALPHAENGINE_EDITOR_PLAY_REHEARSAL set, presses Play, Pause,
        // Step, Resume and Stop on fixed frames, twice over, so a headless
        // smoke run goes through play mode.
        void rehearse_play();
        bool playing() const noexcept
        {
            return m_play.playing();
        }
        // The history of the edited scenes, the one saving marks: set aside
        // while playing.
        command_stack& document_history() noexcept
        {
            return playing() ? m_edit_history : m_edits.history;
        }

        // -- Undo (edits.cpp) -----------------------------------------------

        // The Edit menu's items: undo and redo, with what they would do.
        void draw_edit_menu_items();
        // Ctrl+Z, Ctrl+Y / Ctrl+Shift+Z and Delete, while no text field
        // takes the keys.
        void handle_edit_shortcuts();
        // Notes that @p node's pose is about to change, so the edit in
        // progress starts from @p before.
        void note_pose_edit(runtime::node& node, const core::math::trs& before);
        // Notes that a field of @p node changed from @p before to @p after
        // (written already); one edit until no widget is active.
        void note_property_edit(runtime::node& node,
                                const property_target& target,
                                const runtime::field_value& before,
                                const runtime::field_value& after);
        // Records the edits in progress as commands once no widget or gizmo
        // is active; with @p force, at once.
        void commit_edits(bool force);
        // Executes @p edit through the history, after the edits in progress.
        void execute(std::unique_ptr<command> edit);
        void undo();
        void redo();
        // Deletes @p node through the history (into the trash).
        void delete_node(runtime::node& node);
        // Creates a node under @p parent through the history and selects it.
        void create_node(runtime::node& parent);
        // True when structural edits can be undone: the trash exists.
        bool can_edit_structure() const noexcept;
        // The prefab workflow, through the history (prefab_edits.hpp): ask
        // for the file to make @p node a prefab in, apply or revert the
        // instance @p root, place an instance of @p reference in the active
        // scene.
        void request_make_prefab(runtime::node& node);
        void apply_prefab_instance(runtime::node& root);
        void revert_prefab_instance(runtime::node& root);
        void place_prefab_instance(const std::string& reference);
        // The prefab menu items for @p node: make, and for an instance apply and revert.
        void draw_prefab_menu_items(runtime::node& node);

        // -- Panels, one file each ----------------------------------------

        // fps_overlay.cpp
        void draw_fps_overlay();
        // A toggle per optional panel, for the overlay's context menu and
        // the standalone editor's View menu.
        void draw_panel_menu_items();

        // hierarchy_panel.cpp
        void draw_node_row(runtime::node& node);
        void draw_node_drag_and_drop(runtime::node& node);
        void draw_node_context_menu(runtime::node& node);
        void draw_save_button(runtime::scene& scene, std::string_view name);
        void draw_hierarchy_window();

        // inspector_panel.cpp
        void draw_inspector_window();

        // gizmo.cpp
        void draw_gizmo_controls();
        void handle_gizmo_shortcuts();
        void draw_gizmo(ImGuiID dockspace_id);

        // console_panel.cpp
        void draw_console_window();

        // render_targets_panel.cpp
        void draw_render_targets_window();

        // profiler_panel.cpp
        void draw_profiler_window();

        // timeline_panel.cpp
        void draw_timeline_window();

        // scene_panel.cpp
        void draw_scene_window();

        // memory_panel.cpp
        void draw_memory_window();

        // settings_panel.cpp
        void draw_settings_window();

        // post_panel.cpp
        void draw_post_window();

        // helpers_panel.cpp
        void draw_helpers_window();

        // debug_visuals.cpp
        void draw_debug_visuals();
        void draw_debug_text();

        // -- State --------------------------------------------------------

        // The engine init was handed; null before init.
        runtime::engine* m_engine{nullptr};
        // What the engine offers its tools: the overlay, the play mode and
        // the quit guard (runtime/tool.hpp).
        runtime::tool_context* m_context{nullptr};

        editor_mode m_mode;
        scene_view_state m_scene_view;
        edit_state m_edits;
        document_state m_document;
        play_session m_play;
        // The edit history, set aside while playing: edits made in play
        // go to a history of their own, dropped on Stop.
        command_stack m_edit_history;
        // Frames the play rehearsal has counted; -1 when it is off.
        int m_rehearsal_frame{-1};
        // Frames the asset rehearsal has counted; -1 when it is off.
        int m_asset_rehearsal_frame{-1};
        asset_browser_state m_assets;
        thumbnail_cache m_thumbnails;
        // The models placed in a scene, kept as long as the nodes spawned
        // from them may live.
        std::vector<std::shared_ptr<rendering_engine::gltf_model>> m_placed_models;
        // The textures the panels draw this frame, which the overlay
        // renderer keeps registered (and drops the rest) once they are built.
        std::vector<uint64_t> m_shown_textures;
        ui_designer_state m_ui_designer;

        // Set once init succeeds, so every entry point early-outs when
        // ImGui is not live.
        bool m_live{false};

        // The GPU backend's half of the overlay: it opens each frame,
        // registers the render-target viewer's textures and records the
        // draw data inside the debug pass (see renderer::set_overlay).
        // Live exactly while m_live is set.
        std::unique_ptr<rendering_engine::gpu::overlay_renderer> m_overlay;

        // Where ImGui persists window / dock layout (imgui.ini): the
        // per-user preference directory rather than beside the
        // executable, matching the shader cache's use of the same pref
        // path. ImGui stores io.IniFilename as a raw pointer rather than
        // copying it, so the backing string must outlive the context;
        // this object does.
        std::string m_ini_path;

        panel_visibility m_show;

        // The scene-graph node currently selected in the Hierarchy panel
        // and shown by the Inspector panel and the gizmo. Held by handle,
        // so a node destroyed since it was selected reads as no selection,
        // even when a later node reuses its slot or its address.
        runtime::node_handle m_selection;

        gizmo_state m_gizmo;
        console_state m_console;
        inspector_state m_inspector;
        profiler_state m_profiler;
        timeline_state m_timeline;
        post_panel_state m_post;
        debug_visuals m_visuals;

        // The texture the Render Targets panel shows, as an index into
        // its slot list.
        int m_render_target_selected{0};
    };
} // namespace editor
