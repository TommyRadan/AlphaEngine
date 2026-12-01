-- The beacon of the Lua sample (projects/lua_sample), a prefab
-- (prefabs/lua_sample_beacon.prefab.json) the game instantiates beside the
-- goal: its lamp, a child node of the prefab, flares up whenever a crate
-- scores and fades back down, its light and its material's glow together.
local beacon = {
    properties = {
        resting = 0.5, -- the lamp's light intensity between flares
        flare = 6.0, -- the intensity a score flares it up to
        fade = 2.0, -- intensity lost per second of game time
    },
}

function beacon:on_start()
    self.lamp = self.node:find("lamp")
    self.paint = self.lamp and self.lamp:material()
    self.glow = self.resting
    events.on("crate_scored", function()
        self.glow = self.flare
    end)
end

function beacon:on_update(dt)
    if self.glow > self.resting then
        self.glow = math.max(self.resting, self.glow - self.fade * dt)
    end
    local light = self.lamp and self.lamp:valid() and self.lamp:light()
    if light then
        light.intensity = self.glow
    end
    if self.paint then
        self.paint:set("emissive_intensity", self.glow)
    end
end

return beacon
