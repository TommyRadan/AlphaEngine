-- The UI animation fixture: a card that turns, grows, slides and changes colour in a loop, and a badge that fades in
-- and out by a transition each time the loop's event comes round. Under a fixed --frame-time every run draws the same
-- frames, which a capture of two runs checks.
local animate = {}

function animate:on_start()
    self.ui = self.node:load_ui("ui/menu.ui.json")
    self.shown = false
    self.ui:play("spin", {
        on_event = function()
            self.shown = not self.shown
            self.ui:widget("badge"):set_state("selected", self.shown)
        end,
    })
end

return animate
