-- Loads a glTF model (.gltf / .glb) in the background, spawns it under its
-- node and frames it: a key light and a dim fill from the start, and once it
-- has spawned a ground plane under it and a shadow-casting point and spot
-- light either side of it, sized to its bounds, with the scene's "camera"
-- node placed in front of it. The model is the "model" property, or else the
-- ALPHAENGINE_GLTF environment variable. The glTF demo (projects/gltf) runs
-- it on its root.
local gltf_viewer = {
    properties = {
        model = "", -- a .gltf / .glb under the content root, or a native path
    },
}

function gltf_viewer:on_start()
    local path = self.model ~= "" and self.model or engine.environment("ALPHAENGINE_GLTF")
    if not path then
        log.warn("gltf demo: set ALPHAENGINE_GLTF to a .gltf / .glb path to load a model")
        return
    end
    local scene = self.node:scene()
    self.node:add_component("light", { kind = "ambient", color = vec3(1, 1, 1), intensity = 0.25 })
    -- The key light, from above and in front: the file's front faces -Y once converted.
    local sun = scene:create_node("sun", self.node)
    sun:look_at(sun.world_position + vec3.normalize(vec3(0.3, 0.6, -0.75)))
    sun:add_component("light", { kind = "directional", color = vec3(1, 0.97, 0.92), intensity = 2, cast_shadow = true })

    self.node:add_model(assets.model(path), function(min, max)
        if min then
            self:stage(min, max)
        end
    end)
end

-- The ground, the point and spot lights and the camera, all sized to the model's box.
function gltf_viewer:stage(min, max)
    local scene = self.node:scene()
    local center = (min + max) * 0.5
    local radius = math.max(vec3.length((max - min) * 0.5), 0.05)

    local ground_paint = materials.create("standard")
    ground_paint:set("base_color", vec3(110 / 255, 112 / 255, 118 / 255))
    ground_paint:set("metalness", 0)
    ground_paint:set("roughness", 0.95)
    local size = string.format("%g", radius * 8)
    local ground = scene:create_node("ground", self.node)
    ground.world_position = vec3(center.x, center.y, min.z)
    ground:add_component("mesh", {
        mesh = assets.mesh("plane:" .. size .. "x" .. size .. ":1x1:position_uv_normal_tangent"),
        material = ground_paint,
    })

    -- The attenuation scales with the model, so the lights fall off over the same share of it whatever its size.
    local falloff = 1 / (radius * radius)
    local lamp = scene:create_node("lamp", self.node)
    lamp.world_position = center + vec3(-1.2, -0.5, 0.8) * radius
    lamp:add_component("light", {
        kind = "point",
        color = vec3(1, 0.75, 0.5),
        intensity = 6,
        range = radius * 6,
        quadratic_attenuation = falloff,
        cast_shadow = true,
    })
    local spot = scene:create_node("spot", self.node)
    spot.world_position = center + vec3(1.4, -0.7, 1.5) * radius
    spot:look_at(center)
    spot:add_component("light", {
        kind = "spot",
        color = vec3(0.55, 0.7, 1),
        intensity = 10,
        range = radius * 8,
        quadratic_attenuation = falloff,
        outer_angle = 0.7,
        inner_angle = 0.5,
        cast_shadow = true,
    })

    -- In front of the model (-Y once converted) and a little up, far enough that the whole box fits the view.
    local rig = scene:find("camera")
    if rig then
        local distance = radius * 2.2
        rig.world_position = center + vec3(0, -distance, distance * 0.35)
        rig:look_at(center)
    end
end

return gltf_viewer
