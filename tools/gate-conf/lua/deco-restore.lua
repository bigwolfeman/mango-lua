---------------------------------------------------------------------------
-- G4 / T066: an unbalanced restore raises before Cairo ever sees it.
--
-- The pixels are the assertion. Cairo answers cairo_restore() on an empty
-- stack by latching CAIRO_STATUS_INVALID_RESTORE, after which every later
-- operation on that context is discarded in silence and the context cannot
-- be reset. So the decoration below deliberately over-restores, catches the
-- Lua error, and THEN paints its strip. With the guard the strip is there.
-- Without it the strip is gone and nothing anywhere says why, which is
-- exactly the failure mode the guard exists to prevent.
---------------------------------------------------------------------------

RESULT = "not run"

function attach_all()
    local clients = mango.get_clients()
    local handle, err = mango.deco.attach(clients[1].handle, {
        anchor = "top",
        extent = 24,
        standoff = 4,
        paint = function(cr, w, h)
            -- Balanced pair first: this must not raise.
            cr:save()
            cr:restore()

            local ok, msg = pcall(function() cr:restore() end)
            RESULT = tostring(ok) .. "|" .. tostring(msg)

            -- Leftover saves; the thunk unwinds them after this returns.
            cr:save()
            cr:save()
            cr:set_source_rgba(1, 0, 0, 1)
            cr:rectangle(0, 0, w, h)
            cr:fill()
        end,
    })
    if not handle then mango.log("PROBE attach failed: " .. tostring(err)) end
end

function report()
    mango.log("PROBE restore=" .. RESULT)
end
