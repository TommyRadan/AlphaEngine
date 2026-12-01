-- Makes the engine's procedural sky the scene's background and image-based
-- ambient while its node is enabled, and clears it when the node is
-- disabled or destroyed. The skybox demo (projects/skybox) runs it on its
-- root; the defaults are the engine's clear sky with its sun toward +X.
local sky = {
    properties = {
        face_size = 256, -- texels along each cube face's edge
        sun_direction = vec3(1, -0.35, 0.5), -- toward the sun
    },
}

function sky:on_enable()
    -- Built once: the convolutions behind an environment are not cheap.
    if not self.environment then
        self.environment = render.create_sky({ face_size = self.face_size, sun_direction = self.sun_direction })
    end
    render.set_environment(self.environment)
end

function sky:on_disable()
    render.set_environment(nil)
end

return sky
