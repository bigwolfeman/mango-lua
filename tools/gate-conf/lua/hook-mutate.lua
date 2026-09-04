-- Defect probe: mutating an event's handler list from inside its own dispatch.
--
-- The dispatch loop snapshots the handler functions before it calls any of
-- them, so a mango.on or mango.off from inside a handler must take effect from
-- the NEXT dispatch and must not corrupt the round in flight. Two clients are
-- mapped, so round 1 shows the snapshot holding and round 2 shows the change
-- having landed.
--
-- Round 1 must print: mut A1, mut B1, mut C1   (C removed but already
--                                               snapshotted; LATE not yet
--                                               registered)
-- Round 2 must print: mut A2, mut B2, mut LATE1 (C gone, LATE added)
--
-- Also covered: a handler that raises a non-string error must be reported by
-- type rather than handing NULL to printf, and must not stop the handlers
-- after it.
local round = 0
local hC

mango.on("on_client_map", function(c)
    round = round + 1
    io.stderr:write("[probe] mut A" .. round .. "\n")
    if round == 1 then
        io.stderr:write("[probe] mut off(C) mid-dispatch = " ..
                        tostring(mango.off(hC)) .. "\n")
        mango.on("on_client_map", function(cc)
            io.stderr:write("[probe] mut LATE" .. round .. "\n")
        end)
    end
end)

mango.on("on_client_map", function(c)
    error({ code = 42 }) -- non-string error object
end)

mango.on("on_client_map", function(c)
    io.stderr:write("[probe] mut B" .. round .. "\n")
end)

hC = mango.on("on_client_map", function(c)
    io.stderr:write("[probe] mut C" .. round .. "\n")
end)
