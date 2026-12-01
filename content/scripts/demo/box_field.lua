-- Stands a field of boxes on the floor, in rows across the parent's Y axis
-- and columns along its X axis, as children of its node, every one drawn
-- with the one material the script makes. The occlusion demo
-- (projects/occlusion) hides such a field behind a wall.
local box_field = {
    properties = {
        columns = 20, -- boxes along X
        rows = 12, -- boxes across Y, centred on the node
        spacing = 1.3, -- metres between box centres
        size = 0.8, -- metres along each edge
        color = vec3(90 / 255, 150 / 255, 220 / 255),
        roughness = 0.35,
    },
}

local function number_key(value)
    return string.format("%g", value)
end

function box_field:on_start()
    local scene = self.node:scene()
    local edge = number_key(self.size)
    local shape = assets.mesh("box:" .. edge .. "x" .. edge .. "x" .. edge .. ":1x1x1:position_uv_normal_tangent")
    local paint = materials.create("standard")
    paint:set("base_color", self.color)
    paint:set("roughness", self.roughness)
    for column = 0, self.columns - 1 do
        for row = 0, self.rows - 1 do
            local box = scene:create_node("", self.node)
            box.position = vec3(self.spacing * column, self.spacing * (row - (self.rows - 1) * 0.5), self.size * 0.5)
            box:add_component("mesh", { mesh = shape, material = paint })
        end
    end
end

return box_field
