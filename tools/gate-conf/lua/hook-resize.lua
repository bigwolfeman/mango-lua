---------------------------------------------------------------------------
-- T092: on_client_resize fires once a window has settled, not while it moves,
-- and is rate-limited in C.
--
-- The handler records nothing but a count and the geometry it was handed, so
-- an event that fired at frame rate shows up as a count and not as a feeling.
---------------------------------------------------------------------------

COUNT = 0
BASE = 0

mango.on("on_client_resize", function(c)
    COUNT = COUNT + 1
    mango.log("PROBE resize n=" .. COUNT
        .. " title=" .. tostring(c and c.title)
        .. " geom=" .. tostring(c and c.geom and c.geom.x)
        .. "," .. tostring(c and c.geom and c.geom.y)
        .. "+" .. tostring(c and c.geom and c.geom.w)
        .. "x" .. tostring(c and c.geom and c.geom.h))
end)

-- Called once the windows are up and before the measured motion starts, so
-- every count below is relative to a known zero rather than to whatever the
-- map path happened to deliver.
function mark()
    BASE = COUNT
    mango.log("PROBE resize_mark base=" .. BASE)
end

function report()
    mango.log("PROBE resize_total=" .. COUNT .. " since_mark=" .. (COUNT - BASE))
end

-- A second handler on the same event, to show the throttle is per event and
-- not per handler: both must see exactly the same number of calls.
SECOND = 0
mango.on("on_client_resize", function(_)
    SECOND = SECOND + 1
end)

function report_second()
    mango.log("PROBE resize_second=" .. SECOND)
end
