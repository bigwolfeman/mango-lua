---------------------------------------------------------------------------
-- L5-POLISH G1/G2: the per-decoration `settle` table, from a script.
--
-- Two decorations on ONE window, so they share the client's settle clock and
-- differ only in the shaping each asked for. The top one takes the global
-- deco_settle_* values; the bottom one overrides the delay.
--
-- `mmsg dispatch lua,attach_pair` attaches both with the override.
-- `mmsg dispatch lua,attach_flat` attaches both with NO settle table at all.
-- The second is the control: without it, a bottom decoration that lags could
-- be lagging because it is at the bottom, not because of the override.
---------------------------------------------------------------------------

DECOS = {}

local function strip(r, g, b)
    return function(cr, w, h, _)
        cr:set_source_rgba(r, g, b, 1)
        cr:rectangle(0, 0, w, h)
        cr:fill()
    end
end

local GLOBAL_PAINT = strip(1, 0, 0)   -- ff0000, top, global shaping
local OVERRIDE_PAINT = strip(0, 1, 0) -- 00ff00, bottom, per-decoration shaping

local function attach(spec)
    local c = mango.get_clients()[1]
    if not c then
        mango.log("PROBE settle_override: no client")
        return nil
    end
    spec.extent = 24
    spec.standoff = 4
    spec.layer = "below"
    local handle, err = mango.deco.attach(c.handle, spec)
    if not handle then
        mango.log("PROBE settle_override attach failed: " .. tostring(err))
        return nil
    end
    DECOS[#DECOS + 1] = handle
    return handle
end

local function pair(settle)
    local a = attach({ anchor = "top", paint = GLOBAL_PAINT })
    local b = attach({ anchor = "bottom", paint = OVERRIDE_PAINT,
                       settle = settle })
    mango.log("PROBE settle_override attached global=" .. tostring(a ~= nil)
        .. " other=" .. tostring(b ~= nil)
        .. " override=" .. tostring(settle ~= nil))
end

-- The bottom decoration holds still for 500ms, then eases over 200ms.
function attach_pair()
    pair({ delay = 500, duration = 200 })
end

-- The control: identical geometry, no override on either.
function attach_flat()
    pair(nil)
end
