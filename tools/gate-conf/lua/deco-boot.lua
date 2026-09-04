---------------------------------------------------------------------------
-- A plugin that attaches its decorations at LOAD time, which is the shape
-- most real plugins take, and the case that catches a reload tearing down
-- the wrong state's decorations.
--
-- At startup this runs before any window exists, so it attaches nothing.
-- After `mmsg dispatch reload_config` the file runs again, this time with
-- windows on screen, inside the NEW Lua state while the OLD one is still
-- open. A teardown that destroyed every decoration rather than only the old
-- state's would delete these a moment after they were created, and the
-- capture would be empty.
---------------------------------------------------------------------------

local n = 0
for _, c in ipairs(mango.get_clients()) do
    local handle, err = mango.deco.attach(c.handle, {
        anchor = "top",
        extent = 24,
        standoff = 4,
        paint = function(cr, w, h)
            cr:set_source_rgba(1, 0, 0, 1)
            cr:rectangle(0, 0, w, h)
            cr:fill()
        end,
    })
    if handle then
        n = n + 1
    else
        mango.log("PROBE attach failed: " .. tostring(err))
    end
end
mango.log("PROBE boot_attached=" .. n)
