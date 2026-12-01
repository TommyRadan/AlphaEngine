-- Holds the scene-wide distance fog on while its node is enabled, and turns
-- it off when the node is disabled or destroyed. The fog demo
-- (projects/fog) runs it on its root.
local fog = {
    properties = {
        mode = "linear", -- "linear" or "exponential"
        color = vec3(90 / 255, 115 / 255, 160 / 255), -- linear RGB the scene fades into
        near = 3.0, -- linear fog: metres from the camera where it starts
        far = 18.0, -- linear fog: where it is full
        density = 0.02, -- exponential fog: how fast it thickens
    },
}

function fog:on_enable()
    render.set_fog({
        mode = self.mode,
        color = self.color,
        near = self.near,
        far = self.far,
        density = self.density,
    })
end

function fog:on_disable()
    render.set_fog(nil)
end

return fog
