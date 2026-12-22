-- Draws the scene through the atmosphere in four stages of half a second
-- each, so a capture at the end of one shows it alone: clear air without the
-- aerial perspective, then with it, then air ten times as hazy without it
-- and with it. The hazier air also dims the sun and the sky, so each air has
-- its own capture of the surfaces nothing lies in front of.
local stage_seconds = 0.5
local hazy = { mie_scattering = 0.04, mie_absorption = 0.0044 }
local stages = {
    { aerial_perspective = false },
    { aerial_perspective = true },
    { aerial_perspective = false, mie_scattering = hazy.mie_scattering, mie_absorption = hazy.mie_absorption },
    { aerial_perspective = true, mie_scattering = hazy.mie_scattering, mie_absorption = hazy.mie_absorption },
}

local air = {}

function air:on_start()
    self.elapsed = 0.0
    self.stage = 1
    render.set_fog(nil)
    render.set_atmosphere(stages[1])
end

function air:on_update(dt)
    self.elapsed = self.elapsed + dt
    local stage = math.min(math.floor(self.elapsed / stage_seconds) + 1, #stages)
    if stage ~= self.stage then
        self.stage = stage
        render.set_atmosphere(stages[stage])
    end
end

return air
