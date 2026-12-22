-- SPDX-License-Identifier: MIT
-- Copyright (c) 2015-2026 Tomislav Radanovic

-- Draws the sky under the engine's atmosphere while the time_of_day
-- component runs a day, from the camera that looks to the sunrise while the
-- sun is in the east and from the one that looks to the sunset while it is
-- in the west. Logs the frame and the azimuth at which the sun's light
-- crosses the horizon, read from the way the light shines, not from the
-- component.
local day = {}

-- The altitude of the sun's centre as its upper edge reaches the horizon,
-- the air's refraction included, as sunrises and sunsets are published.
local horizon = -50 / 60

function day:on_start()
    render.set_atmosphere({})
    local scene = self.node:scene()
    self.sunrise = scene:find("sunrise camera"):camera()
    self.sunset = scene:find("sunset camera"):camera()
    self.sunset.enabled = false
    self.sun = scene:find("sun")
    self.frame = 0
end

function day:on_update(dt)
    -- The time of day turns the light after the scripts' updates: it stands
    -- where the last frame left it.
    local frame = self.frame
    self.frame = frame + 1
    if frame == 0 then
        return
    end
    local toward = -self.sun.forward
    self.sunrise.enabled = toward.x > 0
    self.sunset.enabled = toward.x <= 0

    local altitude = math.deg(math.asin(toward.z))
    local azimuth = math.deg(math.atan(toward.x, toward.y)) % 360
    if self.altitude ~= nil and (self.altitude < horizon) ~= (altitude < horizon) then
        local event = altitude < horizon and "sunset" or "sunrise"
        log.info(string.format("%s: frame %d, azimuth %.2f", event, frame, azimuth))
    end
    self.altitude = altitude
end

return day
