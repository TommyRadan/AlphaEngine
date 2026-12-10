-- SPDX-License-Identifier: MIT
-- Copyright (c) 2015-2026 Tomislav Radanovic

-- Turns its node about the world up axis at a constant rate, in radians
-- per second.
local spin = {
    properties = {
        rate = 0.9,
        angle = 0.0,
    },
}

function spin:on_update(dt)
    self.angle = self.angle + self.rate * dt
    self.node.euler = vec3(0, 0, self.angle)
end

return spin
