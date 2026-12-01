-- Swings its camera node to and fro about the world up axis, looking at a
-- point that slides from side to side across the target. The views demo
-- (projects/views) pans its security camera with it.
local pan = {
    properties = {
        target = vec3(0, 0, 0), -- the point it looks at, at the middle of the swing
        swing = 1.5, -- metres the point slides to either side along Y
        rate = 0.6, -- radians of the swing's phase per second
    },
}

function pan:on_start()
    self.time = 0
end

function pan:on_update(dt)
    self.time = self.time + dt
    self.node:look_at(self.target + vec3(0, self.swing * math.sin(self.rate * self.time), 0))
end

return pan
