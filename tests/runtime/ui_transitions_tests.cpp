// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <utility>

#include <core/string_id.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/stylesheet.hpp>
#include <rendering_engine/ui/transitions.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/ui_instance.hpp>

// A document's transitions, run as the runtime runs them: a state change starts one, the document's tick moves it on
// real time and its restyle shows each step. A scene of no engine, so the widgets have no elements; the styles and
// rects they would be given are the document's.

namespace
{
    namespace ui = rendering_engine::ui;

    const char* const document_text = R"({ "format": "alphaengine.ui", "version": 2,
        "rules": ".card { opacity: 1; transition: opacity 1s linear, transform 1s linear; } .card:hover { opacity: 0.5; translate: 40px 0; }",
        "widgets": [
            { "name": "card", "type": "panel", "position": [100, 100], "size": [200, 100], "classes": ["card"],
              "children": [ { "name": "inner", "type": "panel", "position": [10, 10], "size": [20, 20] } ] } ] })";

    struct fixture
    {
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::ui_instance instance;

        fixture()
        {
            scenes.init();
            std::string error;
            std::optional<ui::document> doc = ui::parse_document(document_text, error);
            INFO(error);
            REQUIRE(doc.has_value());
            runtime::scene& scene = scenes.persistent_scene();
            runtime::node& holder = scene.create_node(core::string_id{"ui"});
            instance = runtime::instantiate_ui(scene, &holder, *doc);
        }

        ~fixture()
        {
            scenes.quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;
        fixture(fixture&&) = delete;
        fixture& operator=(fixture&&) = delete;

        runtime::ui_document_state::widget_entry& entry(std::string_view name) const
        {
            runtime::ui_document_state::widget_entry* found = instance.document->find(name);
            REQUIRE(found != nullptr);
            return *found;
        }

        void frame(float seconds) const
        {
            instance.document->tick(seconds);
            instance.document->restyle(nullptr);
        }
    };
} // namespace

TEST_CASE("ui transitions: a state change eases a widget's style and transform on the document's clock")
{
    fixture f;
    runtime::ui_document_state::widget_entry& card = f.entry("card");
    const float x = card.rect.position.x;
    const float inner_x = f.entry("inner").rect.position.x;
    CHECK(card.style.opacity == 1.0f);

    // Instantiation itself starts nothing: the first style is shown at once.
    CHECK((card.transitions == nullptr || !card.transitions->active()));

    f.instance.set_state("card", ui::widget_state::hover, true);
    f.instance.document->restyle(nullptr);
    CHECK(card.style.opacity == doctest::Approx(1.0f));
    CHECK(card.target.opacity == doctest::Approx(0.5f));

    f.frame(0.5f);
    CHECK(card.style.opacity == doctest::Approx(0.75f));
    CHECK(card.style.effective_opacity == doctest::Approx(0.75f));
    // The translation moves the card and the widget in it alike, outside the layout.
    CHECK(card.rect.position.x == doctest::Approx(x + 20.0f));
    CHECK(f.entry("inner").rect.position.x - inner_x == doctest::Approx(20.0f));
    CHECK(f.entry("inner").style.effective_opacity == doctest::Approx(0.75f));

    // The pointer leaves half way: the card eases back from where it is, in the half second it had run.
    f.instance.set_state("card", ui::widget_state::hover, false);
    f.instance.document->restyle(nullptr);
    CHECK(card.style.opacity == doctest::Approx(0.75f));
    f.frame(0.25f);
    CHECK(card.style.opacity == doctest::Approx(0.875f));
    f.frame(0.25f);
    CHECK(card.style.opacity == 1.0f);
    CHECK(card.rect.position.x == doctest::Approx(x));
    CHECK_FALSE(f.instance.document->animating);
}
