-- Gate probe for tasks.md T056: does mango.off remove exactly one handler,
-- and do the survivors keep firing in registration order?
--
-- Four handlers on on_client_map. B is removed at load, which compacts the
-- row. D is registered afterwards and must fire LAST, not in the hole B left
-- behind: the contract says registration order, and a free-list would put D
-- ahead of C here. With one client mapped the log must read A, C, D in that
-- order, with no B.
local hA = mango.on("on_client_map", function(c) io.stderr:write("[probe] map A\n") end)
local hB = mango.on("on_client_map", function(c) io.stderr:write("[probe] map B\n") end)
local hC = mango.on("on_client_map", function(c) io.stderr:write("[probe] map C\n") end)

io.stderr:write("[probe] off(B) = " .. tostring(mango.off(hB)) .. "\n")
io.stderr:write("[probe] off(B) twice = " .. tostring(mango.off(hB)) .. "\n")
io.stderr:write("[probe] off(0) = " .. tostring(mango.off(0)) .. "\n")
io.stderr:write("[probe] off(garbage) = " .. tostring(mango.off(0x7FFFFFFF)) .. "\n")

-- Registered after the compaction; must still fire last.
local hD = mango.on("on_client_map", function(c) io.stderr:write("[probe] map D\n") end)

-- Removing a handler of one event must leave another event alone, even though
-- their generation counters run independently and collide numerically.
local hE = mango.on("on_status_change", function()
    io.stderr:write("[probe] status E\n")
end)
io.stderr:write("[probe] off(E) = " .. tostring(mango.off(hE)) .. "\n")
mango.on("on_status_change", function()
    io.stderr:write("[probe] status F\n")
end)

-- An unknown event registers nothing and returns nil rather than raising.
io.stderr:write("[probe] on(bogus event) = " ..
                type(mango.on("on_nonexistent", function() end)) .. "\n")

local _ = hA, hC
