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
    -- Every cube's transform, as one flat list of 16 numbers per cube, column by column, handed to the
    -- instances in one call each frame. The entries no frame changes (the zeros, the cube size along Y,
    -- the position along X and Z, and the 1) are written here, once. Each cube's phase on the wave is kept
    -- as its cosine and sine times the cube size, so a frame turns every cube with sums of products alone.
    self.transforms = {}
    self.cos_phase = {}
    self.sin_phase = {}
    self.height = {}
    local colors = {}
    local size = self.cube_size
    local centre = (side - 1) * 0.5
    for i = 0, side - 1 do
        for j = 0, side - 1 do
            for k = 0, side - 1 do
                local index = (i * side + j) * side + k + 1
                local base = vec3((i - centre) * self.spacing + self.forward, (j - centre) * self.spacing,
                    (k - centre) * self.spacing)
                local phase = base.x + base.y + base.z
                self.cos_phase[index] = math.cos(phase) * size
                self.sin_phase[index] = math.sin(phase) * size
                self.height[index] = base.y
                local offset = (index - 1) * 16
                local transforms = self.transforms
                for element = 1, 16 do
                    transforms[offset + element] = 0
                end
                transforms[offset + 6] = size
                transforms[offset + 13] = base.x
                transforms[offset + 15] = base.z
                transforms[offset + 16] = 1
                -- An RGB gradient across the lattice's cells.
                local r = 40 + (215 * i) // (side - 1)
                local g = 40 + (215 * j) // (side - 1)
                local b = 40 + (215 * k) // (side - 1)
                offset = (index - 1) * 4
                colors[offset + 1] = r / 255
                colors[offset + 2] = g / 255
                colors[offset + 3] = b / 255
                colors[offset + 4] = 1
            end
        end
    end
    self.instances:set_colors(colors)
    self.time = 0
end

function lattice_wave:on_update(dt)
    self.time = self.time + dt
    local time = self.time
    -- A travelling sine wave across the lattice plus a spin of each cube about Y, by the angle-sum identities:
    -- the spin's cosine and sine are cos(time + phase) and sin(time + phase), the bob sin(2 time + phase).
    local cos_time, sin_time = math.cos(time), math.sin(time)
    local cos_twice, sin_twice = math.cos(time * 2), math.sin(time * 2)
    local bob = 0.25 / self.cube_size
    local transforms, cos_phases, sin_phases, heights = self.transforms, self.cos_phase, self.sin_phase, self.height
    local offset = 0
    for index = 1, #heights do
        local cos_phase, sin_phase = cos_phases[index], sin_phases[index]
        local c = cos_time * cos_phase - sin_time * sin_phase
        local s = sin_time * cos_phase + cos_time * sin_phase
        -- The translation, times the rotation, times the cube's scale.
        transforms[offset + 1] = c
        transforms[offset + 3] = -s
        transforms[offset + 9] = s
        transforms[offset + 11] = c
        transforms[offset + 14] = heights[index] + (sin_twice * cos_phase + cos_twice * sin_phase) * bob
        offset = offset + 16
    end
    self.instances:set_transforms(transforms)
end

return lattice_wave
