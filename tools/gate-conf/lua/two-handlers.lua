-- Gate probe for tasks.md T054-T057: does mango.on multiplex?
--
-- Under the old semantics the second registration unrefs the first, so only
-- handler B is ever seen. Both lines must appear after the fix.
local ha = mango.on("on_client_map", function(c)
    io.stderr:write("[probe] handler A saw client\n")
end)
local hb = mango.on("on_client_map", function(c)
    io.stderr:write("[probe] handler B saw client\n")
end)

io.stderr:write("[probe] handle A type " .. type(ha) ..
                ", handle B type " .. type(hb) .. "\n")

-- A handler that raises. The loop must continue past it, so C still runs.
mango.on("on_client_map", function(c) error("deliberate probe failure") end)
mango.on("on_client_map", function(c)
    io.stderr:write("[probe] handler C ran after a raising handler\n")
end)

-- mango.off must remove exactly one handler and leave the rest alone.
function probe_off_a()
    io.stderr:write("[probe] off(A) returned " .. tostring(mango.off(ha)) .. "\n")
    io.stderr:write("[probe] off(A) twice returned " .. tostring(mango.off(ha)) .. "\n")
end
