-- Quits when Escape is pressed. Quitting belongs to no object in the world,
-- so a demo scene carries this on its root node.
local quit_on_escape = {}

function quit_on_escape:on_start()
    events.on("key_down", function(event)
        if event.key == "escape" then
            engine.quit()
        end
    end)
end

return quit_on_escape
