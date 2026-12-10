-- The bonus chunk's script: downloadable content, which the game's package
-- leaves out and its own zip carries (project.json's "chunks").
local bonus = {}

function bonus:on_start()
    log.info("Consumer Lua game: the bonus chunk's script runs")
end

return bonus
