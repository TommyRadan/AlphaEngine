// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file cluster_page_residency.hpp
 * @brief Which cluster pages of virtualized geometry are held, under a
 *        budget: the plan of loads and evictions a cluster page streamer
 *        carries out, and the table of resident groups the GPU's
 *        level-of-detail selection reads.
 *
 * A paged mesh (@c assets::mesh_data::cluster_pages) is added with its
 * pages' sizes and dependencies. Its root pages are always wanted; the
 * selection asks for others each frame (@ref cluster_page_residency::request),
 * those whose clusters it would draw finer than a resident coarser level.
 * @ref cluster_page_residency::update turns the frame's requests into loads,
 * most wanted first, of pages whose dependencies are resident, and makes
 * room for them within the budget by evicting the pages least recently
 * asked for on which no held page depends. Since a page is held only while
 * the pages it depends on are, the coarser clusters a page's clusters were
 * simplified into are always there, and the selection falls back to them
 * (@ref cluster_residency_of, @c cluster_cut_selected in passes/cluster_lod.hpp).
 */

#pragma once

#include <cstdint>
#include <limits>
#include <span>
#include <vector>

#include <assets/mesh_data.hpp>
#include <core/export.hpp>
#include <rendering_engine/passes/cluster_lod.hpp>

namespace rendering_engine
{
    /** @brief A paged mesh in a @ref cluster_page_residency. */
    using cluster_mesh_id = std::uint32_t;

    /** @brief One page of one mesh. */
    struct cluster_page_ref
    {
        cluster_mesh_id mesh{0};
        std::uint32_t page{0};

        friend bool operator==(const cluster_page_ref&, const cluster_page_ref&) = default;
    };

    /** @brief A page's place in the residency: absent, being loaded, or held. */
    enum class cluster_page_state : std::uint8_t
    {
        absent,
        loading,
        resident,
    };

    /** @brief What @ref cluster_page_residency::update decided. */
    struct cluster_page_plan
    {
        /** @brief The pages to read and upload, most wanted first; each is @c loading until @ref
         * cluster_page_residency::loaded. */
        std::vector<cluster_page_ref> loads;
        /** @brief The pages to drop; each is @c absent already. */
        std::vector<cluster_page_ref> evictions;
    };

    /** @brief What a @ref cluster_page_residency holds, for the frame statistics. */
    struct cluster_page_stats
    {
        std::uint64_t resident_bytes{0};
        std::uint64_t loading_bytes{0};
        std::uint64_t budget_bytes{0};
        std::uint32_t resident_pages{0};
        std::uint32_t loading_pages{0};
        /** @brief Pages asked for in the latest update that are not held. */
        std::uint32_t missing_pages{0};
    };

    /**
     * @brief The group table entry of a group whose page is not resident.
     */
    inline constexpr std::uint32_t cluster_group_absent = 0xffffffffu;

    /** @brief See the file comment. */
    class ALPHA_API cluster_page_residency
    {
    public:
        /** @brief Holds at most @p budget_bytes of pages (the root pages whatever it is). */
        explicit cluster_page_residency(std::uint64_t budget_bytes = 256ull << 20u,
                                        std::uint32_t max_loading = 16) noexcept
            : m_budget{budget_bytes}, m_max_loading{max_loading}
        {
        }

        /** @brief Sets the budget; pages over it are evicted at the next @ref update. */
        void set_budget(std::uint64_t budget_bytes) noexcept
        {
            m_budget = budget_bytes;
        }

        /**
         * @brief Adds a paged mesh; its root pages (those with no
         *        dependencies) are wanted from the next @ref update on.
         */
        cluster_mesh_id add_mesh(const assets::cluster_paging& paging);

        /** @brief Forgets a mesh and every page of it, held or loading. */
        void remove_mesh(cluster_mesh_id mesh);

        /**
         * @brief Asks for @p page of @p mesh this frame, with @p priority
         *        (higher first: the selection's projected error, say); its
         *        dependencies are asked for with it. Requests last until the
         *        next @ref update.
         */
        void request(cluster_mesh_id mesh, std::uint32_t page, float priority);

        /**
         * @brief Plans the frame: marks the pages asked for since the last
         *        update as used, queues loads for those it can hold, most
         *        wanted first and at most the loading limit at once, and
         *        evicts what they and the budget need.
         */
        cluster_page_plan update();

        /**
         * @brief Takes @p page as resident without a load (its payload was
         *        placed with its mesh): true when it was absent and the pages
         *        it depends on are resident.
         */
        bool adopt(cluster_page_ref page);

        /** @brief A load @ref update queued has arrived: the page is resident. */
        void loaded(cluster_page_ref page);

        /** @brief A load failed: the page is absent again, and not asked for until requested anew. */
        void failed(cluster_page_ref page);

        /** @brief Where @p page of @p mesh stands. */
        cluster_page_state state(cluster_mesh_id mesh, std::uint32_t page) const noexcept;

        /** @brief Whether @p page of @p mesh is resident. */
        bool is_resident(cluster_mesh_id mesh, std::uint32_t page) const noexcept
        {
            return state(mesh, page) == cluster_page_state::resident;
        }

        /** @brief What it holds, as of the latest @ref update. */
        const cluster_page_stats& stats() const noexcept
        {
            return m_stats;
        }

    private:
        struct page_entry
        {
            std::uint32_t size{0};
            std::vector<std::uint32_t> dependencies;
            cluster_page_state state{cluster_page_state::absent};
            // Held or loading pages that depend on this one.
            std::uint32_t dependents{0};
            std::uint64_t last_used{0};
            float priority{-std::numeric_limits<float>::infinity()};
            std::uint64_t asked{0};
            bool root{false};
        };

        struct mesh_entry
        {
            bool live{false};
            std::vector<page_entry> pages;
        };

        page_entry* find(cluster_page_ref page) noexcept;
        void ask(cluster_mesh_id mesh, std::uint32_t page, float priority);
        void hold(cluster_page_ref page, cluster_page_state state);
        void drop(cluster_page_ref page);

        std::uint64_t m_budget;
        std::uint32_t m_max_loading;
        std::uint64_t m_frame{1};
        std::uint64_t m_used{0};
        std::uint32_t m_loading{0};
        std::vector<mesh_entry> m_meshes;
        std::vector<cluster_page_ref> m_asked;
        cluster_page_stats m_stats;
    };

    /**
     * @brief Writes the table the GPU selection reads for one mesh: for each
     *        of @p paging's groups, @p page_base of its page when the page is
     *        resident in @p residency (where its geometry words start in the
     *        renderer's buffer, which @c assets::cluster_paging::geometry
     *        offsets), else @ref cluster_group_absent. @p page_base holds one
     *        entry per page; @p out is resized to the groups.
     */
    ALPHA_API void write_cluster_group_table(const assets::cluster_paging& paging,
                                             const cluster_page_residency& residency,
                                             cluster_mesh_id mesh,
                                             std::span<const std::uint32_t> page_base,
                                             std::vector<std::uint32_t>& out);

    /**
     * @brief Which of @p cluster's groups @p residency holds, as the
     *        selection's cut rule takes them (@c cluster_cut_selected): its own
     *        group's page resident, and the finer group it stands for absent
     *        (a full-level cluster stands for none), so that it is drawn in
     *        that group's place until the group is held.
     */
    ALPHA_API cluster_residency cluster_residency_of(const assets::cluster_paging& paging,
                                                     const cluster_page_residency& residency,
                                                     cluster_mesh_id mesh,
                                                     std::uint32_t cluster);
} // namespace rendering_engine
