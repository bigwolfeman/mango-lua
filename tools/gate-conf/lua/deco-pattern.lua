---------------------------------------------------------------------------
-- G9 / T078: pattern objects.
--
--   top     a linear gradient, red at 0 to blue at 1 across the strip. The
--           probe samples both ends, so a gradient that collapsed to one
--           colour, or ignored its stops, is visible.
--   bottom  a solid pattern that is dropped and garbage collected BEFORE
--           the fill that uses it. cairo_set_source() takes its own
--           reference, so the strip must still be green.
--
-- The refusals below are the ones cairo answers by latching an error status
-- on the object instead of failing the call, which then paints nothing and
-- reports nothing.
---------------------------------------------------------------------------

CHURN = false

function attach_all()
    local c = mango.get_clients()[1]

    mango.deco.attach(c.handle, {
        anchor = "top", extent = 24, standoff = 4,
        paint = function(cr, w, h)
            local g = mango.deco.pattern.linear(0, 0, w, 0)
            g:add_color_stop(0, 1, 0, 0, 1)
            g:add_color_stop(1, 0, 0, 1, 1)
            g:set_extend("pad")
            cr:set_source(g)
            cr:rectangle(0, 0, w, h)
            cr:fill()
        end,
    })

    mango.deco.attach(c.handle, {
        anchor = "bottom", extent = 24, standoff = 4,
        paint = function(cr, w, h)
            local p = mango.deco.pattern.solid(0, 1, 0, 1)
            cr:set_source(p)
            p = nil
            collectgarbage("collect")
            collectgarbage("collect")
            cr:rectangle(0, 0, w, h)
            cr:fill()
        end,
    })
end

-- __gc is not observable from Lua: once a pattern is collected there is
-- nothing left to ask. So make it observable to LeakSanitizer instead.
-- 5000 gradients with a colour stop each are several hundred kilobytes of
-- Cairo allocation; with __gc wired they are gone by the time this returns,
-- and without it they are all still there at exit.
function churn()
    CHURN = true
    for _ = 1, 5000 do
        local q = mango.deco.pattern.radial(0, 0, 0, 0, 0, 10)
        q:add_color_stop(0, 1, 1, 1, 1)
        q:add_color_stop(1, 0, 0, 0, 0)
    end
    collectgarbage("collect")
    collectgarbage("collect")
    mango.log("PROBE churned 5000 patterns")
end

function report()
    local solid = mango.deco.pattern.solid(1, 1, 1, 1)
    local ok1, err1 = pcall(function() solid:add_color_stop(0, 1, 0, 0, 1) end)
    local grad = mango.deco.pattern.linear(0, 0, 10, 0)
    local ok2, err2 = pcall(function() grad:set_extend("sideways") end)
    local ok3 = pcall(function() grad:set_extend("reflect") end)
    mango.log("PROBE stop_on_solid=" .. tostring(ok1) .. "|" .. tostring(err1))
    mango.log("PROBE bad_extend=" .. tostring(ok2) .. "|" .. tostring(err2))
    mango.log("PROBE good_extend=" .. tostring(ok3))
end
