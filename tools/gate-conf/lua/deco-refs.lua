---------------------------------------------------------------------------
-- The paint callback's registry reference is released when the decoration
-- dies, by either route: mango.deco.detach, or the client going away.
--
-- A leaked luaL_ref is invisible to LeakSanitizer, because the registry
-- lives inside the lua_State and is freed wholesale at lua_close. So this
-- measures it the only way Lua can: each attach gets its own closure, every
-- closure is also stored in a weak-valued table, and after a collection a
-- surviving closure means something still holds a strong reference to it.
-- The registry is the only candidate.
---------------------------------------------------------------------------

local WEAK = setmetatable({}, { __mode = "v" })
local N = 100
local HANDLES = {}

local function attach_many(client)
    for i = 1, N do
        -- A distinct closure per decoration, so one leaked ref pins one
        -- closure and the count reads as a number rather than 0 or all.
        local fn = function(cr, w, h)
            cr:set_source_rgba(0, 0, i / N, 1)
            cr:rectangle(0, 0, w, h)
            cr:fill()
        end
        WEAK[i] = fn
        local handle, err = mango.deco.attach(client.handle, {
            anchor = "overlay",
            standoff = -200,
            paint = fn,
        })
        if handle then
            HANDLES[#HANDLES + 1] = handle
        else
            mango.log("PROBE attach failed: " .. tostring(err))
        end
    end
end

local function alive()
    collectgarbage("collect")
    collectgarbage("collect")
    local n = 0
    for i = 1, N do
        if WEAK[i] then n = n + 1 end
    end
    return n
end

-- Route 1: explicit detach.
function detach_route()
    attach_many(mango.get_clients()[1])
    local before = alive()
    for _, handle in ipairs(HANDLES) do mango.deco.detach(handle) end
    HANDLES = {}
    mango.log("PROBE detach_route attached=" .. #WEAK
        .. " alive_before=" .. before .. " alive_after=" .. alive())
end

-- Route 2: the client is destroyed underneath them.
function attach_route()
    attach_many(mango.get_clients()[1])
    mango.log("PROBE attach_route alive_before=" .. alive())
end

function report_after_kill()
    mango.log("PROBE kill_route alive_after=" .. alive()
        .. " clients=" .. #mango.get_clients())
end
