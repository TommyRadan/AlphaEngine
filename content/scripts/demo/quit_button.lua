-- A small quit button pinned to the bottom-right corner: a translucent
-- panel on its node that lights up under the cursor and quits when it is
-- clicked, captioned "Esc" when ALPHAENGINE_UI_FONT names a TrueType font
-- to set it in. The showcase (projects/showcase) runs it.
local quit_button = {
    properties = {
        size = vec2(56, 32), -- pixels
        margin = vec2(12, 12), -- pixels from the bottom-right corner
    },
}

local idle = vec4(20 / 255, 20 / 255, 24 / 255, 160 / 255)
local hover = vec4(200 / 255, 60 / 255, 50 / 255, 220 / 255)

function quit_button:on_start()
    local face = self.node:add_panel({
        size = self.size,
        anchor = "bottom_right",
        pivot = "bottom_right",
        position = -self.margin,
        color = idle,
    })
    face:on_hover(function(over)
        face.color = over and hover or idle
    end)
    face:on_click(function()
        engine.quit()
    end)

    local font = engine.environment("ALPHAENGINE_UI_FONT")
    if not font then
        return
    end
    -- A child made after the button, so the caption paints over it, centred on it.
    local ok, problem = pcall(function()
        self.node:scene():create_node("caption", self.node):add_label({
            font = font,
            font_size = 18,
            text = "Esc",
            anchor = "bottom_right",
            pivot = "center",
            position = -(self.margin + self.size * 0.5),
        })
    end)
    if not ok then
        log.warn("no caption for the quit button: " .. tostring(problem))
    end
end

return quit_button
