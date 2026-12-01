-- Flies the camera down the streaming demo's corridor and back, at a
-- steady speed, so the panels it passes come close and recede again and
-- their mips stream in and out (projects/streaming).
local dolly = {
    properties = {
        speed = 4.0, -- metres per second along +X
        length = 36.0, -- metres from the start to the turning point
    },
}

function dolly:on_start()
    self.start = self.node.position
    self.travelled = 0
end

function dolly:on_update(dt)
    self.travelled = (self.travelled + dt * self.speed) % (2 * self.length)
    local along = self.travelled
    if along > self.length then
        along = 2 * self.length - along
    end
    self.node.position = self.start + vec3(along, 0, 0)
end

return dolly
