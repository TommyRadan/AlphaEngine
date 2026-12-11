// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file pass_list.hpp
 * @brief The renderer's ordered list of passes, and where a pass is placed
 *        in it.
 *
 * The renderer owns one @ref pass_list; every pass enters it through
 * @ref renderer::add_pass with a @ref pass_placement. Whenever it changes
 * the list validates the resources each pass declares through
 * @ref pass::declare_io and compiles the declarations into a frame graph
 * (frame_graph.hpp): the enabled passes whose work reaches the frame's
 * output run, the rest are culled. Every frame it prepares the passes that
 * run in order, then records them in that order, each after handing the
 * encoder the states its declarations need its resources in
 * (@ref gpu::command_encoder::enter_states), so the barrier that opens a
 * pass comes from what the passes declare and the backend's tracking of
 * what they record, never from a pass. It does not reorder, allocate or
 * alias anything: resource ownership stays with the renderer and the
 * passes.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/passes/frame_graph.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief The stages of a frame, in the order they run. Every pass
     *        belongs to one.
     */
    enum class render_stage : uint8_t
    {
        // Light-space depth the scene samples: the directional shadow
        // cascades and the point and spot lights' shadow atlas.
        shadow,
        // The HDR scene target: the depth pre-pass, the scene pass and the
        // skybox.
        scene,
        // Full-screen effects from the HDR scene colour to the swapchain:
        // velocity, volumetric fog, motion blur, bloom, auto exposure,
        // tonemap, TAA and FXAA, which writes the swapchain.
        post,
        // The frame generator (passes/post/frame_generator.hpp), walked
        // once a frame after every view and before the UI, over the
        // composition the views left.
        generation,
        // The game UI, composited over the swapchain.
        ui,
        // Tool overlays on top of everything: the debug pass in tools
        // builds (Debug and Development).
        overlay,
        // The frame's encoding for the display: in HDR output the display
        // output pass, which encodes the composition target into the
        // swapchain.
        output,
    };

    /**
     * @brief Where @ref renderer::add_pass puts a pass: at the end of a
     *        @ref render_stage, or right before or after a pass already in
     *        the list — the anchor, named as its @ref pass::name returns
     *        it (the built-in names are in @ref builtin_passes).
     *
     * A pass placed next to an anchor joins the anchor's stage. There is no
     * index: a placement keeps its meaning however the list around it
     * changes. Passes given the same placement run in the order they were
     * added.
     */
    struct pass_placement
    {
        enum class relation : uint8_t
        {
            in_stage,
            before,
            after,
        };

        relation where{relation::in_stage};
        render_stage stage{render_stage::post};
        std::string anchor;

        /// At the end of @p stage, after every pass already in it.
        static pass_placement in(render_stage stage)
        {
            return {relation::in_stage, stage, {}};
        }

        /// Right before the pass named @p anchor.
        static pass_placement before(std::string_view anchor)
        {
            return {relation::before, render_stage::post, std::string{anchor}};
        }

        /// Right after the pass named @p anchor, and after any pass placed
        /// after it earlier.
        static pass_placement after(std::string_view anchor)
        {
            return {relation::after, render_stage::post, std::string{anchor}};
        }
    };

    /**
     * @brief Observer of the list's recording: called around every pass
     *        with the encoder the pass records into.
     *
     * The GPU profiler stamps timestamps here; anything else that wants a
     * per-pass bracket (a CPU timer, a debugger capture) plugs in the same
     * way. The hooks run outside the pass's own render-pass scope, and for
     * a disabled pass too, with nothing recorded between them, so a hook's
     * per-index state stays aligned with @ref pass_list::pass_names.
     */
    class ALPHA_API pass_hooks
    {
    public:
        virtual ~pass_hooks() = default;
        virtual void before_pass(gpu::command_encoder& encoder, size_t index, std::string_view name) = 0;
        virtual void after_pass(gpu::command_encoder& encoder, size_t index, std::string_view name) = 0;
    };

    /**
     * @brief Owning, ordered list of passes: placed by stage and anchor,
     *        validated on every change, prepared and recorded in order
     *        each frame.
     */
    class ALPHA_API pass_list
    {
    public:
        pass_list() = default;
        ~pass_list() = default;

        pass_list(const pass_list&) = delete;
        pass_list& operator=(const pass_list&) = delete;

        /**
         * @brief Mark @p resource as valid at frame start with no in-frame
         *        producer.
         *
         * Used for what the renderer publishes whole rather than as a
         * target for the passes to fill: the acquired swapchain image and
         * the colour-grading table. Reads of these never flag as
         * unproduced during @ref validate.
         */
        void import_external(std::string_view resource);

        /**
         * @brief Adds @p p at @p placement and returns it, or refuses it
         *        (logged) and returns null: when a pass of the same name is
         *        already in the list, or the placement's anchor is not.
         *
         * The list owns the pass from here on and collects its
         * declarations (@ref pass::declare_io) now; the returned pointer
         * stays valid until the pass is removed or the list cleared.
         */
        pass* add(std::unique_ptr<pass> p, const pass_placement& placement);

        /// Destroys the pass named @p name; false when there is none.
        bool remove(std::string_view name);

        /** @brief The pass named @p name, or null when there is none. */
        pass* find(std::string_view name) const;

        /** @brief Calls @p fn with every pass, in the list's order. */
        template<typename Fn>
        void for_each(Fn&& fn) const
        {
            for (const entry& held : m_entries)
            {
                fn(static_cast<const pass&>(*held.instance));
            }
        }

        /**
         * @brief Enables or disables the pass named @p name; false when
         *        there is none. A disabled pass keeps its place, is still
         *        resized and validated, but is neither prepared nor
         *        recorded, so it publishes nothing, and the passes that
         *        only fed it are culled.
         */
        bool set_enabled(std::string_view name, bool enabled);

        /// Whether a pass named @p name is in the list and enabled.
        bool enabled(std::string_view name) const;

        /**
         * @brief Whether the pass named @p name runs: it is enabled and
         *        not culled, as of the last @ref compile.
         */
        bool runs(std::string_view name) const;

        /**
         * @brief Compile the declarations into the frame graph the next
         *        frames run (see frame_graph.hpp), logging the passes it
         *        culls whenever that set changes. @ref prepare compiles
         *        first when the list changed since the last compile.
         */
        void compile();

        /// @ref compile when the list changed since the last compile; true when it compiled.
        bool compile_if_changed();

        /// The frame graph of the last @ref compile, index for index with the list.
        const compiled_graph& graph() const noexcept
        {
            return m_graph;
        }

        /**
         * @brief Validate the declared dependencies.
         *
         * Walks every pass in order, enabled or not: a read of a resource
         * no earlier pass writes and that was not imported, or an optional
         * read of one a later pass writes, is logged as an error; an
         * unordered read is never flagged. Returns true when no hazard was
         * found. It records nothing. The renderer runs it whenever the
         * list changed, before the next frame, and treats a false result
         * as a programming error: it asserts in debug builds and logs in
         * release, since a mis-declared read is exactly the class of
         * ordering bug the validation exists to catch.
         */
        bool validate() const;

        /**
         * @brief Run the @ref pass::prepare of every pass that runs, in
         *        order, compiling the list first when it changed.
         *
         * The producer-before-consumer walk of the frame's per-pass
         * state: a pass looks up what the passes before it published in
         * @p ctx's store. Around each pass the list resolves the textures
         * of its declarations with a GPU state — a read before the pass
         * prepares, a write after — for @ref record to hand the encoder.
         * Called once per frame before @ref record.
         */
        void prepare(const frame_context& ctx);

        /**
         * @brief Run @ref prepare for the passes from index @p first up to,
         *        not including, @p last: the renderer prepares and records
         *        the per-view stages once per view, the rest once per frame.
         */
        void prepare_range(const frame_context& ctx, size_t first, size_t last);

        /**
         * @brief Record every pass that runs into @p encoder in order,
         *        after @ref prepare, each after the states its
         *        declarations resolved to (@ref gpu::command_encoder::enter_states).
         *
         * Each pass is wrapped in a debug group carrying its name (so a
         * graphics debugger shows the frame as a tree of passes) and, when
         * @p hooks is given, in its before / after calls. A pass that
         * records part of itself on worker threads (the scene pass) forks
         * and joins inside its own @ref pass::record, so the group and the
         * hooks bracket the whole of it.
         */
        void record(gpu::command_encoder& encoder, const frame_context& ctx, pass_hooks* hooks = nullptr) const;

        /**
         * @brief Record the passes from index @p first up to, not
         *        including, @p last into @p encoder, as @ref record does
         *        for the whole list; the hooks see the passes' indices in
         *        the whole list.
         */
        void record_range(gpu::command_encoder& encoder,
                          const frame_context& ctx,
                          pass_hooks* hooks,
                          size_t first,
                          size_t last) const;

        /**
         * @brief Whether the passes the frame graph schedules on the async
         *        compute queue (@ref compiled_graph::async_passes) are left
         *        to @ref record_async: @ref record and @ref record_range then
         *        skip them, the hooks bracketing nothing in their slots.
         *        Off, they record in place.
         */
        void set_async_compute(bool enabled) noexcept
        {
            m_async_compute = enabled;
        }

        /// Whether the async passes are left to @ref record_async.
        bool async_compute() const noexcept
        {
            return m_async_compute;
        }

        /**
         * @brief Record the pass at @p index alone into @p encoder, an
         *        async compute encoder, in a debug group and after the
         *        states its declarations resolved to; no hooks bracket it.
         */
        void record_async(gpu::command_encoder& encoder, const frame_context& ctx, size_t index) const;

        /// Index of the first pass in @p stage or a later stage, or size() when there is none.
        size_t first_index_of(render_stage stage) const noexcept;

        /** @brief Calls @ref pass::resize on every pass, in order, enabled or not. */
        void resize(uint32_t width, uint32_t height) const;

        /// Names of the passes, in recording order.
        std::vector<std::string> pass_names() const;

        /// Destroy every pass and drop the imported resources.
        void clear();

        /// Number of passes.
        size_t size() const noexcept
        {
            return m_entries.size();
        }

    private:
        struct entry
        {
            std::unique_ptr<pass> instance;
            render_stage stage{render_stage::post};
            // The anchor of an after() placement, so a later pass placed
            // after the same anchor goes behind this one.
            std::string placed_after;
            // The pass's declarations, collected when it was added.
            pass_io_builder declared;
            // The pass's name, interned when it was added, for the CPU
            // profiler's zones, which outlive the pass.
            const char* zone_name{nullptr};
            bool enabled{true};
            // This frame's textures of the declarations with a GPU state,
            // resolved by prepare for record.
            std::vector<gpu::texture_state_use> entry_states;
        };

        // Index of the pass named @p name, or size() when there is none.
        size_t index_of(std::string_view name) const;

        std::vector<entry> m_entries;
        std::vector<std::string> m_external;
        compiled_graph m_graph;
        // The graph's async passes are recorded by record_async.
        bool m_async_compute{false};
        // The list changed since the last compile.
        bool m_graph_dirty{true};
        // The culled passes the last compile logged, to log only changes.
        std::string m_logged_culled;
        // The async schedule the last compile logged.
        std::string m_logged_async;
    };
} // namespace rendering_engine
