-- Logs each browser event the web input harness checks for (scripts/run_web_game.mjs --input, with
-- tests/consumer/web_input/input.json): a key, a click, a touch, the pointer lock taken and left, the tab hidden
-- and shown again, and the audio unlocked; and a save, written on the first load and found after the page loads
-- again, which the browser keeps in IndexedDB. Each line starts with "web input: ".
local harness = { properties = {} }

local function heard(what)
    log.info("web input: " .. what)
end

function harness:on_start()
    events.on("key_down", function(event) heard("key_down " .. event.key) end)
    events.on("mouse_down", function(event) heard("mouse_down " .. event.button) end)
    events.on("pointer_lock_lost", function() heard("pointer_lock_lost") end)
    events.on("app_suspended", function() heard("app_suspended") end)
    events.on("app_resumed", function() heard("app_resumed") end)
    events.on("audio_unlocked", function() heard("audio_unlocked") end)
    events.on("fullscreen_changed", function(event) heard("fullscreen_changed " .. tostring(event.fullscreen)) end)
    events.on("save_written", function() heard("save written") end)
    if saves.exists("web_input") then
        heard("save found")
    else
        saves.save("web_input")
    end
    -- Asked for now, the pointer lock comes with the first click.
    window.set_relative_mouse(true)
    heard("ready")
end

function harness:on_update(dt)
    for _, touch in ipairs(input.touches()) do
        if touch.pressed then
            heard("touch")
        end
    end
end

return harness
