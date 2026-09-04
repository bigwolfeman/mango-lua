---------------------------------------------------------------------------
-- G3 / T068: every mutating API raises inside a paint callback.
--
-- The list is contracts/lua-api.md §4 plus mango.spawn_pid, which is
-- mango.spawn with a return value, and mango.deco.attach/detach, which
-- mutate the very list client_draw_decorations() is iterating.
--
-- Each call is made with NO arguments. The paint guard is the first
-- statement of each function, so inside paint every one of them raises the
-- paint message; outside paint the same call gets as far as luaL_check and
-- raises an argument error instead. That difference is the control: a guard
-- that fired unconditionally, or a test that merely counted errors, would
-- read the same on both sides.
---------------------------------------------------------------------------

local GUARDED = {
    "focus", "set_tags", "resize", "close", "view_tag", "set_floating",
    "set_fullscreen", "set_layout", "move_to_monitor", "set_master",
    "swap_clients", "insert_after", "dispatch", "spawn", "spawn_pid",
}

local NEEDLE = "not allowed inside a paint callback"

local function count_refusals()
    local refused, total = 0, 0
    for _, name in ipairs(GUARDED) do
        total = total + 1
        local ok, err = pcall(mango[name])
        if not ok and tostring(err):find(NEEDLE, 1, true) then
            refused = refused + 1
        end
    end
    -- mango.deco.attach and .detach are guarded in lua_canvas.h for the same
    -- reason, so they belong in the same count.
    for _, name in ipairs({ "attach", "detach" }) do
        total = total + 1
        local ok, err = pcall(mango.deco[name])
        if not ok and tostring(err):find(NEEDLE, 1, true) then
            refused = refused + 1
        end
    end
    return refused, total
end

RESULT_IN_PAINT = "not run"
REAL_CLOSE = "not run"
CLIENTS_AT_PAINT = -1

function attach_all()
    local clients = mango.get_clients()
    local handle, err = mango.deco.attach(clients[1].handle, {
        anchor = "top",
        extent = 24,
        standoff = 4,
        paint = function(cr, w, h)
            local refused, total = count_refusals()
            RESULT_IN_PAINT = refused .. "/" .. total

            -- The real hazard, not an argument error: a destroy of a live
            -- client from inside the draw loop. mango.c walks `clients` with
            -- wl_list_for_each, not the _safe variant, so if this went
            -- through it would free the node that loop is standing on.
            local victim = mango.get_clients()[2]
            local ok, err = pcall(mango.close, victim.handle)
            REAL_CLOSE = tostring(ok) .. "|" .. tostring(err)
            CLIENTS_AT_PAINT = #mango.get_clients()
            cr:set_source_rgba(1, 0, 0, 1)
            cr:rectangle(0, 0, w, h)
            cr:fill()
        end,
    })
    if not handle then mango.log("PROBE attach failed: " .. tostring(err)) end
end

function report()
    -- Outside paint the same loop must refuse nothing: these calls fail on
    -- their arguments, which is a different message.
    local refused, total = count_refusals()
    mango.log("PROBE real_close=" .. REAL_CLOSE)
    mango.log("PROBE in_paint=" .. RESULT_IN_PAINT
        .. " outside=" .. refused .. "/" .. total
        .. " clients_at_paint=" .. CLIENTS_AT_PAINT
        .. " clients_now=" .. #mango.get_clients())
end
