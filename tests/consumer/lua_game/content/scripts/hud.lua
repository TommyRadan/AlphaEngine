-- A caption over the game: a label that names no font, so it draws with
-- the engine's built-in one (engine:/fonts/DejaVuSans-ascii.ttf), which
-- the game's content does not hold. It runs the bonus chunk's script when
-- that downloadable chunk is mounted, and says which it found.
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
    if content.is_mounted("bonus") then
        log.info("Consumer Lua game: the bonus chunk is mounted")
        self.node:add_script("bonus/scripts/bonus.lua")
    else
        log.info("Consumer Lua game: the bonus chunk is not installed")
    end
end

return hud
