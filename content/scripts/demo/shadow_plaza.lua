-- Many shadowed local lights at once: builds a plaza of pillars and crates
-- under its node, with six shadow-casting spot lights hung in a ring and six
-- shadow-casting point lights drifting between the pillars, under a faint
-- ambient fill and no sun. A light that casts gets tiles of its own in the
-- shadow atlas (a spot light one, a point light six, one per cube face); the
-- settings' shadowed-light counts and the atlas's room decide which do. The
-- spot lights sweep their beams slowly round the plaza's centre and most
-- point lights circle it, so the shadows turn with them; those that stand
-- still keep their tiles' depth from frame to frame. The shadow atlas demo
-- (projects/shadow_atlas) runs it.
local shadow_plaza = {
    properties = {
        spot_lights = 6,
        point_lights = 6,
    },
}

local ground_height = -1.5
local plaza_centre = vec3(10.0, 0.0, ground_height)
local plaza_size = 36.0
local palette = {
    vec3(1.0, 0.55, 0.3),
    vec3(0.45, 0.7, 1.0),
    vec3(0.55, 1.0, 0.45),
    vec3(1.0, 0.4, 0.75),
    vec3(1.0, 0.9, 0.55),
    vec3(0.7, 0.5, 1.0),
}

local function paint(r, g, b, roughness, metalness)
    local material = materials.create("standard")
    material:set("base_color", vec3(r / 255, g / 255, b / 255))
    material:set("roughness", roughness)
    material:set("metalness", metalness)
    return material
end

function shadow_plaza:on_start()
    local scene = self.node:scene()
    local root = self.node
    local ground_paint = paint(170, 170, 175, 0.6, 0)
    local pillar_paint = paint(205, 195, 180, 0.55, 0)
    local crate_paint = paint(150, 110, 80, 0.7, 0)

    local ground = scene:create_node("ground", root)
    ground.position = plaza_centre
    ground:add_component("mesh", {
        mesh = assets.mesh("plane:" .. string.format("%g", plaza_size) .. "x" .. string.format("%g", plaza_size)
            .. ":1x1:position_uv_normal_tangent"),
        material = ground_paint,
    })

    -- A ring of tall pillars round the centre and a crate between each two, so every beam meets a shadow caster.
    local pillar_mesh = assets.mesh("box:0.7x0.7x3.5:1x1x1:position_uv_normal_tangent")
    local crate_mesh = assets.mesh("box:1.2x1.2x1.2:1x1x1:position_uv_normal_tangent")
    local pillar_count = 8
    for i = 0, pillar_count - 1 do
        local angle = 2 * math.pi * i / pillar_count
        local pillar = scene:create_node("", root)
        pillar.position = plaza_centre + vec3(math.cos(angle) * 4.5, math.sin(angle) * 4.5, 1.75)
        pillar:add_component("mesh", { mesh = pillar_mesh, material = pillar_paint })
        local between = angle + math.pi / pillar_count
        local crate = scene:create_node("", root)
        crate.position = plaza_centre + vec3(math.cos(between) * 7.0, math.sin(between) * 7.0, 0.6)
        crate.euler = vec3(0, 0, between)
        crate:add_component("mesh", { mesh = crate_mesh, material = crate_paint })
    end

    scene:create_node("ambient", root):add_component("light", { kind = "ambient", intensity = 0.05 })

    self.movers = {}
    self.time = 0
    -- The spot lights, hung in a ring above the plaza, each aiming at a point circling the centre.
    for i = 0, self.spot_lights - 1 do
        local angle = 2 * math.pi * (i + 0.5) / self.spot_lights
        local holder = scene:create_node("", root)
        holder.position = plaza_centre + vec3(math.cos(angle) * 9.0, math.sin(angle) * 9.0, 6.0)
        holder:add_component("light", {
            kind = "spot",
            color = palette[i + 1],
            intensity = 300.0,
            range = 22.0,
            outer_angle = 0.6,
            inner_angle = 0.45,
            cast_shadow = true,
        })
        self:add({ node = holder, radius = 2.0, speed = 0.25, phase = angle, height = 0, spot = true })
    end
    -- The point lights at three heights, every third one still and the others circling the centre.
    for i = 0, self.point_lights - 1 do
        local holder = scene:create_node("", root)
        holder:add_component("light", {
            kind = "point",
            color = palette[self.spot_lights - i],
            intensity = 25.0,
            range = 12.0,
            cast_shadow = true,
        })
        self:add({
            node = holder,
            radius = i % 2 == 0 and 5.8 or 9.0,
            speed = i % 3 == 0 and 0 or (i % 2 == 0 and -0.2 or 0.15),
            phase = 2 * math.pi * i / self.point_lights,
            height = 1.2 + 0.4 * (i % 3),
        })
    end
end

function shadow_plaza:add(light)
    self.movers[#self.movers + 1] = light
    self:move(light)
end

-- A spot light aims at the point circling the centre; a point light goes there.
function shadow_plaza:move(light)
    local angle = light.phase + light.speed * self.time
    local around = plaza_centre + vec3(math.cos(angle) * light.radius, math.sin(angle) * light.radius, light.height)
    if light.spot then
        light.node:look_at(around)
    else
        light.node.position = around
    end
end

function shadow_plaza:on_update(dt)
    self.time = self.time + dt
    for _, light in ipairs(self.movers) do
        self:move(light)
    end
end

return shadow_plaza
