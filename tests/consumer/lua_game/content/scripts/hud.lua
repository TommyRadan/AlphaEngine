-- A caption over the game: a label that names no font, so it draws with
-- the engine's built-in one (engine:/fonts/DejaVuSans-ascii.ttf), which
-- the game's content does not hold.
local hud = {}

function hud:on_start()
    self.node:add_label({
        text = "Consumer Lua game",
        font_size = 24,
        anchor = "top_left",
        pivot = "top_left",
        position = vec2(16, 16),
        color = vec4(1, 1, 1, 1),
    })
end

return hud
