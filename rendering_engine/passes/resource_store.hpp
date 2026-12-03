// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file resource_store.hpp
 * @brief The per-frame resource store passes publish into and look up in,
 *        and the declarations the pass list validates under the same names.
 *
 * A pass reaches what another pass produced only through a
 * @ref resource_store: the producer publishes a value under a
 * @ref resource_key, the consumer looks the key up, and neither knows the
 * other's type. The names the passes declare through
 * @ref pass_io_builder are the keys' names, so a declared dependency and
 * the value that travels along it are one thing: the pass list validates
 * the order of those names, and a tools build checks every publish and
 * lookup a pass makes against what it declared.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <typeinfo>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <core/export.hpp>
#include <core/type_key.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/resource_state.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine
{
    class resource_store;
    /**
     * @brief Names one resource of a @ref resource_store and the type of
     *        the value it holds.
     *
     * Declared once, as a constant, and shared by the pass that publishes
     * the resource, every pass that looks it up and the declarations of
     * both (frame_resources.hpp holds the renderer's and the built-in
     * passes' keys). The value is anything trivially copyable: a GPU
     * handle, a matrix, a small struct of them, or a pointer to an
     * interface its producer implements.
     */
    template<typename T>
    struct resource_key
    {
        static_assert(std::is_trivially_copyable_v<T>, "a resource value is a plain, trivially copyable value");
        static_assert(alignof(T) <= alignof(std::max_align_t), "a resource value needs at most fundamental alignment");

        std::string_view name;
    };

    /// How a pass uses a resource it declares (see @ref pass_io_builder).
    enum class resource_access : uint8_t
    {
        // Needed: an earlier pass writes it, or the renderer imports it.
        read,
        // Used when present: the pass falls back when nothing publishes it
        // this frame, but a pass that writes it must run earlier.
        read_optional,
        // Written at any position: the previous frame's contents (a
        // history the pass carries over), or a value a later pass
        // publishes while it prepares, looked up while this pass records.
        read_unordered,
        // Produced, or drawn into, by the pass.
        write,
    };

    /**
     * @brief The textures a resource value of type @p T holds, for a
     *        declaration with a GPU state (@ref pass_io_builder).
     *
     * Specialised for every value type a pass declares a GPU state for,
     * with a static @c append(const T&, std::vector<gpu::texture>&) that
     * adds the value's valid textures: @c gpu::texture here,
     * @c color_target in frame_resources.hpp.
     */
    template<typename T>
    struct graph_textures;

    template<>
    struct graph_textures<gpu::texture>
    {
        static void append(gpu::texture value, std::vector<gpu::texture>& out)
        {
            if (value.valid())
            {
                out.push_back(value);
            }
        }
    };

    /// Appends the textures the value published under a name holds (see @ref graph_textures).
    using texture_lookup = void (*)(const resource_store& store, std::string_view name, std::vector<gpu::texture>& out);

    template<typename T>
    void lookup_textures(const resource_store& store, std::string_view name, std::vector<gpu::texture>& out);

    /**
     * @brief A texture the frame graph allocates for the frame: the shape
     *        of a transient a pass creates (@ref pass_io_builder::create).
     *
     * Its extent follows the view: the view's width and height divided by
     * 2^@ref shift, rounded down (or up with @ref round_up), and at least
     * one texel. The view's size is the scene's render resolution, or, with
     * @ref output, the output resolution the temporal upscaler resolves to
     * (they differ when @c graphics_settings::render_scale is below 1): a
     * transient of a pass that runs before the upscaler follows the
     * former, one of a pass after it the latter. It can be sampled and attached, is sampled linearly with
     * clamped edges like a render target's own attachment, and its
     * contents do not survive the frame: other transients may share its
     * memory outside its lifetime, so its first use in a frame clears it.
     */
    struct transient_texture_desc
    {
        gpu::texture_format format{gpu::texture_format::rgba16_float};
        uint32_t shift{0};
        bool round_up{false};
        bool output{false};

        /// The extent along an axis of @p view_extent texels.
        constexpr uint32_t extent(uint32_t view_extent) const noexcept
        {
            const uint32_t divisor = 1u << shift;
            const uint32_t value = round_up ? (view_extent + divisor - 1) / divisor : view_extent / divisor;
            return value > 0 ? value : 1;
        }

        bool operator==(const transient_texture_desc&) const = default;
    };

    /// One resource a pass declares, and how it uses it.
    struct resource_use
    {
        std::string name;
        resource_access access{resource_access::read};
        // The state the pass needs the resource's textures in when it
        // starts, or undefined when the declaration orders the pass only
        // (a value with no texture, or textures the pass's own render
        // passes transition).
        gpu::resource_state state{gpu::resource_state::undefined};
        // How the pass list finds those textures in the frame's store;
        // null when the declaration names no typed key.
        texture_lookup textures{nullptr};
        // A transient the pass creates (a write), which the frame graph
        // allocates and hands to the pass before it prepares.
        bool transient{false};
        transient_texture_desc transient_desc{};
    };

    /**
     * @brief Collects one pass's declared resource reads and writes.
     *
     * A pass names the resources it uses by their store keys (or, for one
     * that never travels through the store, such as a history the pass
     * keeps to itself, by a plain name), so it never has to thread handles
     * through its interface. The renderer's @ref pass_list validates the
     * order once per change to the list; a pass that declares nothing is
     * an ordering-only entry, recorded in place but invisible to the
     * check.
     */
    class ALPHA_API pass_io_builder
    {
    public:
        /// A resource the pass cannot do without (@ref resource_access::read).
        void read(std::string_view resource, gpu::resource_state state = gpu::resource_state::undefined)
        {
            add(resource, resource_access::read, state, nullptr);
        }

        /// A resource the pass uses when present (@ref resource_access::read_optional).
        void read_optional(std::string_view resource, gpu::resource_state state = gpu::resource_state::undefined)
        {
            add(resource, resource_access::read_optional, state, nullptr);
        }

        /// A resource written at any position (@ref resource_access::read_unordered).
        void read_unordered(std::string_view resource)
        {
            add(resource, resource_access::read_unordered, gpu::resource_state::undefined, nullptr);
        }

        /// A resource the pass produces or draws into.
        void write(std::string_view resource, gpu::resource_state state = gpu::resource_state::undefined)
        {
            add(resource, resource_access::write, state, nullptr);
        }

        template<typename T>
        void read(const resource_key<T>& key)
        {
            read(key.name);
        }

        template<typename T>
        void read_optional(const resource_key<T>& key)
        {
            read_optional(key.name);
        }

        template<typename T>
        void read_unordered(const resource_key<T>& key)
        {
            read_unordered(key.name);
        }

        template<typename T>
        void write(const resource_key<T>& key)
        {
            write(key.name);
        }

        /**
         * @brief Typed declarations with the state @p state the pass
         *        needs the value's textures in when it starts: the pass
         *        list moves them there before the pass records (see
         *        frame_graph.hpp). A read is resolved to the value the
         *        pass looks up, a write to the value it publishes. The
         *        value type needs a @ref graph_textures specialisation.
         */
        template<typename T>
        void read(const resource_key<T>& key, gpu::resource_state state)
        {
            add(key.name, resource_access::read, state, &lookup_textures<T>);
        }

        template<typename T>
        void read_optional(const resource_key<T>& key, gpu::resource_state state)
        {
            add(key.name, resource_access::read_optional, state, &lookup_textures<T>);
        }

        template<typename T>
        void write(const resource_key<T>& key, gpu::resource_state state)
        {
            add(key.name, resource_access::write, state, &lookup_textures<T>);
        }

        /**
         * @brief A transient texture the pass creates, under @p key: the
         *        frame graph allocates it for the frames the pass runs and
         *        hands it to the pass (@ref transient_pool::texture, through
         *        @c frame_context::transients); the pass publishes it under
         *        @p key itself when it produces it, and the passes after it
         *        read it as any other resource. It lives from the pass to
         *        the last pass that reads this version of @p key: up to,
         *        not including, the next pass that writes @p key without
         *        reading it. @p state is the state the pass first uses the
         *        published value in, as for @ref write.
         */
        template<typename T>
        void create(const resource_key<T>& key,
                    const transient_texture_desc& desc,
                    gpu::resource_state state = gpu::resource_state::render_target)
        {
            add(key.name, resource_access::write, state, &lookup_textures<T>);
            m_uses.back().transient = true;
            m_uses.back().transient_desc = desc;
        }

        /**
         * @brief A transient texture the pass creates under @p name and
         *        uses only itself (a pass's intermediate target): it lives
         *        for the pass alone, unless a later pass declares it.
         */
        void create(std::string_view name, const transient_texture_desc& desc)
        {
            add(name, resource_access::write, gpu::resource_state::undefined, nullptr);
            m_uses.back().transient = true;
            m_uses.back().transient_desc = desc;
        }

        /**
         * @brief Marks the pass as having effects outside the declared
         *        resources (a readback, a capture), so the frame graph
         *        never culls it.
         */
        void side_effects() noexcept
        {
            m_side_effects = true;
        }

        /// Whether the pass declared @ref side_effects.
        bool has_side_effects() const noexcept
        {
            return m_side_effects;
        }

        /**
         * @brief Marks the pass as able to run on the async compute queue:
         *        it records compute passes, copies and fills only, never a
         *        render pass. The frame graph schedules it there when no
         *        pass before it in the frame produces what it reads (see
         *        frame_graph.hpp); otherwise it records in place.
         */
        void async_compute() noexcept
        {
            m_async_compute = true;
        }

        /// Whether the pass declared @ref async_compute.
        bool is_async_compute() const noexcept
        {
            return m_async_compute;
        }

        /// Every declared use, in declaration order.
        const std::vector<resource_use>& uses() const noexcept
        {
            return m_uses;
        }

        /// Whether the pass declared @p resource at all (any read, or a write).
        bool declares(std::string_view resource) const noexcept;

        /// Whether the pass declared @p resource as a write.
        bool declares_write(std::string_view resource) const noexcept;

    private:
        void add(std::string_view resource, resource_access access, gpu::resource_state state, texture_lookup textures)
        {
            m_uses.push_back({std::string{resource}, access, state, textures, false, {}});
        }

        std::vector<resource_use> m_uses;
        bool m_side_effects{false};
        bool m_async_compute{false};
    };

    /**
     * @brief The frame's named resources: what the renderer and the passes
     *        publish for the passes after them.
     *
     * The renderer owns the store and hands it to every pass through
     * @c frame_context::resources. At the top of each frame it clears the
     * store and publishes what it owns (the swapchain, the off-screen
     * targets, the colour-grading table); then every pass publishes what
     * it produces from its @c pass::prepare, in list order. A name holds
     * one value at a time: a pass that republishes a name (motion blur
     * handing on its blurred copy of the scene colour) gives the passes
     * after it a new version, while the passes before it keep the one they
     * looked up. So a pass looks up, in its own @c prepare, what the
     * passes before it produced and keeps what its @c record needs; once
     * every pass has prepared, the store no longer changes, and a lookup
     * from @c record sees each name's last value — which is how a pass
     * reaches something a later pass prepares (the depth pre-pass, the
     * scene pass's draw list).
     *
     * Values are copied in and live until the next @ref clear; a lookup
     * returns a pointer that stays valid until then. Nothing is allocated
     * per frame once each name has been published once. Main-thread only.
     */
    class ALPHA_API resource_store
    {
    public:
        resource_store() = default;
        ~resource_store() = default;

        resource_store(const resource_store&) = delete;
        resource_store& operator=(const resource_store&) = delete;

        /**
         * @brief Publishes @p value under @p key until the next @ref clear,
         *        replacing what the name held.
         *
         * A name keeps the type it was first published with; publishing
         * another type under it is a programming error, which asserts in
         * debug builds and is logged and ignored otherwise.
         */
        template<typename T>
        void publish(const resource_key<T>& key, const T& value)
        {
            if (void* storage = publish_slot(key.name, typeid(T), sizeof(T)); storage != nullptr)
            {
                ::new (storage) T(value);
            }
        }

        /// The value published under @p key since the last @ref clear, or null when none was.
        template<typename T>
        const T* find(const resource_key<T>& key) const
        {
            const void* storage = find_slot(key.name, typeid(T));
            return storage != nullptr ? std::launder(static_cast<const T*>(storage)) : nullptr;
        }

        /// The value published under @p key, or a value-initialised @c T (an invalid handle) when none was.
        template<typename T>
        T get(const resource_key<T>& key) const
        {
            const T* value = find(key);
            return value != nullptr ? *value : T{};
        }

        /**
         * @brief Forgets every published value, keeping the storage.
         *
         * The renderer clears the store at the top of every frame, and
         * whenever what it holds may have gone stale between frames (a
         * resize recreated the targets, a pass left the list).
         */
        void clear() noexcept;

        /**
         * @brief Names the pass whose publishes and lookups follow, and what
         *        it declared, or null for none.
         *
         * The pass list sets it around every pass's @c prepare and
         * @c record. In tools builds a publish under a name the pass did
         * not declare as a write, or a lookup of a name it did not declare
         * at all, is reported as an error, once per pass and name, so a
         * declaration cannot drift from what the pass does. The renderer's
         * own publishes run with none set. Release builds keep nothing.
         */
        void set_declared_access(const char* pass_name, const pass_io_builder* declared) noexcept
        {
#if defined(ALPHAENGINE_TOOLS)
            m_pass_name = pass_name;
            m_declared = declared;
#else
            (void)pass_name;
            (void)declared;
#endif
        }

    private:
        // One name's value: its type (fixed by the first publish; by key,
        // since an engine pass and a game module's pass name the same type
        // from different binaries), its storage, and the clear generation it
        // was last published in.
        struct slot
        {
            core::type_key type;
            std::size_t size{0};
            std::unique_ptr<std::byte[]> storage;
            uint64_t generation{0};
        };

        // Heterogeneous lookup, so a lookup by key allocates nothing.
        struct name_hash
        {
            using is_transparent = void;

            std::size_t operator()(std::string_view name) const noexcept
            {
                return std::hash<std::string_view>{}(name);
            }
        };

        // Storage for publishing @p name as a @p type of @p size bytes,
        // stamped as published this generation; null on a type mismatch.
        void* publish_slot(std::string_view name, const std::type_info& type, std::size_t size);

        // Storage of @p name when it was published this generation as a
        // @p type; null otherwise.
        const void* find_slot(std::string_view name, const std::type_info& type) const;

#if defined(ALPHAENGINE_TOOLS)
        // Reports, once per pass and name, an access the current pass did
        // not declare.
        void check_access(std::string_view name, bool publishing) const;

        const char* m_pass_name{nullptr};
        const pass_io_builder* m_declared{nullptr};
        mutable std::unordered_set<std::string> m_reported;
#endif

        std::unordered_map<std::string, slot, name_hash, std::equal_to<>> m_slots;

        // Bumped by clear(): a slot holds a value only while its
        // generation matches.
        uint64_t m_generation{1};
    };

    template<typename T>
    void lookup_textures(const resource_store& store, std::string_view name, std::vector<gpu::texture>& out)
    {
        if (const T* value = store.find(resource_key<T>{name}); value != nullptr)
        {
            graph_textures<T>::append(*value, out);
        }
    }
} // namespace rendering_engine
