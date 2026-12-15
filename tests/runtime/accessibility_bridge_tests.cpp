// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <core/math/vec2.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <runtime/accessibility_bridge.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/ui_instance.hpp>
#include <runtime/ui_pointer.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace ui = rendering_engine::ui;
    using runtime::accessibility_action;
    using runtime::accessibility_action_kind;
    using runtime::accessibility_node;
    using runtime::accessibility_politeness;
    using runtime::accessibility_update;

    const char* const settings_document = R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
        { "name": "title", "type": "label", "text": "Settings", "position": [10, 10] },
        { "name": "play", "type": "button", "text": "Play", "position": [10, 40], "size": [120, 40] },
        { "name": "sound", "type": "toggle", "text": "Sound", "value": 1, "position": [10, 90], "size": [150, 30] },
        { "name": "volume", "type": "slider", "min": 0, "max": 10, "step": 1, "value": 5,
          "accessible_name": "Volume", "position": [10, 130], "size": [200, 20] },
        { "name": "quality", "type": "dropdown", "value": 0, "accessible_name": "Quality",
          "position": [10, 160], "size": [160, 30],
          "children": [ { "name": "low", "type": "label", "text": "Low" },
                        { "name": "high", "type": "label", "text": "High" } ] }
        ] })";

    // A bridge that keeps what it is told and hands back the actions a test queues.
    class recording_bridge final : public runtime::accessibility_bridge
    {
    public:
        void update(const accessibility_update& update) override
        {
            updates.push_back(update);
        }

        void announce(std::string_view text, accessibility_politeness politeness) override
        {
            announcements.emplace_back(std::string{text}, politeness);
        }

        void take_actions(std::vector<accessibility_action>& out) override
        {
            out.insert(out.end(), queued.begin(), queued.end());
            queued.clear();
        }

        std::vector<accessibility_update> updates;
        std::vector<std::pair<std::string, accessibility_politeness>> announcements;
        std::vector<accessibility_action> queued;
    };

    // A document instantiated in a scene of no engine, and the service over its scenes with one recording bridge.
    struct fixture
    {
        rendering_engine::gpu::backend::null::null_device device;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::ui_instance instance;
        runtime::ui_pointer pointer;
        runtime::accessibility_service service;
        std::shared_ptr<recording_bridge> bridge = std::make_shared<recording_bridge>();

        explicit fixture(const char* text = settings_document)
        {
            scenes.init();
            runtime::scene& scene = scenes.persistent_scene();
            runtime::node& holder = scene.create_node(core::string_id{"menu"});
            std::string error;
            std::optional<ui::document> doc = ui::parse_document(text, error);
            REQUIRE_MESSAGE(doc.has_value(), error);
            instance = runtime::instantiate_ui(scene, &holder, *doc);
            // The controls drawn as panels, as an engine that draws makes them, so the pointer can focus them.
            for (const runtime::ui_document_state::widget_entry& entry : instance.document->widgets)
            {
                if (entry.kind == ui::widget_kind::label || entry.kind == ui::widget_kind::group)
                {
                    continue;
                }
                auto panel = std::make_unique<ui::panel>(device, nullptr, core::math::vec2{0.0f, 0.0f});
                panel->set_rect(entry.rect);
                entry.node.get()->add_component(runtime::ui_element_component{std::move(panel)});
            }
            instance.document->restyle(nullptr, true);
            service.add_bridge(bridge);
        }

        ~fixture()
        {
            scenes.quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;

        // One frame: the documents restyled as the render extraction does, then the service's update.
        void frame()
        {
            instance.document->restyle(nullptr);
            service.update(scenes, nullptr, nullptr, &pointer);
        }

        std::uint64_t id_of(std::string_view widget) const
        {
            const accessibility_node* node = service.tree().find_widget(widget);
            REQUIRE_MESSAGE(node != nullptr, std::string{widget});
            return node->id;
        }
    };

    std::vector<std::string> widgets_of(const std::vector<runtime::accessibility_update_node>& nodes)
    {
        std::vector<std::string> out;
        for (const runtime::accessibility_update_node& entry : nodes)
        {
            out.push_back(entry.node.widget);
        }
        return out;
    }

    // What a bridge knows of the tree from its updates alone: each node by id, with its parent's and children's ids,
    // and the roots.
    struct mirror
    {
        std::map<std::uint64_t, runtime::accessibility_update_node> nodes;
        std::vector<std::uint64_t> roots;

        void apply(const accessibility_update& update)
        {
            for (const std::uint64_t id : update.removed)
            {
                nodes.erase(id);
            }
            for (const auto* list : {&update.added, &update.changed})
            {
                for (const runtime::accessibility_update_node& entry : *list)
                {
                    nodes[entry.node.id] = entry;
                }
            }
            if (update.roots_changed)
            {
                roots = update.roots;
            }
        }

        // The tree's structure as its ids, every node's line "<id> <name> <- <parent>: <children>", and the roots.
        static std::string
        structure_of(const std::map<std::uint64_t, std::pair<std::uint64_t, std::vector<std::uint64_t>>>& by_id,
                     const std::map<std::uint64_t, std::string>& names,
                     const std::vector<std::uint64_t>& roots)
        {
            std::string out;
            for (const auto& [id, place] : by_id)
            {
                out += std::to_string(id) + " " + names.at(id) + " <- " + std::to_string(place.first) + ":";
                for (const std::uint64_t child : place.second)
                {
                    out += " " + std::to_string(child);
                }
                out += "\n";
            }
            out += "roots:";
            for (const std::uint64_t root : roots)
            {
                out += " " + std::to_string(root);
            }
            return out;
        }

        std::string structure() const
        {
            std::map<std::uint64_t, std::pair<std::uint64_t, std::vector<std::uint64_t>>> by_id;
            std::map<std::uint64_t, std::string> names;
            for (const auto& [id, entry] : nodes)
            {
                by_id[id] = {entry.parent, entry.children};
                names[id] = entry.node.name;
            }
            return structure_of(by_id, names, roots);
        }

        static std::string structure(const runtime::accessibility_tree& tree)
        {
            std::map<std::uint64_t, std::pair<std::uint64_t, std::vector<std::uint64_t>>> by_id;
            std::map<std::uint64_t, std::string> names;
            for (const accessibility_node& node : tree.nodes)
            {
                std::vector<std::uint64_t> children;
                for (const std::size_t child : node.children)
                {
                    children.push_back(tree.nodes[child].id);
                }
                by_id[node.id] = {node.parent < tree.nodes.size() ? tree.nodes[node.parent].id : 0, children};
                names[node.id] = node.name;
            }
            std::vector<std::uint64_t> roots;
            for (const std::size_t root : tree.roots)
            {
                roots.push_back(tree.nodes[root].id);
            }
            return structure_of(by_id, names, roots);
        }
    };

    // A tree of a list (id 1) of rows by id, in order, each row named after its id.
    runtime::accessibility_tree list_tree(const std::vector<std::uint64_t>& rows)
    {
        runtime::accessibility_tree tree;
        accessibility_node list;
        list.id = 1;
        list.role = runtime::accessibility_role::list;
        list.name = "Saves";
        tree.nodes.push_back(list);
        tree.roots.push_back(0);
        for (const std::uint64_t id : rows)
        {
            accessibility_node row;
            row.id = id;
            row.role = runtime::accessibility_role::list_item;
            row.name = "Slot " + std::to_string(id);
            row.parent = 0;
            tree.nodes[0].children.push_back(tree.nodes.size());
            tree.nodes.push_back(row);
        }
        return tree;
    }
} // namespace

TEST_CASE(
    "accessibility bridge: a bridge rebuilds the tree's structure from its updates alone as rows come, go and move")
{
    mirror reader;
    runtime::accessibility_tree shown;
    for (const std::vector<std::uint64_t>& rows :
         std::vector<std::vector<std::uint64_t>>{{10, 20, 30}, {10, 20, 30, 40}, {10, 30, 40}, {40, 30, 10}, {}})
    {
        const runtime::accessibility_tree next = list_tree(rows);
        const accessibility_update update = runtime::diff_accessibility_trees(shown, next);
        reader.apply(update);
        CHECK(reader.structure() == mirror::structure(next));
        shown = next;
    }

    // A row added is an added node under the list, which itself changes by its children; one reordered changes only
    // the list.
    const accessibility_update added = runtime::diff_accessibility_trees(list_tree({10, 20}), list_tree({10, 20, 30}));
    REQUIRE(added.added.size() == 1);
    CHECK(added.added[0].parent == 1);
    REQUIRE(added.changed.size() == 1);
    CHECK(added.changed[0].children == std::vector<std::uint64_t>{10, 20, 30});
    CHECK_FALSE(added.roots_changed);
    const accessibility_update moved = runtime::diff_accessibility_trees(list_tree({10, 20}), list_tree({20, 10}));
    CHECK(moved.added.empty());
    CHECK(moved.removed.empty());
    REQUIRE(moved.changed.size() == 1);
    CHECK(moved.changed[0].node.id == 1);
}

TEST_CASE("accessibility bridge: a bridge's mirror of the tree follows a list view's rows as the service tells it")
{
    fixture test{R"({ "format": "alphaengine.ui", "version": 2, "widgets": [
        { "name": "saves", "type": "list_view", "items": 2, "position": [10, 10], "size": [200, 300],
          "children": [ { "name": "slot", "type": "panel", "size": [200, 30],
                          "children": [ { "name": "title", "type": "label", "text": "Slot" },
                                        { "name": "load", "type": "button", "text": "Load",
                                          "position": [120, 0], "size": [60, 24] } ] } ] }
        ] })"};
    mirror reader;
    const auto follow = [&]()
    {
        const std::size_t seen = test.bridge->updates.size();
        test.frame();
        for (std::size_t index = seen; index < test.bridge->updates.size(); ++index)
        {
            reader.apply(test.bridge->updates[index]);
        }
        CHECK(reader.structure() == mirror::structure(test.service.tree()));
    };
    follow();
    for (const int items : {3, 5, 1, 0})
    {
        CHECK(test.instance.set_items("saves", items));
        follow();
    }
}

TEST_CASE("accessibility bridge: a bridge gets the whole tree first, then what changed, and nothing while nothing does")
{
    fixture test;
    test.frame();
    REQUIRE(test.bridge->updates.size() == 1);
    const accessibility_update& first = test.bridge->updates[0];
    CHECK(widgets_of(first.added) == std::vector<std::string>{"title", "play", "sound", "volume", "quality"});
    CHECK(first.changed.empty());
    CHECK(first.removed.empty());
    CHECK(first.focused == 0);
    CHECK_FALSE(first.focus_moved);

    test.frame();
    CHECK(test.bridge->updates.size() == 1);

    // A value moved is a node changed; a widget hidden is a node removed.
    test.instance.set_value("volume", 8.0f);
    test.instance.find("title")->set_active(false);
    test.frame();
    REQUIRE(test.bridge->updates.size() == 2);
    const accessibility_update& second = test.bridge->updates[1];
    CHECK(widgets_of(second.changed) == std::vector<std::string>{"volume"});
    CHECK(second.changed[0].node.value == "8");
    REQUIRE(second.removed.size() == 1);
    CHECK(second.added.empty());
    CHECK(second.revision == test.service.tree().revision);

    // A bridge added later starts from the whole tree as it is.
    auto late = std::make_shared<recording_bridge>();
    test.service.add_bridge(late);
    test.frame();
    REQUIRE(late->updates.size() == 1);
    CHECK(widgets_of(late->updates[0].added) == std::vector<std::string>{"play", "sound", "volume", "quality"});
    CHECK(test.bridge->updates.size() == 2);
}

TEST_CASE(
    "accessibility bridge: a move of the focus is told and announced with the node's name, role, value and states")
{
    fixture test;
    test.frame();
    test.instance.set_state("volume", ui::widget_state::focus, true);
    test.frame();
    REQUIRE(test.bridge->updates.size() == 2);
    CHECK(test.bridge->updates[1].focus_moved);
    CHECK(test.bridge->updates[1].focused == test.id_of("volume"));
    REQUIRE(test.bridge->announcements.size() == 1);
    CHECK(test.bridge->announcements[0].first == "Volume, slider, 5");
    CHECK(test.bridge->announcements[0].second == accessibility_politeness::polite);

    test.instance.set_state("volume", ui::widget_state::focus, false);
    test.instance.set_state("sound", ui::widget_state::focus, true);
    test.frame();
    REQUIRE(test.bridge->announcements.size() == 2);
    CHECK(test.bridge->announcements[1].first == "Sound, checkbox, checked");

    // Losing the focus is told, and announced by nothing.
    test.instance.set_state("sound", ui::widget_state::focus, false);
    test.frame();
    CHECK(test.bridge->updates.back().focus_moved);
    CHECK(test.bridge->updates.back().focused == 0);
    CHECK(test.bridge->announcements.size() == 2);

    accessibility_node disabled;
    disabled.role = runtime::accessibility_role::button;
    disabled.name = "Play";
    disabled.disabled = true;
    CHECK(runtime::describe_accessibility_node(disabled) == "Play, button, disabled");
}

TEST_CASE("accessibility bridge: an anchored document that is hidden tells a reader nothing")
{
    fixture test;
    test.frame();
    CHECK_FALSE(test.service.tree().nodes.empty());
    runtime::ui_anchor_target anchor;
    anchor.shown = false;
    test.instance.document->anchor = anchor;
    test.frame();
    CHECK(test.service.tree().nodes.empty());
    REQUIRE_FALSE(test.bridge->updates.empty());
    CHECK(test.bridge->updates.back().removed.size() == 5);
    test.instance.document->anchor->shown = true;
    test.frame();
    CHECK(test.service.tree().nodes.size() == 5);
    CHECK(test.bridge->updates.back().added.size() == 5);
}

TEST_CASE("accessibility bridge: a bridge's call may announce, add a bridge and remove one")
{
    // A bridge that, on its first update, announces, adds a bridge and removes another.
    class busy_bridge final : public runtime::accessibility_bridge
    {
    public:
        busy_bridge(runtime::accessibility_service& service, const runtime::accessibility_bridge* doomed)
            : m_service(service), m_doomed(doomed)
        {
        }

        void update(const accessibility_update& update) override
        {
            (void)update;
            if (added == nullptr)
            {
                m_service.announce("From inside");
                added = std::make_shared<recording_bridge>();
                m_service.add_bridge(added);
                m_service.remove_bridge(m_doomed);
            }
        }

        void announce(std::string_view text, accessibility_politeness politeness) override
        {
            (void)politeness;
            heard.emplace_back(text);
        }

        std::shared_ptr<recording_bridge> added;
        std::vector<std::string> heard;

    private:
        runtime::accessibility_service& m_service;
        const runtime::accessibility_bridge* m_doomed;
    };

    fixture test;
    auto doomed = std::make_shared<recording_bridge>();
    auto busy = std::make_shared<busy_bridge>(test.service, doomed.get());
    test.service.add_bridge(busy);
    test.service.add_bridge(doomed);
    test.frame();
    // The bridge removed after it in the walk hears nothing of that update.
    CHECK(doomed->updates.empty());
    CHECK(test.service.bridge_count() == 3);
    REQUIRE(busy->added != nullptr);
    CHECK(busy->added->updates.empty());
    CHECK(busy->heard.empty());

    // The next update: the bridge added gets the whole tree, and everyone the announcement.
    test.frame();
    REQUIRE(busy->added->updates.size() == 1);
    CHECK(busy->added->updates[0].added.size() == test.service.tree().nodes.size());
    CHECK(busy->heard == std::vector<std::string>{"From inside"});
    REQUIRE_FALSE(test.bridge->announcements.empty());
    CHECK(test.bridge->announcements.back().first == "From inside");
}

TEST_CASE("accessibility bridge: a bridge the service alone owns may remove itself from its own call")
{
    // What the bridge did, kept outside it, since it is gone once it removes itself.
    struct record
    {
        int updates{0};
        int actions_asked{0};
    };
    class leaving_bridge final : public runtime::accessibility_bridge
    {
    public:
        leaving_bridge(runtime::accessibility_service& service, record& seen) : m_service(service), m_seen(seen) {}

        void begin_frame(std::uint64_t frame) override
        {
            (void)frame;
            m_service.announce("Leaving");
        }

        void update(const accessibility_update& update) override
        {
            (void)update;
            ++m_seen.updates;
            m_service.remove_bridge(this);
        }

        void announce(std::string_view text, accessibility_politeness politeness) override
        {
            (void)text;
            (void)politeness;
        }

        void take_actions(std::vector<accessibility_action>& out) override
        {
            (void)out;
            ++m_seen.actions_asked;
        }

    private:
        runtime::accessibility_service& m_service;
        record& m_seen;
    };

    fixture test;
    record seen;
    std::weak_ptr<leaving_bridge> watch;
    {
        auto leaving = std::make_shared<leaving_bridge>(test.service, seen);
        watch = leaving;
        test.service.add_bridge(std::move(leaving));
    }
    test.frame();
    // It ran to the end of its call, heard nothing more and is gone with the update.
    CHECK(seen.updates == 1);
    CHECK(seen.actions_asked == 0);
    CHECK(watch.expired());
    CHECK(test.service.bridge_count() == 1);
    // What it announced from begin_frame waited for the next update.
    CHECK(test.bridge->announcements.empty());
    test.frame();
    REQUIRE(test.bridge->announcements.size() == 1);
    CHECK(test.bridge->announcements[0].first == "Leaving");
}

TEST_CASE("accessibility bridge: a bridge removed and added again in one update gets the whole tree once, at the next")
{
    // A bridge that, on its first update, takes another out and puts it back.
    class juggling_bridge final : public runtime::accessibility_bridge
    {
    public:
        juggling_bridge(runtime::accessibility_service& service, std::shared_ptr<recording_bridge> other)
            : m_service(service), m_other(std::move(other))
        {
        }

        void update(const accessibility_update& update) override
        {
            (void)update;
            if (!m_done)
            {
                m_done = true;
                m_service.remove_bridge(m_other.get());
                m_service.add_bridge(m_other);
            }
        }

        void announce(std::string_view text, accessibility_politeness politeness) override
        {
            (void)text;
            (void)politeness;
        }

    private:
        runtime::accessibility_service& m_service;
        std::shared_ptr<recording_bridge> m_other;
        bool m_done{false};
    };

    fixture test;
    auto other = std::make_shared<recording_bridge>();
    test.service.add_bridge(std::make_shared<juggling_bridge>(test.service, other));
    test.service.add_bridge(other);
    test.frame();
    CHECK(other->updates.empty());
    test.frame();
    REQUIRE(other->updates.size() == 1);
    CHECK(other->updates[0].added.size() == test.service.tree().nodes.size());
    test.frame();
    CHECK(other->updates.size() == 1);
}

TEST_CASE("accessibility bridge: an announcement reaches every bridge at the next update, with its politeness")
{
    fixture test;
    test.service.announce("Saved");
    test.service.announce("Connection lost", accessibility_politeness::assertive);
    CHECK(test.bridge->announcements.empty());
    test.frame();
    REQUIRE(test.bridge->announcements.size() == 2);
    CHECK(test.bridge->announcements[0] ==
          std::pair<std::string, accessibility_politeness>{"Saved", accessibility_politeness::polite});
    CHECK(test.bridge->announcements[1] ==
          std::pair<std::string, accessibility_politeness>{"Connection lost", accessibility_politeness::assertive});
    test.frame();
    CHECK(test.bridge->announcements.size() == 2);
    CHECK(runtime::accessibility_politeness_name(accessibility_politeness::assertive) == "assertive");

    // While no update runs (a minimised window) only the latest few wait, the oldest dropped.
    const std::size_t cap = runtime::accessibility_service::max_announcements;
    for (std::size_t index = 0; index < cap + 5; ++index)
    {
        test.service.announce("tick " + std::to_string(index));
    }
    test.frame();
    REQUIRE(test.bridge->announcements.size() == 2 + cap);
    CHECK(test.bridge->announcements[2].first == "tick 5");
    CHECK(test.bridge->announcements.back().first == "tick " + std::to_string(cap + 4));

    // With no bridge an announcement is dropped, not kept for one added later.
    runtime::accessibility_service lonely;
    lonely.announce("nobody hears this");
    auto bridge = std::make_shared<recording_bridge>();
    lonely.add_bridge(bridge);
    lonely.update(test.scenes, nullptr, nullptr, nullptr);
    CHECK(bridge->announcements.empty());
}

TEST_CASE("accessibility bridge: a reader's press, focus, value and menu actions reach the widgets")
{
    fixture test;
    test.frame();
    int clicks = 0;
    test.instance.on("play", runtime::ui_event_type::click, [&clicks](const runtime::ui_event&) { ++clicks; });

    test.bridge->queued.push_back({accessibility_action_kind::press, test.id_of("play"), 0.0f});
    test.bridge->queued.push_back({accessibility_action_kind::set_value, test.id_of("volume"), 20.0f});
    test.bridge->queued.push_back({accessibility_action_kind::show_menu, test.id_of("quality"), 0.0f});
    test.bridge->queued.push_back({accessibility_action_kind::focus, test.id_of("sound"), 0.0f});
    test.bridge->queued.push_back({accessibility_action_kind::press, 12345, 0.0f});
    test.frame();
    CHECK(clicks == 1);
    CHECK(test.instance.value("volume") == 10.0f);
    CHECK((test.instance.states("sound") & ui::widget_state::focus) != 0);
    test.frame();
    const accessibility_node* quality = test.service.tree().find_widget("quality");
    REQUIRE(quality != nullptr);
    CHECK(quality->expanded);
    CHECK(test.service.tree().find_widget("quality/option_1") != nullptr);
    CHECK(test.bridge->updates.back().focused == test.id_of("sound"));

    // A step of the slider's own, each from where the one before left it, held to its range.
    test.bridge->queued.push_back({accessibility_action_kind::decrement, test.id_of("volume"), 0.0f});
    test.bridge->queued.push_back({accessibility_action_kind::decrement, test.id_of("volume"), 0.0f});
    test.bridge->queued.push_back({accessibility_action_kind::decrement, test.id_of("volume"), 0.0f});
    test.frame();
    CHECK(test.instance.value("volume") == 7.0f);
    for (int step = 0; step < 5; ++step)
    {
        test.bridge->queued.push_back({accessibility_action_kind::increment, test.id_of("volume"), 0.0f});
    }
    test.frame();
    CHECK(test.instance.value("volume") == 10.0f);

    // A disabled widget takes no action.
    test.instance.set_state("play", ui::widget_state::disabled, true);
    test.frame();
    test.bridge->queued.push_back({accessibility_action_kind::press, test.id_of("play"), 0.0f});
    test.frame();
    CHECK(clicks == 1);
}

TEST_CASE("accessibility bridge: the log bridge writes what a reader would be told, frame by frame")
{
    tests::temporary_directory directory;
    const std::filesystem::path path = directory.path() / "accessibility.log";
    fixture test;
    test.service.remove_bridge(test.bridge.get());
    CHECK(test.service.bridge_count() == 0);
    auto log = std::make_shared<runtime::accessibility_log_bridge>(path);
    REQUIRE(log->is_open());
    test.service.add_bridge(log);
    test.frame();
    test.instance.set_state("volume", ui::widget_state::focus, true);
    test.service.announce("Volume changed", accessibility_politeness::assertive);
    test.service.announce("Two\nlines");
    test.frame();

    std::ifstream input{path};
    const std::string text{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    CHECK(text.find("frame 1: add button 'Play' (play) at ") != std::string::npos);
    CHECK(text.find("frame 1: add slider 'Volume' value '5' (volume) at ") != std::string::npos);
    CHECK(text.find(" children 0\n") != std::string::npos);
    CHECK(text.find("frame 2: change slider 'Volume' value '5' (volume)") != std::string::npos);
    CHECK(text.find("frame 2: announce polite: Two lines") != std::string::npos);
    CHECK(text.find("frame 2: focus ") != std::string::npos);
    CHECK(text.find("frame 2: announce polite: Volume, slider, 5") != std::string::npos);
    CHECK(text.find("frame 2: announce assertive: Volume changed") != std::string::npos);
}
