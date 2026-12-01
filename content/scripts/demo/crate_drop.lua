-- Drops the crates under its node onto the pedestal, at start and every few
-- seconds after: each child named "crate" goes back above the pedestal at an
-- offset and tumble of its own, at rest. Their colliders fit the boxes they
-- draw. The showcase (projects/showcase) runs it on its physics demo.
local crate_drop = {
    properties = {
        period = 8.0, -- seconds of game time between drops
        pedestal = vec3(2.5, 2.0, -1.35), -- the pedestal's centre
    },
}

-- Where each crate starts a drop, from the pedestal's centre, and how it is tumbled (Euler radians).
local offsets = {
    vec3(0.0, 0.0, 1.0),
    vec3(0.2, -0.1, 1.8),
    vec3(-0.1, 0.25, 2.6),
    vec3(0.15, 0.1, 3.4),
    vec3(-0.2, -0.2, 4.2),
}
local tumbles = {
    vec3(0.0, 0.0, 0.2),
    vec3(0.4, 0.1, 0.0),
    vec3(0.0, 0.5, 0.7),
    vec3(0.8, 0.0, 0.3),
    vec3(0.3, 0.6, 0.0),
}

function crate_drop:on_start()
    self.crates = {}
    for _, child in ipairs(self.node:children()) do
        if child.name == "crate" then
            self.crates[#self.crates + 1] = child
        end
    end
    self.elapsed = 0
    self:drop()
end

function crate_drop:drop()
    for i, crate in ipairs(self.crates) do
        local slot = (i - 1) % #offsets + 1
        -- Moving a dynamic body's node teleports the body.
        crate.position = self.pedestal + offsets[slot]
        crate.euler = tumbles[slot]
        local body = crate:rigidbody()
        if body then
            body.linear_velocity = vec3(0, 0, 0)
            body.angular_velocity = vec3(0, 0, 0)
        end
    end
end

function crate_drop:on_fixed_update(dt)
    self.elapsed = self.elapsed + dt
    if self.elapsed >= self.period then
        self.elapsed = 0
        self:drop()
    end
end

return crate_drop
