-- Turns its node at a constant rate about one of its parent's axes: the
-- node's rotation is the angle turned so far about that axis, in radians,
-- as Euler angles.
local turntable = {
    properties = {
        rate = 0.785, -- radians per second; the sign sets the direction
        axis = vec3(0, 0, 1), -- (1, 0, 0), (0, 1, 0) or (0, 0, 1)
        angle = 0.0, -- radians turned so far
    },
}

function turntable:on_update(dt)
    self.angle = self.angle + self.rate * dt
    self.node.euler = self.axis * self.angle
end

return turntable
