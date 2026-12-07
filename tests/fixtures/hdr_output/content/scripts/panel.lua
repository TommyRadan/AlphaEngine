-- SPDX-License-Identifier: MIT
-- Copyright (c) 2015-2026 Tomislav Radanovic

-- A white panel in the top-left corner: the UI draws at SDR white (1) in
-- the composition, over the tonemapped scene, whatever the headroom.
local panel = {}

function panel:on_start()
    self.node:add_panel({
        size = vec2(96, 96),
        anchor = "top_left",
        pivot = "top_left",
        position = vec2(16, 16),
        color = vec4(1, 1, 1, 1),
    })
end

return panel
