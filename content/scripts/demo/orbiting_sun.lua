-- Turns its node, which carries the shadow-casting sun, slowly round the
-- vertical with a constant downward tilt, so the shadows sweep across the
-- ground and never grow unbounded. The showcase (projects/showcase) runs
-- it on its sun.
local orbiting_sun = {
    properties = {
        speed = 0.25, -- radians per second
        angle = 0.0, -- radians along the orbit
        tilt = -0.65, -- the downward component of the light's direction
    },
}

function orbiting_sun:on_update(dt)
    self.angle = self.angle + self.speed * dt
    local node = self.node
    node:look_at(node.position + vec3(math.cos(self.angle) * 0.7, math.sin(self.angle) * 0.7, self.tilt))
end

return orbiting_sun
