-- Clustered forward lighting under load: builds a hall of pillars under
-- its node, with 160 coloured point lights drifting over it and 40 spot
-- lights sweeping its floor, 200 local lights in all, under a faint ambient
-- fill and no sun, and moves every light on a path of its own. Each light
-- reaches a few metres, so every pixel is lit by the few lights of its
-- light cluster. The many-lights demo (projects/many_lights) runs it; the
-- editor's Helpers panel shows the clusters' light counts as a heat map.
local light_hall = {
    properties = {
        point_lights = 160,
        spot_lights = 40,
    },
}

local floor_height = -1.5
local hall_length = 48.0
local hall_width = 36.0
-- The floor reaches this far behind the hall's near end, under the camera's start.
local floor_margin = 12.0

local palette = {
    vec3(1.0, 0.35, 0.2),
    vec3(1.0, 0.75, 0.25),
    vec3(0.4, 1.0, 0.3),
    vec3(0.2, 0.85, 1.0),
    vec3(0.35, 0.4, 1.0),
    vec3(0.85, 0.35, 1.0),
    vec3(1.0, 0.3, 0.6),
    vec3(1.0, 1.0, 0.9),
}

-- A deterministic value in [0, 1) for light index and channel salt, so every run lays the lights out the same
-- way: an integer hash in 32-bit arithmetic.
local function hash01(index, salt)
    local mask = 0xFFFFFFFF
    local value = (index * 747796405 + salt * 2891336453) & mask
    value = value ~ (value >> 16)
    value = (value * 0x7feb352d) & mask
    value = value ~ (value >> 15)
    value = (value * 0x846ca68b) & mask
    value = value ~ (value >> 16)
    return (value & 0xFFFFFF) / 0x1000000
end

local function paint(r, g, b, roughness, metalness)
    local material = materials.create("standard")
    material:set("base_color", vec3(r / 255, g / 255, b / 255))
    material:set("roughness", roughness)
    material:set("metalness", metalness)
    return material
end

local function number_key(value)
    return string.format("%g", value)
end

function light_hall:on_start()
    local scene = self.node:scene()
    local root = self.node

    local floor_paint = paint(150, 150, 155, 0.45, 0)
    local pillar_paint = paint(200, 195, 185, 0.6, 0)
    local ball_paint = paint(220, 220, 225, 0.25, 0.8)

    local floor = scene:create_node("floor", root)
    floor.position = vec3(hall_length * 0.5 - floor_margin * 0.5, 0, floor_height)
    floor:add_component("mesh", {
        mesh = assets.mesh("plane:" .. number_key(hall_length + floor_margin) .. "x" .. number_key(hall_width)
            .. ":1x1:position_uv_normal_tangent"),
        material = floor_paint,
    })

    -- A grid of pillars and a sphere between each four.
    local pillar_mesh = assets.mesh("box:0.8x0.8x3:1x1x1:position_uv_normal_tangent")
    local ball_mesh = assets.mesh("sphere:64x128:position_uv_normal_tangent")
    local pillars_x, pillars_y, spacing = 8, 6, 6.0
    for ix = 0, pillars_x - 1 do
        for iy = 0, pillars_y - 1 do
            local x = 3.0 + spacing * ix
            local y = spacing * (iy - (pillars_y - 1) * 0.5)
            local pillar = scene:create_node("", root)
            pillar.position = vec3(x, y, floor_height + 1.5)
            pillar:add_component("mesh", { mesh = pillar_mesh, material = pillar_paint })
            if ix + 1 < pillars_x and iy + 1 < pillars_y then
                local ball = scene:create_node("", root)
                ball.position = vec3(x + spacing * 0.5, y + spacing * 0.5, floor_height + 0.6)
                ball.scale = vec3(0.6, 0.6, 0.6)
                ball:add_component("mesh", { mesh = ball_mesh, material = ball_paint })
            end
        end
    end

    scene:create_node("ambient", root):add_component("light", { kind = "ambient", intensity = 0.04 })

    self.movers = {}
    -- Point lights a little above the floor, each circling a centre of its own somewhere in the hall.
    for i = 0, self.point_lights - 1 do
        local holder = scene:create_node("", root)
        holder:add_component("light", {
            kind = "point",
            color = palette[i % #palette + 1],
            intensity = 3.0 + 3.0 * hash01(i, 0),
            range = 3.5 + 2.5 * hash01(i, 1),
        })
        self.movers[#self.movers + 1] = {
            node = holder,
            centre = vec3(hall_length * hash01(i, 2), hall_width * (hash01(i, 3) - 0.5),
                floor_height + 0.5 + 1.5 * hash01(i, 4)),
            radius = 0.5 + 2.0 * hash01(i, 5),
            speed = (hash01(i, 6) < 0.5 and -1 or 1) * (0.3 + 0.7 * hash01(i, 7)),
            phase = 2 * math.pi * hash01(i, 8),
        }
    end
    -- Spot lights hung in rows under the ceiling, ten to a row, four rows across the hall, beams sweeping the floor.
    for i = 0, self.spot_lights - 1 do
        local column = i % 10
        local row = i // 10
        local position = vec3(1.5 + (hall_length - 3.0) * (column + 0.5) / 10.0,
            hall_width * (row + 0.5) / 4.0 - hall_width * 0.5, floor_height + 6.0)
        local holder = scene:create_node("", root)
        holder.position = position
        holder:add_component("light", {
            kind = "spot",
            color = palette[(i + 3) % #palette + 1],
            intensity = 12.0,
            range = 9.0,
            outer_angle = 0.45,
            inner_angle = 0.3,
        })
        self.movers[#self.movers + 1] = {
            node = holder,
            centre = position,
            radius = 0.4 + 0.4 * hash01(i, 9),
            speed = 0.6 + 0.6 * hash01(i, 10),
            phase = 2 * math.pi * hash01(i, 11),
            spot = true,
        }
    end
    self.time = 0
end

function light_hall:on_update(dt)
    self.time = self.time + dt
    for _, light in ipairs(self.movers) do
        local angle = light.phase + light.speed * self.time
        if light.spot then
            -- A beam pointing down, tilted by its radius and swung around the vertical.
            light.node:look_at(light.centre
                + vec3(math.cos(angle) * light.radius, math.sin(angle) * light.radius, -1.0))
        else
            light.node.position = light.centre
                + vec3(math.cos(angle) * light.radius, math.sin(angle) * light.radius,
                    0.4 * math.sin(angle * 1.7 + light.phase))
        end
    end
end

return light_hall
