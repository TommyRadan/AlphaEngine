-- Gives its node a vertical helix as one line strip, coloured along the
-- way so it reads as a continuous rainbow ribbon. The line demo
-- (projects/line) turns it with a turntable.
local helix = {
    properties = {
        samples = 400, -- vertices along the strip
        turns = 4.0, -- full turns from bottom to top
    },
}

function helix:on_start()
    local positions = {}
    local colors = {}
    for i = 0, self.samples - 1 do
        local t = i / (self.samples - 1)
        local angle = self.turns * 2 * math.pi * t
        positions[#positions + 1] = vec3(math.cos(angle), 2 * t - 1, math.sin(angle))
        colors[#colors + 1] = vec3(0.5 + 0.5 * math.cos(angle), t, 0.5 + 0.5 * math.sin(angle))
    end
    local paint = materials.create("line")
    paint:set("color", vec3(1, 1, 1))
    self.node:add_lines({ positions = positions, colors = colors, mode = "strip", material = paint })
end

return helix
