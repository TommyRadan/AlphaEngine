-- A scroll view, laid out in ui/scroll_view.ui.json: a column of coloured
-- rows, wider and taller than a viewport framed at the centre of the
-- drawable, scrolling down and back up through it. The viewport clips its
-- children, so no row spills past its edges. The UI clip demo
-- (projects/ui_clip) runs it on its root.
local scroll_view = {
    properties = {
        layout = "ui/scroll_view.ui.json",
        period = 6.0, -- seconds per sweep down and back up
    },
}

function scroll_view:on_start()
    local ui = self.node:load_ui(self.layout)
    -- The rows, row_0 onwards, where the document's vertical layout stacks them: the column unscrolled.
    self.rows = {}
    self.tops = {}
    while true do
        local row = ui:widget("row_" .. #self.rows)
        if not row then
            break
        end
        self.rows[#self.rows + 1] = row
        self.tops[#self.tops + 1] = row.position
    end
    -- How far the column scrolls: until the bottom of the last row's pitch meets the bottom of the viewport.
    local pitch = self.tops[2].y - self.tops[1].y
    self.range = pitch * #self.rows - ui:widget("viewport").size.y
    self.time = 0
end

function scroll_view:on_update(dt)
    self.time = self.time + dt
    local phase = 0.5 - 0.5 * math.cos(self.time * 2 * math.pi / self.period)
    local scroll = vec2(0, self.range * phase)
    for index, row in ipairs(self.rows) do
        row.position = self.tops[index] - scroll
    end
end

return scroll_view
