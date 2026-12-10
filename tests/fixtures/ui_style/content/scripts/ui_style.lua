-- SPDX-License-Identifier: MIT
-- Copyright (c) 2015-2026 Tomislav Radanovic

-- The styled UI fixture: a document styled by a stylesheet, its widgets put
-- in states and given classes, and a theme swapped in, so one capture shows
-- rounded corners, borders, a 9-slice, opacity and visibility.
local ui_style = {}

function ui_style:on_start()
    local doc = self.node:load_ui("ui/styled.ui.json", { font = "engine:/fonts/DejaVuSans-ascii.ttf" })
    doc:widget("hovered"):set_state("hover", true)
    doc:widget("disabled").disabled = true
    doc:widget("danger"):add_class("danger")
    doc:set_theme("ui/dark.uistyle")
    assert(doc:widget("danger"):has_class("danger"))
    assert(doc:widget("hovered"):has_state("hover"))
end

return ui_style
