-- A GPU-driven scene at scale: builds 65,536 boxes and balls on a 256 x 256
-- grid under its node, drawn as 64 instanced meshes of 32 x 32 instances
-- each, lit and shadowed through the standard material (each chunk with a
-- material of its own, tinted per instance) by a shadow-casting sun, point
-- light and spot light. Each chunk is one proxy with its own bounds, so the
-- spatial index drops the chunks out of view and the scene pass culls the
-- instances of the rest one by one on the GPU. Everything is placed once, at
-- start. The stress demo (projects/stress) runs it.
local stress_field = {
    properties = {
        chunk_side = 32, -- instances along each edge of a chunk
        chunks_per_side = 8, -- chunks along each edge of the grid
    },
}

local spacing = 0.5
local box_size = 0.3
local floor_height = -4.0
local forward_offset = 2.0

-- A stable pseudo-random value in [0, 1) per (cell, salt), in 32-bit arithmetic.
local function hash01(cell, salt)
    local mask = 0xFFFFFFFF
    local x = (cell * 747796405 + salt * 2891336453) & mask
    x = (((x >> ((x >> 28) + 4)) ~ x) * 277803737) & mask
    x = (x >> 22) ~ x
    return (x & 0xFFFFFF) / 16777216
end

local function paint(r, g, b, roughness, metalness, instanced)
    local material = materials.create("standard")
    material:set("base_color", vec3(r / 255, g / 255, b / 255))
    material:set("roughness", roughness)
    material:set("metalness", metalness)
    if instanced then
        material:set("instanced", true)
    end
    return material
end

function stress_field:on_start()
    local scene = self.node:scene()
    local root = self.node
    local chunk_side = self.chunk_side
    local per_side = self.chunks_per_side
    local box_mesh = assets.mesh("box:1x1x1:1x1x1:position_uv_normal_tangent")
    local ball_mesh = assets.mesh("cubed_sphere:3:position_uv_normal_tangent")
    local side = chunk_side * per_side * spacing
    local origin = vec3(forward_offset, -side * 0.5, floor_height)

    local floor = scene:create_node("floor", root)
    floor.position = origin + vec3(side * 0.5, side * 0.5, 0)
    floor:add_component("mesh", {
        mesh = assets.mesh("plane:" .. string.format("%g", side + 8) .. "x" .. string.format("%g", side + 8)
            .. ":1x1:position_uv_normal_tangent"),
        material = paint(120, 120, 125, 0.6, 0, false),
    })

    for chunk_x = 0, per_side - 1 do
        for chunk_y = 0, per_side - 1 do
            -- A chunk of boxes or of balls, alternately, each with a material of its own.
            local balls = (chunk_x + chunk_y) % 2 == 1
            local chunk = scene:create_node("", root)
            local instances = chunk:add_instances({
                mesh = balls and ball_mesh or box_mesh,
                count = chunk_side * chunk_side,
                material = paint(255, 255, 255, 0.35 + 0.5 * hash01(chunk_x * per_side + chunk_y, 4),
                    balls and 0.6 or 0.0, true),
            })
            for i = 0, chunk_side - 1 do
                for j = 0, chunk_side - 1 do
                    local gx = chunk_x * chunk_side + i
                    local gy = chunk_y * chunk_side + j
                    local cell = gx * chunk_side * per_side + gy
                    -- A box is a unit cube stretched up; a ball a unit sphere as wide as a box.
                    local height = balls and box_size or box_size * (1 + 3 * hash01(cell, 1))
                    local scale = balls and box_size * 0.5 or box_size
                    local position = origin + vec3((gx + 0.5) * spacing, (gy + 0.5) * spacing, height * 0.5)
                    local index = i * chunk_side + j + 1
                    instances:set_transform(index, mat4.translate(position)
                        * mat4.scale(vec3(scale, scale, balls and scale or height)))
                    local tone = hash01(cell, 2)
                    instances:set_color(index, vec3(math.floor(80 + 150 * tone) / 255,
                        math.floor(120 + 80 * hash01(cell, 3)) / 255, math.floor(200 - 120 * tone) / 255))
                end
            end
        end
    end

    scene:create_node("ambient", root):add_component("light", { kind = "ambient", intensity = 0.2 })
    local sun = scene:create_node("sun", root)
    sun:look_at(sun.world_position + vec3(0.5, 0.4, -0.7))
    sun:add_component("light", { kind = "directional", color = vec3(1, 0.96, 0.88), intensity = 0.9, cast_shadow = true })
    local lamp = scene:create_node("lamp", root)
    lamp.position = origin + vec3(side * 0.25, side * 0.5, 3)
    lamp:add_component("light", {
        kind = "point",
        color = vec3(1, 0.6, 0.3),
        intensity = 4,
        range = 10,
        cast_shadow = true,
    })
    local spot = scene:create_node("spot", root)
    spot.position = origin + vec3(side * 0.1, side * 0.25, 8)
    spot:look_at(origin + vec3(side * 0.3, side * 0.35, 0))
    spot:add_component("light", {
        kind = "spot",
        color = vec3(0.4, 0.7, 1),
        intensity = 6,
        range = 20,
        cast_shadow = true,
    })
end

return stress_field
