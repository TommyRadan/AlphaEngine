# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The UI module: the widgets a runtime::ui_element_component draws (panel,
# label), the layout rect that places them and the sprite batch they queue
# their quads on, the UI documents a tree of widgets is saved as and the
# stylesheets that style them, all
# in namespace rendering_engine::ui.
target_sources(alpha_render PRIVATE
    document.cpp
    document.hpp
    element.cpp
    element.hpp
    label.cpp
    label.hpp
    layout_rect.cpp
    layout_rect.hpp
    panel.cpp
    panel.hpp
    sprite_batch.cpp
    sprite_batch.hpp
    stylesheet.cpp
    stylesheet.hpp
)
