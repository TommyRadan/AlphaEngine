// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "ai"

#include <runtime/ai/env_query.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <utility>
#include <variant>

#include <alpha/config.hpp>
#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/math/mat4.hpp>
#include <core/math/math.hpp>
#include <core/math/ray.hpp>
#include <core/math/vec4.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/debug_draw/debug_draw.hpp>
#include <runtime/ai/ai_recorder.hpp>
#include <runtime/ai/behavior_tree.hpp>
#include <runtime/ai/blackboard.hpp>
#include <runtime/ai/smart_objects.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/components/smart_object_component.hpp>
#include <runtime/components/state_tree_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#if ALPHA_WITH_PHYSICS
#include <runtime/navigation/navigation_world.hpp>
#include <runtime/physics/physics_world.hpp>
#endif

namespace runtime::ai
{
    namespace
    {
        namespace math = core::math;

        math::vec3 forward_of(const node& owner)
        {
            const math::vec4 axis =
                owner.world_matrix() *
                math::vec4{math::world_forward.x, math::world_forward.y, math::world_forward.z, 0.0f};
            const math::vec3 forward{axis.x, axis.y, axis.z};
            const float length = math::length(forward);
            return length > 1e-6f ? forward / length : math::world_forward;
        }

        query_context context_of(const node& target)
        {
            return query_context{target.world_position(), forward_of(target), target.handle()};
        }

        // Appends @p root and every node under it to @p nodes.
        [[maybe_unused]] void append_hierarchy(const node& root, std::vector<const node*>& nodes)
        {
            nodes.push_back(&root);
            for (const node* child : root.children())
            {
                append_hierarchy(*child, nodes);
            }
        }

        [[maybe_unused]] bool in_hierarchy(const node* target, std::span<const node* const> nodes)
        {
            return std::find(nodes.begin(), nodes.end(), target) != nodes.end();
        }

        struct candidate
        {
            math::dvec3 position{};
            node_handle node;
            bool alive{true};
            // One value per test, as it measured the candidate.
            std::vector<float> values;
            float score{0.0f};
        };

        // The environment queries loaded, by canonical key, while held.
        std::map<std::string, std::weak_ptr<const assets::env_query>, std::less<>>& loaded_queries()
        {
            static std::map<std::string, std::weak_ptr<const assets::env_query>, std::less<>> queries;
            return queries;
        }
    } // namespace

    struct query_system::impl
    {
        struct running_query
        {
            query_id id{0};
            std::shared_ptr<const assets::env_query> query;
            node_handle owner;
            query_callback done;
            std::map<std::string, query_context, std::less<>> contexts;
            bool generated{false};
            std::vector<candidate> candidates;
            // The test running and the candidate it reaches next.
            std::size_t test{0};
            std::size_t next{0};
            std::size_t tests_run{0};
            std::size_t updates{0};
            // Whether a test, by index, warned that its subsystem is missing.
            std::vector<bool> warned;
            bool warned_generator{false};
        };

        std::vector<running_query> queue;
        query_id next_id{1};
        int tests_per_update{default_tests_per_update};
        bool debug_draw{false};

        static const engine_services* services(const running_query& query)
        {
            const node* owner = query.owner.get();
            return owner != nullptr ? services_of(*owner) : nullptr;
        }

        // Hands the recorder of the owner's engine what @p query answered (runtime/ai/ai_recorder.hpp).
        static void record(const running_query& query, const query_result& result)
        {
            node* owner = query.owner.get();
            const engine_services* with = owner != nullptr ? services_of(*owner) : nullptr;
            if (with != nullptr && with->ai_recorder != nullptr)
            {
                with->ai_recorder->query_finished(*owner, result);
            }
        }

        static void warn_missing(running_query& query, std::size_t test, const char* what)
        {
            if (!query.warned[test])
            {
                query.warned[test] = true;
                const node* owner = query.owner.get();
                LOG_WRN("environment query of '%s': its %.*s test needs %s, which there is none of; it passes every "
                        "candidate",
                        owner != nullptr ? owner->name().c_str() : "?",
                        static_cast<int>(assets::env_test_type_name(query.query->tests[test].type).size()),
                        assets::env_test_type_name(query.query->tests[test].type).data(),
                        what);
            }
        }

        static void warn_generator(running_query& query, const char* problem)
        {
            if (!query.warned_generator)
            {
                query.warned_generator = true;
                const node* owner = query.owner.get();
                LOG_WRN("environment query of '%s': its generator %s",
                        owner != nullptr ? owner->name().c_str() : "?",
                        problem);
            }
        }

        // The nodes of the generator's scenes carrying its component, in
        // hierarchy order, scene by scene.
        static void
        collect_nodes(running_query& query, const assets::env_generator& generator, const query_context& around)
        {
            const type_info* type = default_type_registry().find(generator.component);
            if (type == nullptr || type->category != type_category::component || !type->find)
            {
                warn_generator(query, "names a component no type is registered as");
                return;
            }
            node* owner = query.owner.get();
            std::vector<scene*> scenes;
            const engine_services* subsystems = services(query);
            if (subsystems != nullptr && subsystems->scenes != nullptr)
            {
                scene_manager& manager = *subsystems->scenes;
                for (std::size_t index = 0; index < manager.scene_count(); ++index)
                {
                    scene& each = manager.scene_at(index);
                    if (manager.is_enabled(each))
                    {
                        scenes.push_back(&each);
                    }
                }
            }
            else if (owner != nullptr && owner->scene() != nullptr)
            {
                scenes.push_back(owner->scene());
            }
            std::vector<node*> pending;
            for (scene* each : scenes)
            {
                pending.assign(each->root.children().rbegin(), each->root.children().rend());
                while (!pending.empty())
                {
                    node* visit = pending.back();
                    pending.pop_back();
                    if (!visit->is_effective_active() || visit->is_destroy_pending())
                    {
                        continue;
                    }
                    pending.insert(pending.end(), visit->children().rbegin(), visit->children().rend());
                    if (visit == owner || type->find(*visit) == nullptr)
                    {
                        continue;
                    }
                    const math::dvec3 position = visit->world_position();
                    if (generator.radius > 0.0f &&
                        math::length(math::vec3{position - around.position}) > generator.radius)
                    {
                        continue;
                    }
                    if (query.candidates.size() >= assets::max_env_query_candidates)
                    {
                        warn_generator(query, "finds more nodes than a query holds; it keeps the first");
                        return;
                    }
                    query.candidates.push_back(candidate{position, visit->handle()});
                }
            }
        }

        static void generate(running_query& query)
        {
            const assets::env_generator& generator = query.query->generator;
            const query_context& around = query.contexts.at(generator.around);
            const engine_services* subsystems = services(query);
#if ALPHA_WITH_PHYSICS
            const navigation::world* navmesh =
                subsystems != nullptr && subsystems->navigation != nullptr && subsystems->navigation->ready()
                    ? subsystems->navigation
                    : nullptr;
#else
            (void)subsystems;
#endif
            switch (generator.type)
            {
            case assets::env_generator_type::grid:
            {
                const int steps = static_cast<int>(std::floor(generator.extent / generator.spacing));
                for (int y = -steps; y <= steps; ++y)
                {
                    for (int x = -steps; x <= steps; ++x)
                    {
                        query.candidates.push_back(
                            candidate{around.position + math::dvec3{static_cast<double>(x) * generator.spacing,
                                                                    static_cast<double>(y) * generator.spacing,
                                                                    0.0}});
                    }
                }
                break;
            }
            case assets::env_generator_type::rings:
                for (int ring = 1; ring <= generator.rings; ++ring)
                {
                    const float radius =
                        generator.radius * static_cast<float>(ring) / static_cast<float>(generator.rings);
                    for (int point = 0; point < generator.points_per_ring; ++point)
                    {
                        const float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(point) /
                                            static_cast<float>(generator.points_per_ring);
                        query.candidates.push_back(candidate{
                            around.position +
                            math::dvec3{math::vec3{std::cos(angle) * radius, std::sin(angle) * radius, 0.0f}}});
                    }
                }
                break;
            case assets::env_generator_type::navmesh:
#if ALPHA_WITH_PHYSICS
                if (navmesh != nullptr)
                {
                    for (const math::dvec3& point :
                         navmesh->sample_points(around.position, generator.radius, generator.count, generator.seed))
                    {
                        query.candidates.push_back(candidate{point});
                    }
                    break;
                }
#endif
                warn_generator(query, "draws from a navigation mesh, which there is none of; it makes nothing");
                break;
            case assets::env_generator_type::nodes:
                collect_nodes(query, generator, around);
                break;
            case assets::env_generator_type::smart_objects:
                if (subsystems != nullptr && subsystems->smart_objects != nullptr)
                {
                    smart_object_filter filter;
                    filter.action = generator.action;
                    filter.tags = split_names(generator.tags);
                    filter.center = around.position;
                    filter.radius = generator.radius;
                    filter.max_results = assets::max_env_query_candidates;
                    for (const smart_object_slot_ref& slot : subsystems->smart_objects->find(filter))
                    {
                        query.candidates.push_back(candidate{slot.position, slot.slot});
                    }
                    break;
                }
                warn_generator(query, "finds smart objects, which there is no subsystem for; it makes nothing");
                break;
            }
            if (generator.project_to_navmesh && (generator.type == assets::env_generator_type::grid ||
                                                 generator.type == assets::env_generator_type::rings))
            {
#if ALPHA_WITH_PHYSICS
                if (navmesh != nullptr)
                {
                    std::erase_if(query.candidates,
                                  [navmesh](candidate& each)
                                  {
                                      const std::optional<math::dvec3> snapped = navmesh->nearest_point(each.position);
                                      if (snapped.has_value())
                                      {
                                          each.position = *snapped;
                                      }
                                      return !snapped.has_value();
                                  });
                }
                else
#endif
                {
                    warn_generator(query,
                                   "projects onto a navigation mesh, which there is none of; it keeps its points");
                }
            }
            for (candidate& each : query.candidates)
            {
                each.values.assign(query.query->tests.size(), 0.0f);
            }
            query.generated = true;
        }

        // What @p test measures of @p subject; @c std::nullopt when the test
        // drops it whatever its filter (a path test that cannot reach it).
        static std::optional<float> measure(running_query& query, std::size_t index, const candidate& subject)
        {
            const assets::env_test& test = query.query->tests[index];
            const query_context& from = query.contexts.at(test.context);
            [[maybe_unused]] const engine_services* subsystems = services(query);
            switch (test.type)
            {
            case assets::env_test_type::distance:
                return math::length(math::vec3{subject.position - from.position});
            case assets::env_test_type::direction:
            {
                const math::vec3 offset{subject.position - from.position};
                const float length = math::length(offset);
                math::vec3 reference = from.forward;
                if (!test.toward.empty())
                {
                    const math::vec3 way{query.contexts.at(test.toward).position - from.position};
                    const float way_length = math::length(way);
                    reference = way_length > 1e-6f ? way / way_length : from.forward;
                }
                return length > 1e-6f ? math::dot(offset / length, reference) : 1.0f;
            }
            case assets::env_test_type::path:
#if ALPHA_WITH_PHYSICS
                if (subsystems != nullptr && subsystems->navigation != nullptr && subsystems->navigation->ready())
                {
                    // A candidate on a streamed world's ground that is not loaded
                    // fails: its path's length beyond the loaded tiles is only
                    // the straight lines between the coarse graph's portals.
                    const navigation::path_result planned =
                        subsystems->navigation->plan_path(from.position, subject.position);
                    const std::vector<math::dvec3>& path = planned.points;
                    if (path.empty() || planned.ends_unloaded ||
                        math::length(math::vec3{path.back() - subject.position}) > test.radius)
                    {
                        return std::nullopt;
                    }
                    float length = 0.0f;
                    for (std::size_t i = 1; i < path.size(); ++i)
                    {
                        length += math::length(math::vec3{path[i] - path[i - 1]});
                    }
                    return length;
                }
#endif
                warn_missing(query, index, "a navigation mesh");
                return 1.0f;
            case assets::env_test_type::line_of_sight:
#if ALPHA_WITH_PHYSICS
                if (subsystems != nullptr && subsystems->physics != nullptr)
                {
                    const math::dvec3 eye = from.position + math::dvec3{math::world_up * test.height};
                    const math::dvec3 aim = subject.position + math::dvec3{math::world_up * test.target_height};
                    const math::vec3 offset{aim - eye};
                    const float distance = math::length(offset);
                    if (distance < 1e-4f)
                    {
                        return 1.0f;
                    }
                    std::vector<const node*> ignore;
                    if (const node* seer = from.node.get())
                    {
                        append_hierarchy(*seer, ignore);
                    }
                    if (const node* seen = subject.node.get())
                    {
                        append_hierarchy(*seen, ignore);
                    }
                    const std::optional<physics::raycast_hit> hit = subsystems->physics->raycast(
                        math::dray{eye, offset / distance}, distance, false, physics::world::all_layers, ignore);
                    return hit.has_value() && hit->distance < distance - 0.01f ? 0.0f : 1.0f;
                }
#endif
                warn_missing(query, index, "a physics world");
                return 1.0f;
            case assets::env_test_type::overlap:
#if ALPHA_WITH_PHYSICS
                if (subsystems != nullptr && subsystems->physics != nullptr)
                {
                    std::vector<const node*> ignore;
                    if (const node* owner = query.owner.get())
                    {
                        append_hierarchy(*owner, ignore);
                    }
                    if (const node* subject_node = subject.node.get())
                    {
                        append_hierarchy(*subject_node, ignore);
                    }
                    for (const node* touched : subsystems->physics->overlap_sphere(
                             subject.position + math::dvec3{math::world_up * test.height}, test.radius))
                    {
                        if (!in_hierarchy(touched, ignore))
                        {
                            return 1.0f;
                        }
                    }
                    return 0.0f;
                }
#endif
                warn_missing(query, index, "a physics world");
                return 1.0f;
            }
            return 1.0f;
        }

        static bool passes(const assets::env_test& test, float value)
        {
            if (!test.filter.has_value())
            {
                return true;
            }
            const assets::env_filter& filter = *test.filter;
            if (assets::is_boolean_test(test.type))
            {
                return (value > 0.5f) == filter.expect;
            }
            return (!filter.min.has_value() || value >= *filter.min) &&
                   (!filter.max.has_value() || value <= *filter.max);
        }

        // Runs @p query on, spending @p budget; true once its tests are done.
        static bool step(running_query& query, int& budget)
        {
            const std::vector<assets::env_test>& tests = query.query->tests;
            while (budget > 0)
            {
                if (!query.generated)
                {
                    generate(query);
                    ++query.tests_run;
                    --budget;
                    continue;
                }
                if (query.test >= tests.size())
                {
                    return true;
                }
                if (query.next >= query.candidates.size())
                {
                    ++query.test;
                    query.next = 0;
                    continue;
                }
                candidate& subject = query.candidates[query.next++];
                if (!subject.alive)
                {
                    continue;
                }
                const std::optional<float> value = measure(query, query.test, subject);
                ++query.tests_run;
                --budget;
                subject.alive = value.has_value() && passes(tests[query.test], *value);
                subject.values[query.test] = value.value_or(0.0f);
            }
            return query.generated && query.test >= tests.size();
        }

        // Scores the candidates standing and gives what the query answers.
        static query_result finish(running_query& query)
        {
            const std::vector<assets::env_test>& tests = query.query->tests;
            for (std::size_t index = 0; index < tests.size(); ++index)
            {
                if (!tests[index].score.has_value())
                {
                    continue;
                }
                const assets::env_score& score = *tests[index].score;
                float low = score.min;
                float high = score.max;
                if (score.normalization == assets::env_normalization::range)
                {
                    low = std::numeric_limits<float>::max();
                    high = std::numeric_limits<float>::lowest();
                    for (const candidate& each : query.candidates)
                    {
                        if (each.alive)
                        {
                            low = std::min(low, each.values[index]);
                            high = std::max(high, each.values[index]);
                        }
                    }
                }
                for (candidate& each : query.candidates)
                {
                    if (!each.alive)
                    {
                        continue;
                    }
                    // Values equal to within rounding score in full, whichever way the test prefers.
                    float normalized = 1.0f;
                    if (high - low > 1e-5f * std::max(1.0f, std::abs(high)))
                    {
                        normalized = std::clamp((each.values[index] - low) / (high - low), 0.0f, 1.0f);
                        normalized = score.prefer_low ? 1.0f - normalized : normalized;
                    }
                    each.score += score.weight * normalized;
                }
            }
            query_result result;
            result.candidates = query.candidates.size();
            result.tests_run = query.tests_run;
            result.updates = query.updates;
            for (const candidate& each : query.candidates)
            {
                if (each.alive)
                {
                    result.items.push_back(query_item{each.position, each.node, each.score});
                }
            }
            std::stable_sort(result.items.begin(),
                             result.items.end(),
                             [](const query_item& a, const query_item& b) { return a.score > b.score; });
            const std::size_t keep = !query.query->sorted           ? 1
                                     : query.query->max_results > 0 ? query.query->max_results
                                                                    : result.items.size();
            if (result.items.size() > keep)
            {
                result.items.resize(keep);
            }
            return result;
        }

        void draw(const running_query& query, const query_result& result) const
        {
            if constexpr (rendering_engine::debug_draw::enabled)
            {
                const node* owner = query.owner.get();
                rendering_engine::render_world* world =
                    debug_draw && owner != nullptr && owner->scene() != nullptr ? owner->scene()->world() : nullptr;
                if (world == nullptr)
                {
                    return;
                }
                float low = std::numeric_limits<float>::max();
                float high = std::numeric_limits<float>::lowest();
                for (const candidate& each : query.candidates)
                {
                    if (each.alive)
                    {
                        low = std::min(low, each.score);
                        high = std::max(high, each.score);
                    }
                }
                const math::vec3 grey{0.45f, 0.45f, 0.45f};
                for (const candidate& each : query.candidates)
                {
                    const math::vec3 at{each.position + math::dvec3{math::world_up * 0.1f}};
                    if (!each.alive)
                    {
                        constexpr float size = 0.12f;
                        rendering_engine::debug_draw::line(*world,
                                                           at - math::vec3{size, size, 0.0f},
                                                           at + math::vec3{size, size, 0.0f},
                                                           grey,
                                                           debug_draw_seconds);
                        rendering_engine::debug_draw::line(*world,
                                                           at - math::vec3{size, -size, 0.0f},
                                                           at + math::vec3{size, -size, 0.0f},
                                                           grey,
                                                           debug_draw_seconds);
                        continue;
                    }
                    const float t = high > low ? (each.score - low) / (high - low) : 1.0f;
                    const math::vec3 colour =
                        math::lerp(math::vec3{1.0f, 0.15f, 0.1f}, math::vec3{0.1f, 1.0f, 0.2f}, t);
                    const bool best = !result.items.empty() && result.items.front().position == each.position &&
                                      result.items.front().node == each.node;
                    rendering_engine::debug_draw::sphere(*world, at, best ? 0.3f : 0.15f, colour, debug_draw_seconds);
                }
            }
            else
            {
                (void)query;
                (void)result;
            }
        }

        // The contexts @p request's query names, resolved now; false (warned) for one that resolves to nothing.
        static bool resolve(const query_request& request, std::map<std::string, query_context, std::less<>>& out)
        {
            const assets::env_query& query = *request.query;
            node& owner = *request.owner;
            const blackboard* board = request.board;
            if (board == nullptr)
            {
                if (behavior_tree_component* tree = owner.get_component<behavior_tree_component>())
                {
                    board = tree->board();
                }
                if (board == nullptr)
                {
                    if (state_tree_component* states = owner.get_component<state_tree_component>())
                    {
                        board = states->board();
                    }
                }
            }
            std::vector<std::string_view> names{query.generator.around};
            for (const assets::env_test& test : query.tests)
            {
                names.push_back(test.context);
                if (!test.toward.empty())
                {
                    names.push_back(test.toward);
                }
            }
            for (const std::string_view name : names)
            {
                if (out.find(name) != out.end())
                {
                    continue;
                }
                if (name == assets::env_query_querier)
                {
                    out.emplace(std::string{name}, context_of(owner));
                    continue;
                }
                if (const auto given = request.contexts.find(name); given != request.contexts.end())
                {
                    out.emplace(std::string{name}, given->second);
                    continue;
                }
                const blackboard_value* value = board != nullptr ? board->find(name) : nullptr;
                if (const math::vec3* point = value != nullptr ? std::get_if<math::vec3>(value) : nullptr)
                {
                    out.emplace(std::string{name}, query_context{math::dvec3{*point}});
                    continue;
                }
                const node_handle* handle = value != nullptr ? std::get_if<node_handle>(value) : nullptr;
                if (const node* target = handle != nullptr ? handle->get() : nullptr)
                {
                    out.emplace(std::string{name}, context_of(*target));
                    continue;
                }
                LOG_WRN("environment query of '%s': the context '%.*s' is neither given nor a position on its "
                        "blackboard; the query does not start",
                        owner.name().c_str(),
                        static_cast<int>(name.size()),
                        name.data());
                return false;
            }
            return true;
        }

        // A queued query for @p request; @c std::nullopt when it cannot start.
        std::optional<running_query> start(query_request& request)
        {
            if (request.query == nullptr || request.owner == nullptr)
            {
                return std::nullopt;
            }
            running_query made;
            if (!resolve(request, made.contexts))
            {
                return std::nullopt;
            }
            made.id = next_id++;
            made.query = std::move(request.query);
            made.owner = request.owner->handle();
            made.warned.assign(made.query->tests.size(), false);
            return made;
        }
    };

    query_system::query_system() : m_impl{std::make_unique<impl>()} {}

    query_system::~query_system() = default;

    query_id query_system::run(query_request request, query_callback done)
    {
        std::optional<impl::running_query> made = m_impl->start(request);
        if (!made.has_value())
        {
            return 0;
        }
        made->done = std::move(done);
        const query_id id = made->id;
        m_impl->queue.push_back(std::move(*made));
        return id;
    }

    query_result query_system::run_now(query_request request)
    {
        std::optional<impl::running_query> made = m_impl->start(request);
        if (!made.has_value())
        {
            return {};
        }
        int budget = std::numeric_limits<int>::max();
        impl::step(*made, budget);
        query_result result = impl::finish(*made);
        m_impl->draw(*made, result);
        impl::record(*made, result);
        return result;
    }

    bool query_system::cancel(query_id id)
    {
        const auto it = std::find_if(m_impl->queue.begin(),
                                     m_impl->queue.end(),
                                     [id](const impl::running_query& query) { return query.id == id; });
        if (id == 0 || it == m_impl->queue.end())
        {
            return false;
        }
        m_impl->queue.erase(it);
        return true;
    }

    std::size_t query_system::cancel_all()
    {
        const std::size_t count = m_impl->queue.size();
        // Moved out first: a callback's captures released here may cancel another.
        std::vector<impl::running_query> dropped = std::move(m_impl->queue);
        m_impl->queue.clear();
        dropped.clear();
        return count;
    }

    bool query_system::running(query_id id) const
    {
        return id != 0 && std::any_of(m_impl->queue.begin(),
                                      m_impl->queue.end(),
                                      [id](const impl::running_query& query) { return query.id == id; });
    }

    std::size_t query_system::active() const noexcept
    {
        return m_impl->queue.size();
    }

    void query_system::update()
    {
        impl& self = *m_impl;
        // The queries whose owners are gone go without a word.
        std::vector<impl::running_query> dropped;
        for (auto it = self.queue.begin(); it != self.queue.end();)
        {
            if (!it->owner.is_valid())
            {
                dropped.push_back(std::move(*it));
                it = self.queue.erase(it);
            }
            else
            {
                ++it;
            }
        }
        dropped.clear();

        int budget = std::max(self.tests_per_update, 1);
        std::vector<std::pair<impl::running_query, query_result>> finished;
        for (auto it = self.queue.begin(); it != self.queue.end() && budget > 0;)
        {
            ++it->updates;
            if (impl::step(*it, budget))
            {
                query_result result = impl::finish(*it);
                self.draw(*it, result);
                impl::record(*it, result);
                finished.emplace_back(std::move(*it), std::move(result));
                it = self.queue.erase(it);
            }
            else
            {
                ++it;
            }
        }
        // Called once the queue is settled: a callback may start or cancel queries.
        for (auto& [query, result] : finished)
        {
            if (query.done)
            {
                query.done(result);
            }
        }
    }

    void query_system::set_tests_per_update(int tests) noexcept
    {
        m_impl->tests_per_update = std::max(tests, 1);
    }

    int query_system::tests_per_update() const noexcept
    {
        return m_impl->tests_per_update;
    }

    void query_system::set_debug_draw(bool enabled) noexcept
    {
        m_impl->debug_draw = enabled;
    }

    bool query_system::debug_draw() const noexcept
    {
        return m_impl->debug_draw;
    }

    std::shared_ptr<const assets::env_query>
    load_env_query(std::string_view reference, const assets::asset_database* database, std::string* error)
    {
        const auto fail = [error](std::string message) -> std::shared_ptr<const assets::env_query>
        {
            if (error != nullptr)
            {
                *error = std::move(message);
            }
            return nullptr;
        };
        std::string path{reference};
        if (const std::optional<core::guid> id = core::guid::parse(reference))
        {
            const std::optional<std::string> found = database != nullptr ? database->path_of(*id) : std::nullopt;
            if (!found.has_value())
            {
                return fail(database == nullptr ? "no asset database to look up " + id->to_string() + " in"
                                                : "the asset database has no asset " + id->to_string());
            }
            path = *found;
        }
        const core::vfs& files = core::default_vfs();
        const std::filesystem::path file = core::os::utf8_path(path);
        std::string key = files.canonical_key(file);
        auto& loaded = loaded_queries();
        if (const auto it = loaded.find(key); it != loaded.end())
        {
            if (std::shared_ptr<const assets::env_query> held = it->second.lock())
            {
                return held;
            }
        }
        std::string text;
        std::string problem;
        if (!files.read_text_file(file, text, &problem))
        {
            return fail("cannot read " + path + ": " + problem);
        }
        std::optional<assets::env_query> query = assets::parse_env_query(text, path, &problem);
        if (!query.has_value())
        {
            return fail(path + " is not an environment query: " + problem);
        }
        std::erase_if(loaded, [](const auto& entry) { return entry.second.expired(); });
        auto made = std::make_shared<const assets::env_query>(std::move(*query));
        loaded[std::move(key)] = made;
        return made;
    }

    namespace
    {
        // The built-in run_query task (see make_run_query_task).
        struct run_query_task final : task
        {
            // What the query answered, written by its callback.
            struct outcome
            {
                bool done{false};
                query_result result;
            };

            query_system* system{nullptr};
            query_id id{0};
            std::shared_ptr<outcome> pending;
            std::shared_ptr<const assets::env_query> query;
            std::string reference;
            bool warned{false};

            run_query_task() = default;
            run_query_task(const run_query_task&) = delete;
            run_query_task& operator=(const run_query_task&) = delete;
            run_query_task(run_query_task&&) = delete;
            run_query_task& operator=(run_query_task&&) = delete;

            ~run_query_task() override
            {
                cancel();
            }

            void cancel()
            {
                if (system != nullptr && id != 0)
                {
                    system->cancel(id);
                }
                id = 0;
            }

            status give_up(task_context& context, const std::string& why)
            {
                if (!warned)
                {
                    warned = true;
                    LOG_WRN("behaviour tree of '%s': run_query %s", context.owner.name().c_str(), why.c_str());
                }
                return status::failure;
            }

            status start(task_context& context) override
            {
                system = context.services != nullptr ? context.services->queries : nullptr;
                if (system == nullptr)
                {
                    return give_up(context, "has no query system to run on");
                }
                const std::string wanted = context.arg_string("query");
                if (wanted.empty() || context.arg_string("key").empty())
                {
                    return give_up(context, "needs a 'query' and a 'key' argument");
                }
                if (query == nullptr || wanted != reference)
                {
                    std::string error;
                    query = load_env_query(wanted, context.services->asset_database, &error);
                    reference = wanted;
                    if (query == nullptr)
                    {
                        return give_up(context, "cannot load its query: " + error);
                    }
                }
                cancel();
                pending = std::make_shared<outcome>();
                query_request request;
                request.query = query;
                request.owner = &context.owner;
                request.board = &context.board;
                id = system->run(std::move(request),
                                 [held = pending](const query_result& result)
                                 {
                                     held->done = true;
                                     held->result = result;
                                 });
                return id != 0 ? status::running : status::failure;
            }

            status update(task_context& context) override
            {
                if (pending == nullptr || !pending->done)
                {
                    return pending != nullptr && system != nullptr && system->running(id) ? status::running
                                                                                          : status::failure;
                }
                id = 0;
                const std::vector<query_item>& items = pending->result.items;
                if (items.empty())
                {
                    return status::failure;
                }
                const std::string key = context.arg_string("key");
                if (items.front().node.is_valid())
                {
                    context.board.set(key, items.front().node);
                }
                else
                {
                    context.board.set(key, math::vec3{items.front().position});
                }
                return status::success;
            }

            void stop(task_context&) override
            {
                cancel();
            }
        };
    } // namespace

    std::unique_ptr<task> make_run_query_task()
    {
        return std::make_unique<run_query_task>();
    }
} // namespace runtime::ai
