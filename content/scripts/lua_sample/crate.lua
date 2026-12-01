-- One falling crate of the Lua sample (projects/lua_sample). Tells the game,
-- through custom events, when it first lands and when it enters the goal.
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
        events.emit("crate_scored", { crate = self.node })
    end
end

return crate
