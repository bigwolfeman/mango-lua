-- Gate probe for tasks.md T055: slot exhaustion is reported, not silently
-- dropped.
--
-- 16 registrations must succeed and the 17th must return nil after printing
-- the limit on stderr, the way mango.timer reports a full timer table. Freeing
-- one slot must then let exactly one more registration through, which is what
-- proves the 17th registered nothing rather than overwriting a slot.
local handles = {}
local nils = 0
for i = 1, 17 do
    local h = mango.on("on_status_change", function() end)
    if h == nil then
        nils = nils + 1
        io.stderr:write("[probe] registration " .. i .. " returned nil\n")
    else
        handles[#handles + 1] = h
    end
end
io.stderr:write("[probe] accepted " .. #handles .. " of 17, refused " ..
                nils .. "\n")

io.stderr:write("[probe] off(last) = " .. tostring(mango.off(handles[#handles]))
                .. "\n")
io.stderr:write("[probe] refill after off = " ..
                type(mango.on("on_status_change", function() end)) .. "\n")
io.stderr:write("[probe] refill again = " ..
                type(mango.on("on_status_change", function() end)) .. "\n")
