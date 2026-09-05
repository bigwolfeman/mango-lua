---------------------------------------------------------------------------
-- Count paint-callback invocations, so a redraw is observable from outside.
--
-- FR-019 says a decoration must be redrawn when its window's display scale
-- changes. "Redrawn" means the paint callback runs again, so the callback
-- appends one line per invocation and the probe counts lines. Pixels cannot
-- settle this on their own: a decoration whose buffer was merely stretched to
-- the new scale looks almost the same as one re-rasterised at it.
---------------------------------------------------------------------------

local LOG = os.getenv("MANGO_PAINT_LOG") or "/tmp/deco-scale-paints.log"

mango.on("on_client_map", function(c)
    mango.deco.attach(c.handle, {
        anchor = "top",
        extent = 24,
        standoff = 4,
        paint = function(cr, w, h, state)
            local fh = io.open(LOG, "a")
            if fh then
                fh:write(string.format("%d %d\n", w, h))
                fh:close()
            end
            cr:set_source_rgba(1, 0.2, 0.6, 1)
            cr:rectangle(0, 0, w, h)
            cr:fill()
        end,
    })
end)
