---------------------------------------------------------------------------
-- G6 / T069: a paint that raises leaves the last good pixels on screen.
--
-- Sequence: attach and paint a red strip successfully, then flip a flag and
-- drive repeated repaints from a timer. Every one of those repaints raises.
-- What the capture must still show is the red strip, because a cleared
-- decoration is indistinguishable from one the author deliberately removed.
--
-- The timer runs faster than the one-second log window on purpose, so the
-- rate limit has something to suppress, and long enough to cross the
-- ten-consecutive-failure cutoff in canvas.c.
---------------------------------------------------------------------------

BREAK = false
HANDLE = nil
TICKS = 0

function attach_all()
    local clients = mango.get_clients()
    local err
    HANDLE, err = mango.deco.attach(clients[1].handle, {
        anchor = "top",
        extent = 24,
        standoff = 4,
        paint = function(cr, w, h)
            if BREAK then
                error("deliberate paint failure from the gate script")
            end
            cr:set_source_rgba(1, 0, 0, 1)
            cr:rectangle(0, 0, w, h)
            cr:fill()
        end,
    })
    if not HANDLE then mango.log("PROBE attach failed: " .. tostring(err)) end
end

function break_it()
    BREAK = true
    mango.timer(0.03, function()
        TICKS = TICKS + 1
        mango.deco.redraw(HANDLE)
    end, true)
    mango.log("PROBE breaking")
end
