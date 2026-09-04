---------------------------------------------------------------------------
-- G7 / T064: the documented-but-unimplemented spec fields are rejected by
-- name, never silently ignored.
--
-- The last case is the control. If attach simply refused everything, the
-- plain spec would fail too and the four refusals above would mean nothing.
---------------------------------------------------------------------------

function report()
    local c = mango.get_clients()[1]
    local base = { anchor = "top", extent = 24, paint = function() end }

    local function try(extra)
        local spec = {}
        for k, v in pairs(base) do spec[k] = v end
        for k, v in pairs(extra) do spec[k] = v end
        local handle, err = mango.deco.attach(c.handle, spec)
        if handle then
            mango.deco.detach(handle)
            return "accepted"
        end
        return tostring(err)
    end

    mango.log("PROBE on_click=" .. try({ on_click = function() end }))
    mango.log("PROBE on_enter=" .. try({ on_enter = function() end }))
    mango.log("PROBE on_leave=" .. try({ on_leave = function() end }))
    -- settle is ACCEPTED now (L5-POLISH G1); the curve inside it is not,
    -- and neither is a key nobody reads.
    mango.log("PROBE settle=" .. try({ settle = { duration = 100, delay = 40 } }))
    mango.log("PROBE settle_only_delay=" .. try({ settle = { delay = 40 } }))
    mango.log("PROBE settle_curve="
        .. try({ settle = { duration = 100, curve = { 0, 0, 1, 1 } } }))
    mango.log("PROBE settle_typo=" .. try({ settle = { dealy = 40 } }))
    mango.log("PROBE settle_not_table=" .. try({ settle = 100 }))
    mango.log("PROBE settle_bad_delay=" .. try({ settle = { delay = "soon" } }))
    mango.log("PROBE settle_delay_range=" .. try({ settle = { delay = 900 } }))
    mango.log("PROBE settle_duration_range="
        .. try({ settle = { duration = 5000 } }))
    mango.log("PROBE anchor_bad=" .. try({ anchor = "sideways" }))
    mango.log("PROBE no_paint=" .. try({ paint = false }))
    mango.log("PROBE zero_extent=" .. try({ extent = 0 }))
    mango.log("PROBE plain=" .. try({}))
end
