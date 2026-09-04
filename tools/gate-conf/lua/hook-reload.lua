-- Gate probe for tasks.md T059: the reload snapshot and both unref loops
-- handle the 2-D slot array.
--
-- Refs belong to a specific lua_State. If the reload path unrefs a slot
-- against the wrong state, or misses slots past index 0, the registry is
-- corrupted and the handlers below either stop firing or fire the wrong
-- function. Two handlers per event, so a loop that only reaches slot 0 shows
-- up as a missing line rather than as silence.
--
-- Marker distinguishes the pre-reload run from the post-reload one. It lives
-- in a file because the Lua state is destroyed and rebuilt by the reload.
local marker = (os.getenv("HOME") or "/tmp") .. "/.mango-reload-probe"
local f = io.open(marker, "r")
local generation = 1
if f then
    generation = tonumber(f:read("*l") or "1") or 1
    generation = generation + 1
    f:close()
end
f = io.open(marker, "w")
f:write(tostring(generation))
f:close()

local tag = "gen" .. generation
io.stderr:write("[probe] load " .. tag .. "\n")

for _, slot in ipairs({ "one", "two" }) do
    mango.on("on_client_map", function(c)
        io.stderr:write("[probe] " .. tag .. " map " .. slot .. "\n")
    end)
    mango.on("on_status_change", function()
        io.stderr:write("[probe] " .. tag .. " status " .. slot .. "\n")
    end)
end

mango.on("on_before_reload", function()
    io.stderr:write("[probe] " .. tag .. " before_reload\n")
end)
mango.on("on_config_reload", function()
    io.stderr:write("[probe] " .. tag .. " config_reload\n")
end)

-- A handle minted before a reload must not resolve afterwards. Stash the raw
-- number so the next generation can try to remove a slot with it.
local stash = marker .. ".handle"
if generation == 1 then
    local h = mango.on("on_client_map", function(c)
        io.stderr:write("[probe] gen1 map victim\n")
    end)
    local hf = io.open(stash, "w")
    hf:write(tostring(h))
    hf:close()
else
    local hf = io.open(stash, "r")
    if hf then
        local h = tonumber(hf:read("*l") or "")
        hf:close()
        if h then
            io.stderr:write("[probe] " .. tag ..
                            " off(pre-reload handle) = " ..
                            tostring(mango.off(h)) .. "\n")
        end
    end
end

-- Driven by `mmsg dispatch lua,probe_spawn` after the reload: a client mapping
-- in the NEW state is what shows the surviving registry is intact. Both slots
-- of on_client_map must answer, not just slot 0.
function probe_spawn()
    io.stderr:write("[probe] " .. tag .. " spawning\n")
    mango.spawn("foot -e sleep 600")
end

-- generation 3 fails to load on purpose, so the compositor keeps generation 2
-- and restores its snapshot. Generation 2's handlers must survive that.
if generation >= 3 then
    error("[probe] deliberate reload failure for gen" .. generation)
end
