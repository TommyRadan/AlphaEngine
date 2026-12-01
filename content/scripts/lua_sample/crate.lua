-- One falling crate of the Lua sample (projects/lua_sample). Tells the game,
-- through custom events, when it first lands and when it enters the goal,
-- and glows green from then on through its own material.
local crate = {
    properties = {
        landed = false, -- it has touched something solid
        scored = false, -- it has entered the goal
    },
}

function crate:on_collision_enter(other, point, normal)
    if not self.landed then
        self.landed = true
        events.emit("crate_landed", { crate = self.node, on = other })
    end
end

function crate:on_trigger_enter(other)
    if other.name == "goal" and not self.scored then
        self.scored = true
        local paint = self.node:material()
        if paint then
            paint:set("emissive", vec3(0.2, 0.9, 0.3))
            paint:set("emissive_intensity", 1.5)
        end
        events.emit("crate_scored", { crate = self.node })
    end
end

return crate
