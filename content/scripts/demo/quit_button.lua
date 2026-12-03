-- A small quit button pinned to the bottom-right corner, laid out in
-- ui/quit_button.ui.json: a translucent panel that lights up under the
-- cursor and quits when it is clicked, captioned "Esc" when
-- ALPHAENGINE_UI_FONT names a TrueType font to set it in. The showcase
-- (projects/showcase) runs it.
local quit_button = {
    properties = {
        layout = "ui/quit_button.ui.json",
    },
}

local hover = vec4(200 / 255, 60 / 255, 50 / 255, 220 / 255)

function quit_button:on_start()
    -- The caption is a label with no font of its own: it takes the one handed here, and without one has no text.
    local ui = self.node:load_ui(self.layout, { font = engine.environment("ALPHAENGINE_UI_FONT") })
    local face = ui:widget("quit_button")
    local idle = face.color
    face:on_hover(function(over)
        face.color = over and hover or idle
    end)
    face:on_click(function()
        engine.quit()
    end)
end

return quit_button
