# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The UI module: the widgets a runtime::ui_element_component draws (panel,
# label), the layout rect that places them and the sprite batch they queue
# their quads on, the UI documents a tree of widgets is saved as and the
# stylesheets that style them and the flex and grid layout that places
# them, all
# in namespace rendering_engine::ui.
target_sources(alpha_render PRIVATE
    document.cpp
    document.hpp
    element.cpp
    element.hpp
    flex_layout.cpp
    flex_layout.hpp
    gradient.cpp
    gradient.hpp
    label.cpp
    label.hpp
    layout_rect.cpp
    layout_rect.hpp
    mask.cpp
    mask.hpp
    panel.cpp
    panel.hpp
    rich_text.cpp
    rich_text.hpp
    shadow.cpp
    shadow.hpp
    shape.cpp
    shape.hpp
    sprite_batch.cpp
    sprite_batch.hpp
    stylesheet.cpp
    stylesheet.hpp
    text_edit.cpp
    text_edit.hpp
    transitions.cpp
    transitions.hpp
    ui_animation.cpp
    ui_animation.hpp
    ui_settings.hpp
    widget_transform.cpp
    widget_transform.hpp
    widgets.cpp
    widgets.hpp
)
