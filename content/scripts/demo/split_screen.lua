-- Several cameras in one frame: the security camera renders the scene into
-- a render texture that the monitor shows as its emissive map, and the
-- window switches between the first camera on all of it and a split screen,
-- the first camera on the left half and the second on the right, every few
-- seconds; Tab switches at once. The views demo (projects/views) runs it on
-- its root; the cameras and the monitor are nodes of its scene, by name.
local split_screen = {
    properties = {
        first = "first_camera",
        second = "second_camera",
        security = "security_camera",
        monitor = "monitor",
        resolution = 256, -- pixels along each side of the security camera's texture
        period = 2.5, -- seconds each mode lasts
    },
}

function split_screen:on_start()
    input.bind_action("views_demo_switch", { "key:tab" })
    local scene = self.node:scene()
    self.first_camera = scene:find(self.first):camera()
    self.second_camera = scene:find(self.second):camera()
    -- The texture is held by the security camera that renders into it and by the monitor's material that samples it.
    local monitor_texture = render.create_texture(self.resolution, self.resolution)
    scene:find(self.security):camera().target = monitor_texture
    scene:find(self.monitor):material():set_texture("emissive_map", monitor_texture)
    self.time = 0
    self.split = false
    self:apply()
end

function split_screen:apply()
    self.first_camera.viewport = self.split and vec4(0, 0, 0.5, 1) or vec4(0, 0, 1, 1)
    self.second_camera.viewport = vec4(0.5, 0, 0.5, 1)
    self.second_camera.enabled = self.split
end

function split_screen:on_update(dt)
    self.time = self.time + dt
    if self.time >= self.period or input.was_action_pressed("views_demo_switch") then
        self.time = 0
        self.split = not self.split
        self:apply()
    end
end

return split_screen
