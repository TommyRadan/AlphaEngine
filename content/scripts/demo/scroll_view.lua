-- A scroll view: a column of coloured rows, wider and taller than a
-- viewport framed at the centre of the drawable, scrolling down and back up
-- through it. Every row is clipped to the viewport, so nothing spills past
-- its edges. The UI clip demo (projects/ui_clip) runs it on its root.
local scroll_view = {
    properties = {
        rows = 10, -- rows in the column
        row_size = vec2(280, 36), -- pixels; wider than the viewport, so the clip shows on every edge
        row_pitch = 44.0, -- pixels from one row's top to the next one's
        viewport = vec2(240, 200), -- pixels
        border = 4.0, -- pixels of frame around the viewport
        period = 6.0, -- seconds per sweep down and back up
    },
}

local function rgb(r, g, b)
    return vec4(r / 255, g / 255, b / 255, 1)
end

-- The top of row index, from the viewport's centre, with the column scrolled by scroll pixels: the first row's
-- top sits at the viewport's top when the scroll is 0.
function scroll_view:row_top(index, scroll)
    return -self.viewport.y * 0.5 + index * self.row_pitch - scroll
end

function scroll_view:on_start()
    local scene = self.node:scene()
    -- The frame, a lighter rect a border wider than the viewport, unclipped; made first so the rows paint over it.
    self.node:add_panel({
        size = self.viewport + vec2(2, 2) * self.border,
        anchor = "center",
        pivot = "center",
        color = rgb(70, 70, 80),
    })
    scene:create_node("viewport", self.node):add_panel({
        size = self.viewport,
        anchor = "center",
        pivot = "center",
        color = rgb(16, 16, 20),
    })
    local content = scene:create_node("content", self.node)
    self.row_widgets = {}
    for index = 0, self.rows - 1 do
        -- A hue wheel down the column, so the scrolling reads at a glance.
        local hue = index / self.rows
        local function channel(offset)
            local value = 0.5 + 0.5 * math.cos(2 * math.pi * (hue + offset))
            return math.floor(40 + 200 * value + 0.5)
        end
        local row = scene:create_node("row_" .. index, content):add_panel({
            size = self.row_size,
            anchor = "center",
            pivot = "top",
            position = vec2(0, self:row_top(index, 0)),
            color = rgb(channel(0), channel(1 / 3), channel(2 / 3)),
        })
        row:set_clip({ anchor = "center", pivot = "center", size = self.viewport })
        self.row_widgets[#self.row_widgets + 1] = row
    end
    self.time = 0
end

function scroll_view:on_update(dt)
    self.time = self.time + dt
    local range = self.row_pitch * self.rows - self.viewport.y
    local phase = 0.5 - 0.5 * math.cos(self.time * 2 * math.pi / self.period)
    local scroll = range * phase
    for index, row in ipairs(self.row_widgets) do
        row.position = vec2(0, self:row_top(index - 1, scroll))
    end
end

return scroll_view
