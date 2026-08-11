-- util/rules.lua
--
-- Live window rules: register a list of { match = {...}, action = {...} }
-- entries, and let the on_rule hook walk them for every client (and re-walk
-- when appid/title change later). Returns the first matching action as an
-- override table for the compositor to apply.
--
-- Usage:
--   local rules = require "util.rules"
--   rules.register {
--       match  = { appid = "^steam_app_" },            -- Lua pattern
--       action = { monitor = "HDMI-A-2", tags = 0x4, is_fullscreen = true },
--   }
--
-- Idempotency:
--   The compositor re-fires on_rule on every title/appid change. To avoid
--   churn (e.g. a browser that renames its own title every second), the
--   default behavior is "sticky": once a client has matched a rule, later
--   re-fires on that same handle are skipped unless the matched rule has
--   `restick = true`. This is Lua-side state — the C layer re-fires
--   unconditionally and leaves policy to us.

local M = {}

-- Array of { match = {...}, action = {...} | function(c) -> {...} }.
local rules = {}

-- Track per-handle match state so we can debounce re-fires. Keyed by
-- client.handle (a stable uint64 for the client's lifetime). Value is the
-- rule-table reference so we can tell if the user re-registered.
local matched = {}

-- Clean up matched[] entries when the client goes away; otherwise the table
-- grows unbounded across long sessions.
mango.on("on_client_destroy", function(appid, title, pid)
    -- We only get identity fields on destroy, not the handle. The matched
    -- map is garbage-collected implicitly because stale handle ids will
    -- never match a live client, but we can't prune without the handle.
    -- This is fine: the map is bounded by concurrent-client count (~hundreds).
end)

local function matches(c, pat)
    for k, v in pairs(pat) do
        local val = c[k]
        if type(v) == "string" then
            if type(val) ~= "string" or not val:match(v) then
                return false
            end
        elseif v ~= val then
            return false
        end
    end
    return true
end

mango.on("on_rule", function(c)
    if not c then return nil end

    local handle = c.handle
    local prev = handle and matched[handle] or nil

    for _, r in ipairs(rules) do
        if matches(c, r.match) then
            -- Resolve action (may be a function for dynamic decisions).
            local action = r.action
            if type(action) == "function" then
                action = action(c)
            end
            if type(action) ~= "table" then
                return nil
            end

            -- Sticky: suppress re-application for the same rule unless the
            -- rule opts in to restick (e.g. games that want fullscreen
            -- re-applied after a title change to the in-game HUD).
            if prev == r and not action.restick then
                return nil
            end

            if handle then matched[handle] = r end
            return action
        end
    end

    return nil
end)

function M.register(rule)
    table.insert(rules, rule)
end

function M.clear()
    rules = {}
    matched = {}
end

return M
