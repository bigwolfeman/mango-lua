---------------------------------------------------------------------------
-- G5 / T067: a cairo_t stashed by a script and used later raises.
--
-- Two axes are being tested and they fail for different reasons. STASHED is
-- used from a timer while the decoration is still alive, so the canvas
-- handle resolves and the EPOCH is what rejects it. STASHED_DEAD belongs to
-- a decoration that has since been detached, so the HANDLE is what rejects
-- it. A single-axis check would pass one of these and corrupt the heap on
-- the other.
---------------------------------------------------------------------------

STASHED = nil
STASHED_DEAD = nil
SAME_PAINT = "not run"
LATER = "not run"
DEAD = "not run"
DOOMED = nil

function attach_all()
    local clients = mango.get_clients()

    local handle = mango.deco.attach(clients[1].handle, {
        anchor = "top",
        extent = 24,
        standoff = 4,
        paint = function(cr, w, h)
            STASHED = cr
            -- Inside its own paint the very same object must work. If this
            -- failed, "used later raises" would prove nothing.
            local ok = pcall(function()
                cr:set_source_rgba(1, 0, 0, 1)
                cr:rectangle(0, 0, w, h)
                cr:fill()
            end)
            SAME_PAINT = tostring(ok)
        end,
    })
    if not handle then mango.log("PROBE attach failed") end

    -- A second decoration whose handle will be dead by the time its stashed
    -- context is used. Placed at the bottom so it cannot overlap the first.
    DOOMED = mango.deco.attach(clients[1].handle, {
        anchor = "bottom",
        extent = 24,
        standoff = 4,
        paint = function(cr, w, h)
            STASHED_DEAD = cr
            cr:set_source_rgba(0, 0, 1, 1)
            cr:rectangle(0, 0, w, h)
            cr:fill()
        end,
    })
end

function report()
    local ok, err = pcall(function() STASHED:rectangle(0, 0, 10, 10) end)
    LATER = tostring(ok) .. "|" .. tostring(err)

    mango.deco.detach(DOOMED)
    local ok2, err2 = pcall(function() STASHED_DEAD:fill() end)
    DEAD = tostring(ok2) .. "|" .. tostring(err2)

    mango.log("PROBE same_paint=" .. SAME_PAINT)
    mango.log("PROBE later=" .. LATER)
    mango.log("PROBE dead=" .. DEAD)
end
