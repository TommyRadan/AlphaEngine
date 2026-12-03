-- The Lua sample (projects/lua_sample): a game written in Lua alone. The
-- scene file holds one node running this script; everything else — the
-- camera, the lights, the ground, a goal, a beacon instantiated from a
-- prefab, the crates raining onto them, a probe ray and the HUD — is built
-- here at start-up through the engine's Lua API. Press P, or click the
-- button at the top right, to pause and resume; press R to load the scene
-- again and start over; every eighth crate slows time down for a moment.
-- Each crate draws with a material instance of its own, which it lights up
-- when it lands in the goal.
local game = {
    properties = {
        spawn_interval = 0.4, -- seconds of game time between two crates
        max_crates = 24, -- crates kept at once; the oldest goes when another comes
        slow_motion = 0.3, -- the time scale of the slow-motion moments
    },
}

local crate_layer = 1
local crate_mesh = "box:0.5x0.5x0.5:1x1x1:position_uv_normal_tangent"
local ground_mesh = "plane:20x20:1x1:position_uv_normal_tangent"
-- The engine's built-in font (engine_content/ in the engine's tree), read through the engine:/ prefix.
local font = "engine:/fonts/DejaVuSans-ascii.ttf"
-- The beacon prefab (prefabs/lua_sample_beacon.prefab.json), named by its GUID so moving the file breaks nothing.
local beacon_prefab = "5c82c04d8440408abdaf5ea8527140eb"

local function material(r, g, b)
    return { type = "standard", base_color = vec4(r, g, b, 1), roughness = 0.7 }
end

function game:build_world()
    local scene = self.node:scene()

    local eye = scene:create_node("camera")
    eye.position = vec3(0, -14, 7)
    eye:look_at(vec3(0, 0, 1))
    eye:add_component("camera", { projection = "perspective", main = true })

    scene:create_node("ambient"):add_component("light", { kind = "ambient", intensity = 0.2 })
    local sun = scene:create_node("sun")
    sun.rotation = quat(0.9504174, 0.04754295, 0.2468707, -0.18303366)
    sun:add_component("light", { kind = "directional", color = vec3(1, 0.97, 0.9), cast_shadow = true })

    local ground = scene:create_node("ground")
    ground:add_component("mesh", { mesh = ground_mesh, material = material(0.35, 0.4, 0.35) })
    ground:add_component("collider", { fit_to_mesh = false, half_extents = vec3(10, 10, 0.1), center = vec3(0, 0, -0.1) })

    -- A trigger: crates falling into it score.
    local goal = scene:create_node("goal")
    goal.position = vec3(2, 0, 0.5)
    goal:add_component("collider", { fit_to_mesh = false, half_extents = vec3(1.5, 1.5, 0.5), trigger = true })

    -- The beacon beside the goal, from its prefab: it flares up when a crate scores.
    local beacon = prefab.instantiate(beacon_prefab)
    beacon.position = vec3(4, 2, 1)
end

function game:build_hud()
    local scene = self.node:scene()
    -- The HUD needs its font; without it the game still runs, with no HUD.
    local ok, problem = pcall(function()
        local typeface = assets.font(font)
        self.status = scene:create_node("status"):add_label({
            font = typeface,
            font_size = 18,
            anchor = "top_left",
            pivot = "top_left",
            position = vec2(16, 16),
            color = vec4(1, 1, 1, 1),
        })

        local button = scene:create_node("pause_button")
        local face = button:add_panel({
            size = vec2(120, 36),
            anchor = "top_right",
            pivot = "top_right",
            position = vec2(-16, 16),
            color = vec4(0.1, 0.1, 0.12, 0.7),
        })
        -- A child created after the button, so the caption paints over it.
        self.caption = scene:create_node("caption", button):add_label({
            font = typeface,
            font_size = 18,
            text = "Pause",
            anchor = "top_right",
            pivot = "center",
            position = vec2(-76, 34),
        })
        face:on_hover(function(over)
            face.color = over and vec4(0.8, 0.25, 0.2, 0.9) or vec4(0.1, 0.1, 0.12, 0.7)
        end)
        face:on_click(function()
            self:toggle_pause()
        end)
    end)
    if not ok then
        log.warn("no HUD: " .. tostring(problem))
    end
end

function game:toggle_pause()
    time.paused = not time.paused
    if self.caption then
        self.caption.text = time.paused and "Resume" or "Pause"
    end
end

function game:on_start()
    -- Held for the game's lifetime, so the crate mesh stays loaded while crates come and go.
    self.crate_mesh = assets.mesh(crate_mesh)
    self.crates = {}
    self.spawned = 0
    self.landed = 0
    self.scored = 0
    self.until_spawn = 0
    self.slow_for = 0
    self.probe = "nothing"

    self:build_world()
    self:build_hud()

    events.on("crate_landed", function(event)
        self.landed = self.landed + 1
    end)
    events.on("crate_scored", function(event)
        self.scored = self.scored + 1
    end)
    -- Key events arrive while the game is paused too, so P can resume it.
    events.on("key_down", function(event)
        if event.key == "p" and not event["repeat"] then
            self:toggle_pause()
        elseif event.key == "r" and not event["repeat"] then
            -- Loads this scene again once the frame's update is done, replacing it and everything built here.
            time.paused = false
            time.scale = 1
            scenes.load(self.node:scene().source)
        end
    end)
end

function game:spawn_crate()
    self.spawned = self.spawned + 1
    local n = self.spawned
    local crate = self.node:scene():create_node("crate " .. n)
    -- A spiral of drop points, so the crates pile up around the goal.
    local angle = n * 2.4
    local radius = 0.5 + (n % 7) * 0.5
    crate.position = vec3(2 + radius * math.cos(angle), radius * math.sin(angle), 6)
    crate.euler = vec3(angle, angle * 0.5, 0)
    local hue = (n % 3) / 3
    -- A material of its own, so a crate can change its colour without changing every other crate's.
    local paint = materials.create("standard")
    paint:set("base_color", vec3(0.9 - hue, 0.5 + hue * 0.4, 0.3 + hue))
    paint:set("roughness", 0.7)
    crate:add_component("mesh", { mesh = self.crate_mesh, material = paint })
    crate:add_component("rigidbody", { type = "dynamic", mass = 2, restitution = 0.2 })
    crate:add_component("collider", { layer = crate_layer })
    crate:add_script("scripts/lua_sample/crate.lua")
    table.insert(self.crates, crate)

    if #self.crates > self.max_crates then
        local oldest = table.remove(self.crates, 1)
        if oldest:valid() then
            self.node:scene():destroy_node(oldest)
        end
    end

    -- Every eighth crate falls in slow motion.
    if n % 8 == 0 then
        time.scale = self.slow_motion
        self.slow_for = 1.0
    end
end

function game:on_update(dt)
    self.until_spawn = self.until_spawn - dt
    if self.until_spawn <= 0 then
        self.until_spawn = self.spawn_interval
        self:spawn_crate()
    end

    if self.slow_for > 0 then
        self.slow_for = self.slow_for - time.unscaled_delta
        if self.slow_for <= 0 then
            time.scale = 1
        end
    end

    -- A probe ray sweeping a circle above the ground: what does it see first, and how far down is the ground?
    local t = time.total
    local origin = vec3(2 + 3 * math.cos(t * 0.7), 3 * math.sin(t * 0.7), 8)
    local down = vec3(0, 0, -1)
    local hit = physics.raycast(origin, down, 20)
    local floor = physics.raycast(origin, down, 20, 1 << 0)
    if hit then
        self.probe = string.format("%s at %.1f m", hit.node.name, hit.distance)
    else
        self.probe = "nothing"
    end
    local near_goal = #physics.overlap_sphere(vec3(2, 0, 0.5), 2, 1 << crate_layer)

    if self.status then
        local text = string.format("crates %d  landed %d  scored %d  near goal %d  probe: %s%s",
            #self.crates, self.landed, self.scored, near_goal, self.probe,
            floor and string.format(" (ground %.1f m)", floor.distance) or "")
        if self.status.text ~= text then
            self.status.text = text
        end
    end
end

return game
