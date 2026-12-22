-- Stands poles and a trail of smoke in the field, draws a sky with clouds
-- and, a second and a half into the run, turns the scene's wind about: it
-- blows along +Y, the camera's left, until then and along -Y from then on.
local turn_at = 1.5

local weather = {}

function weather:on_start()
    local field = self.node:scene()
    field:find("poles"):add_component("foliage", { layer = "foliage/poles.foliage.json", wind_direction = vec2(1, 0),
                                                   wind_strength = 0.9, wind_frequency = 0.4 })
    field:find("smoke"):add_component("particles", { effect = "effects/smoke.particles.json" })
    render.set_atmosphere({})
    render.set_clouds({ bottom = 500, thickness = 400, coverage = 0.6, density = 0.02,
                        shape_scale = 1800, detail_scale = 400, weather_scale = 6000, wind = vec2(0, 0) })
    self.elapsed = 0.0
    self.turned = false
end

function weather:on_update(dt)
    self.elapsed = self.elapsed + dt
    if not self.turned and self.elapsed >= turn_at then
        self.turned = true
        wind.set({ direction = vec2(0, -1) })
    end
end

return weather
