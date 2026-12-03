-- The minimal game's HUD: a label that names no font, so it draws with the
-- engine's built-in one (engine:/fonts/DejaVuSans-ascii.ttf), which the
-- game's content does not hold.
local hud = {}

function hud:on_start()
    self.node:add_label({
        text = "Hello from the engine's content",
        font_size = 32,
        anchor = "center",
        pivot = "center",
        color = vec4(1, 1, 1, 1),
    })
end

return hud
