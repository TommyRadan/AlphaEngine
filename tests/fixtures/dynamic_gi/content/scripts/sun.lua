-- Turns the sun from behind the room's solid wall to its window half a
-- second into the run, so the floor is sunlit from then on and the light
-- it bounces reaches the dynamic irradiance volume's probes.
local turn_at = 0.5

local sun = {}

function sun:on_start()
    self.elapsed = 0.0
    self.window = self.node.rotation
    -- Half a turn about the world's up axis: the sun shines on the wall
    -- across from the window, which keeps the room dark.
    self.node.rotation = quat.from_euler(vec3(0, 0, math.pi)) * self.window
end

function sun:on_update(dt)
    if self.window == nil then
        return
    end
    self.elapsed = self.elapsed + dt
    if self.elapsed >= turn_at then
        self.node.rotation = self.window
        self.window = nil
    end
end

return sun
