---------------------------------------------------------------------------
-- Lifetime: a config reload destroys every decoration.
--
-- This is not politeness. Every decoration holds a luaL_ref into the Lua
-- state the reload is about to close, and its paint callback would reach a
-- freed lua_State on the next frame. The reload happens BEFORE this file is
-- loaded again, so the handles below belong to the previous state and are
-- gone; the new copy of the script attaches nothing until asked.
--
-- The capture after the reload must show no strip at all.
---------------------------------------------------------------------------

DECOS = {}

function attach_all()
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
            DECOS[#DECOS + 1] = handle
            n = n + 1
        else
            mango.log("PROBE attach failed: " .. tostring(err))
        end
    end
    mango.log("PROBE attached=" .. n)
end

-- After a reload this runs in the NEW state, where DECOS is empty. A stale
-- handle from the old state must not resolve: the counter that feeds a
-- decoration handle never repeats, so nothing can take its place.
function check_stale()
    local stale = 0
    for h = 0, 8 do
        -- Slot 0 with the first few generations: the values the pre-reload
        -- decorations would have had.
        for g = 1, 8 do
            if mango.deco.detach(h * 4294967296 + g) then stale = stale + 1 end
        end
    end
    mango.log("PROBE stale_resolved=" .. stale .. " decos_in_new_state=" .. #DECOS)
end
