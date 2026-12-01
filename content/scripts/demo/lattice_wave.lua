-- A lattice of small cubes drawn from one shared geometry in a single
-- instanced draw call, every cube tinted by its lattice cell, bobbing on a
-- travelling sine wave and spinning, with every instance's transform
-- written again each frame. The instancing demo (projects/instanced) runs
-- it on its lattice node.
local lattice_wave = {
    properties = {
        side = 16, -- cubes along each edge of the lattice
        spacing = 0.6, -- metres between cube centres
        cube_size = 0.3, -- metres along each cube's edge
        forward = 8.0, -- metres the lattice's centre lies ahead of the origin along +X
    },
}

function lattice_wave:on_start()
    local paint = materials.create("instanced")
    paint:set("color", vec3(1, 1, 1))
    local side = self.side
    self.instances = self.node:add_instances({
        mesh = assets.mesh("box:1x1x1:1x1x1:position_uv_normal_tangent"),
        count = side * side * side,
        material = paint,
    })
    self.base = {}
    local centre = (side - 1) * 0.5
    for i = 0, side - 1 do
        for j = 0, side - 1 do
            for k = 0, side - 1 do
                local index = (i * side + j) * side + k + 1
                self.base[index] = vec3((i - centre) * self.spacing + self.forward, (j - centre) * self.spacing,
                    (k - centre) * self.spacing)
                -- An RGB gradient across the lattice's cells.
                local r = 40 + (215 * i) // (side - 1)
                local g = 40 + (215 * j) // (side - 1)
                local b = 40 + (215 * k) // (side - 1)
                self.instances:set_color(index, vec3(r / 255, g / 255, b / 255))
            end
        end
    end
    self.scale = mat4.scale(vec3(self.cube_size, self.cube_size, self.cube_size))
    self.time = 0
end

function lattice_wave:on_update(dt)
    self.time = self.time + dt
    local spin_axis = vec3(0, 1, 0)
    local instances = self.instances
    local scale = self.scale
    for index, base in ipairs(self.base) do
        -- A travelling sine wave across the lattice plus a spin of each cube.
        local phase = base.x + base.y + base.z
        local bob = math.sin(self.time * 2 + phase) * 0.25
        local position = vec3(base.x, base.y + bob, base.z)
        instances:set_transform(index, mat4.translate(position) * mat4.rotate(self.time + phase, spin_axis) * scale)
    end
end

return lattice_wave
