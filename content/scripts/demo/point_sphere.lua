-- Gives its node a cloud of points spread evenly over the unit sphere by
-- the Fibonacci spiral, each coloured by its position so the cloud reads in
-- 3D. The points demo (projects/points) turns it with a turntable.
local point_sphere = {
    properties = {
        count = 2000, -- points on the sphere
        size = 6.0, -- point size in pixels, at one metre with size_attenuation
        size_attenuation = true, -- points shrink with distance
    },
}

function point_sphere:on_start()
    local golden_angle = math.pi * (3 - math.sqrt(5))
    local positions = {}
    local colors = {}
    for i = 0, self.count - 1 do
        local t = i / (self.count - 1)
        local z = 1 - 2 * t
        local radius = math.sqrt(math.max(0, 1 - z * z))
        local theta = golden_angle * i
        local position = vec3(radius * math.cos(theta), radius * math.sin(theta), z)
        positions[#positions + 1] = position
        colors[#colors + 1] = vec3(0.5 + 0.5 * position.x, 0.5 + 0.5 * position.y, 0.5 + 0.5 * position.z)
    end
    local paint = materials.create("points")
    paint:set("size", self.size)
    paint:set("size_attenuation", self.size_attenuation)
    paint:set("color", vec3(1, 1, 1))
    self.node:add_points({ positions = positions, colors = colors, material = paint })
end

return point_sphere
