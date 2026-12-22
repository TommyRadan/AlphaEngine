-- Gives the node's terrain the fixture's one heightmap, which its size and
-- height scale stretch to the mountain's.
local mountain = {}

function mountain:on_start()
    self.node:get_component("terrain").heightmap = "terrain/mountain.heightmap.png"
end

return mountain
