-- Session save/restore plugin for mango-lua
--
-- Saves the current window layout (which apps are on which monitor/tag,
-- their tiling order, floating geometry, and terminal working dirs) to a
-- JSON file, and restores it by relaunching the apps and placing each
-- window back where it was.
--
--   SUPER+F2  — save session
--   SUPER+F3  — restore session
--   Autosave  — every 5 minutes (see notes below)
--
-- Drop this file in ~/.config/mango/lua/plugins/ and the default init.lua
-- loader will require it and call M.setup() on load.
--
-- The only thing you'll likely want to edit is the APP MAPPINGS section:
-- it maps a window's app_id to the command that launches it, and lists
-- apps that restore their own windows (browsers, chat clients). The stock
-- list covers common terminals and browsers — add your own apps there.

local M = {}

local SESSION_DIR       = os.getenv("HOME") .. "/.config/mango"
local SESSION_FILE      = SESSION_DIR .. "/session.json"
local AUTOSAVE_INTERVAL = 300  -- seconds
local BACKUP_KEEP       = 8

-- Autosave is DISARMED until the first manual save (F2), a completed
-- restore (F3), or 30 minutes of uptime. This prevents the poisoning
-- cycle where an autosave right after login overwrites a good session
-- with a nearly-empty or broken layout.
local autosave_armed = false

-- LuaJIT (5.1) doesn't have << operator; use bit library
local bit = rawget(_G, "bit") or require("bit")
local lshift = bit.lshift

-- =========================================================================
-- JSON encoder/decoder (self-contained, no deps)
-- =========================================================================
local json = {}

local function escape_str(s)
    return s:gsub('\\', '\\\\'):gsub('"', '\\"')
            :gsub('\n', '\\n'):gsub('\r', '\\r'):gsub('\t', '\\t')
end

local function encode(val, depth)
    depth = depth or 0
    local t = type(val)
    if t == "nil"     then return "null"
    elseif t == "boolean" then return tostring(val)
    elseif t == "number"  then
        if val ~= val then return "null" end
        return string.format("%.10g", val)
    elseif t == "string"  then return '"' .. escape_str(val) .. '"'
    elseif t == "table" then
        local is_array, n = true, 0
        for k, _ in pairs(val) do
            n = n + 1
            if type(k) ~= "number" or k ~= math.floor(k) or k < 1 then
                is_array = false; break
            end
        end
        if is_array and n == #val then
            local p = {}
            for _, v in ipairs(val) do p[#p+1] = encode(v, depth+1) end
            return "[" .. table.concat(p, ",") .. "]"
        else
            local p = {}
            for k, v in pairs(val) do
                if type(k) == "string" or type(k) == "number" then
                    p[#p+1] = '"' .. escape_str(tostring(k)) .. '":' .. encode(v, depth+1)
                end
            end
            return "{" .. table.concat(p, ",") .. "}"
        end
    end
    return "null"
end

local function decode(s)
    local pos = 1
    local function skip_ws()
        while pos <= #s and s:sub(pos,pos):match("%s") do pos = pos + 1 end
    end
    local parse_value
    local function parse_string()
        pos = pos + 1
        local r = {}
        while pos <= #s do
            local c = s:sub(pos, pos)
            if c == '"' then pos = pos + 1; return table.concat(r) end
            if c == '\\' then
                pos = pos + 1; local e = s:sub(pos, pos)
                if e == 'n' then r[#r+1] = '\n' elseif e == 't' then r[#r+1] = '\t'
                else r[#r+1] = e end
            else r[#r+1] = c end
            pos = pos + 1
        end
        error("Unterminated string")
    end
    local function parse_array(d)
        pos = pos + 1; local arr = {}; skip_ws()
        if s:sub(pos,pos) == ']' then pos = pos + 1; return arr end
        while true do
            skip_ws(); arr[#arr+1] = parse_value(d+1); skip_ws()
            local c = s:sub(pos, pos)
            if c == ']' then pos = pos + 1; return arr
            elseif c == ',' then pos = pos + 1
            else error("Expected , or ] at " .. pos) end
        end
    end
    local function parse_object(d)
        pos = pos + 1; local obj = {}; skip_ws()
        if s:sub(pos,pos) == '}' then pos = pos + 1; return obj end
        while true do
            skip_ws(); local key = parse_string(); skip_ws()
            if s:sub(pos,pos) ~= ':' then error("Expected :") end
            pos = pos + 1; skip_ws(); obj[key] = parse_value(d+1); skip_ws()
            local c = s:sub(pos, pos)
            if c == '}' then pos = pos + 1; return obj
            elseif c == ',' then pos = pos + 1
            else error("Expected , or }") end
        end
    end
    parse_value = function(d)
        d = d or 0
        if d > 50 then error("JSON too deep") end
        skip_ws(); local c = s:sub(pos, pos)
        if c == '"' then return parse_string()
        elseif c == '[' then return parse_array(d)
        elseif c == '{' then return parse_object(d)
        elseif s:sub(pos, pos+3) == "true"  then pos = pos + 4; return true
        elseif s:sub(pos, pos+4) == "false" then pos = pos + 5; return false
        elseif s:sub(pos, pos+3) == "null"  then pos = pos + 4; return nil
        else
            local n = s:match("^-?%d+%.?%d*[eE]?[+-]?%d*", pos)
            if n then pos = pos + #n; return tonumber(n) end
            error("Unexpected '" .. c .. "' at " .. pos)
        end
    end
    local ok, result = pcall(parse_value)
    if not ok then mango.log("json error: " .. tostring(result)); return nil end
    return result
end

json.encode = encode
json.decode = decode

-- =========================================================================
-- CWD resolution: for terminals, walk children to find the shell's CWD
-- =========================================================================
local terminal_appids = {
    kitty = true, foot = true, alacritty = true,
    ["com.mitchellh.ghostty"] = true, wezterm = true,
}

local function get_shell_cwd(pid)
    if not pid or pid <= 0 then return nil end

    local children_path = "/proc/" .. pid .. "/task/" .. pid .. "/children"
    local f = io.open(children_path, "r")
    if f then
        local children_str = f:read("*a")
        f:close()
        for child_pid in children_str:gmatch("%d+") do
            local comm_path = "/proc/" .. child_pid .. "/comm"
            local cf = io.open(comm_path, "r")
            if cf then
                local comm = cf:read("*l") or ""
                cf:close()
                if comm:match("fish") or comm:match("bash") or comm:match("zsh")
                   or comm:match("sh$") or comm:match("nu$") then
                    local cwd = mango.readlink("/proc/" .. child_pid .. "/cwd")
                    if cwd then return cwd end
                end
            end
        end
    end

    return mango.readlink("/proc/" .. pid .. "/cwd")
end

local function get_cwd(client)
    if terminal_appids[client.app_id] then
        return get_shell_cwd(client.pid)
    end
    return mango.readlink("/proc/" .. client.pid .. "/cwd")
end

-- =========================================================================
-- APP MAPPINGS — edit this section for your own apps
--
-- Two tables drive how apps are relaunched on restore:
--
--   session_managed_apps : apps that restore their OWN windows when
--       launched once (browsers, chat clients). We launch them a single
--       time and match their windows by app_id + title rather than by PID.
--
--   launch_cmds : maps an app_id to the command that launches it. Only
--       needed when the app_id differs from the executable name, or when
--       the launch needs arguments (e.g. a terminal's working directory).
--       Apps not listed here are launched by running their app_id verbatim.
--
-- To find an app's app_id, focus its window and run:
--   mmsg get focusing-client     (look at the "appid" field)
-- =========================================================================

-- Apps that manage their own session (launch once, multiple windows appear).
local session_managed_apps = {
    firefox = true, ["org.mozilla.firefox"] = true,
    chromium = true, ["google-chrome"] = true,
    -- Add chat/electron apps that reopen their own windows, e.g.:
    --   discord = true, vesktop = true, ["org.telegram.desktop"] = true,
}

-- How to launch each app_id. Each entry is a function of the saved client
-- (so terminals can be reopened in their original working directory).
local launch_cmds = {
    kitty    = function(c)
        return "kitty --directory " .. (c.cwd or os.getenv("HOME"))
    end,
    ["com.mitchellh.ghostty"] = function(c)
        return "ghostty --working-directory=" .. (c.cwd or os.getenv("HOME"))
    end,
    foot     = function(c)
        return "foot --working-directory=" .. (c.cwd or os.getenv("HOME"))
    end,
    firefox  = function(_) return "firefox" end,
    ["org.mozilla.firefox"] = function(_) return "firefox" end,

    -- Pattern for apps whose app_id != executable name. For example, many
    -- KDE apps report an app_id like "org.kde.dolphin" but launch as
    -- "dolphin", and Chrome reports "google-chrome" but launches as
    -- "google-chrome-stable":
    --   ["org.kde.dolphin"] = function(_) return "dolphin" end,
    --   ["google-chrome"]   = function(_) return "google-chrome-stable" end,
}

local function get_launch_cmd(c)
    local fn = launch_cmds[c.app_id]
    if fn then return fn(c) end
    return c.app_id
end

-- =========================================================================
-- Backup rotation: copy session.json → session-bak-<ts>.json before each
-- overwrite (rate-limited), prune to BACKUP_KEEP. Timestamped names sort
-- lexicographically, so table.sort gives chronological order.
-- =========================================================================
local last_backup_time = 0

local function rotate_backup()
    local f = io.open(SESSION_FILE, "r")
    if not f then return end
    local old = f:read("*a")
    f:close()
    if not old or #old == 0 then return end

    local now = os.time()
    if now - last_backup_time < 1800 then return end
    last_backup_time = now

    local bpath = SESSION_DIR .. "/session-bak-"
                  .. os.date("%Y%m%d-%H%M%S") .. ".json"
    local bf = io.open(bpath, "w")
    if bf then
        bf:write(old)
        bf:close()
    end

    local entries = mango.list_dir(SESSION_DIR)
    if entries then
        local baks = {}
        for _, name in ipairs(entries) do
            if name:match("^session%-bak%-%d+%-%d+%.json$") then
                baks[#baks + 1] = name
            end
        end
        table.sort(baks)
        for i = 1, #baks - BACKUP_KEEP do
            os.remove(SESSION_DIR .. "/" .. baks[i])
        end
    end
end

-- =========================================================================
-- save_session()
-- =========================================================================
local function save_session()
    local session = { version = 2, timestamp = os.time(), monitors = {} }

    for _, mon in ipairs(mango.get_monitors()) do
        local mon_data = { name = mon.name, tags = {} }

        for tag = 1, 9 do
            local tag_mask = lshift(1, tag - 1)
            local clients = mango.get_clients({ monitor = mon.name, tag = tag_mask })
            if #clients > 0 then
                local pertag = mango.get_pertag(mon.name, tag)
                local tag_data = {
                    layout  = pertag and pertag.layout  or "tile",
                    nmaster = pertag and pertag.nmaster or 1,
                    mfact   = pertag and pertag.mfact   or 0.55,
                    clients = {},
                }
                table.sort(clients, function(a, b)
                    return (a.stack_index or 0) < (b.stack_index or 0)
                end)
                for _, c in ipairs(clients) do
                    table.insert(tag_data.clients, {
                        app_id      = c.app_id,
                        title       = c.title,
                        stack_index = c.stack_index,
                        is_floating = c.is_floating,
                        float_geom  = c.is_floating and c.float_geom or nil,
                        cwd         = get_cwd(c),
                        monitor     = mon.name,
                        tag         = tag,
                    })
                end
                mon_data.tags[tostring(tag)] = tag_data
            end
        end
        table.insert(session.monitors, mon_data)
    end

    -- Degenerate-layout check: if most windows sit on a single tag, this is
    -- probably the aftermath of a broken restore — warn loudly.
    local total, max_bucket = 0, 0
    for _, m in ipairs(session.monitors) do
        for _, td in pairs(m.tags) do
            total = total + #td.clients
            if #td.clients > max_bucket then max_bucket = #td.clients end
        end
    end
    if total >= 8 and max_bucket * 2 > total then
        mango.log("WARNING: save looks degenerate — " .. max_bucket .. "/"
                  .. total .. " windows on one tag (broken restore?)")
    end

    -- Rotate a timestamped backup of the existing file (max 1 per 30 min)
    -- before overwriting, so a bad save never destroys the only good copy.
    rotate_backup()

    local f, err = io.open(SESSION_FILE, "w")
    if not f then
        mango.log("save: cannot write " .. SESSION_FILE .. ": " .. tostring(err))
        return
    end
    f:write(json.encode(session))
    f:close()

    autosave_armed = true
    mango.log("saved " .. total .. " windows")
end

-- =========================================================================
-- restore_session()
--
-- Strategy:
--   1. Load session, build a "pending placement" queue
--   2. For session-managed apps: launch ONCE (they restore their own windows)
--   3. For terminals/other apps: launch via spawn_pid for PID-based matching
--   4. Register on_rule hook — fires inside applyrules() BEFORE setmon(),
--      so the compositor places the window correctly from the start
--   5. Match by PID ancestry (reliable 1:1 for spawned apps), fall back to
--      app_id + title for session-managed apps
--   6. on_client_map for post-placement adjustments (float geometry, stack)
--   7. After a timeout, clean up hooks
-- =========================================================================
local restore_pending = {}      -- array of pending entries
local restore_spawned_pids = {} -- spawned_pid → pending_index (for PID matching)
local restore_matched_handles = {} -- handle → true (skip re-fires from updatetitle/appid)
local restore_by_handle = {}    -- handle → pending entry (outcome verification)
local restore_hook_active = false
-- Handles returned by mango.on for the two restore hooks. mango.on appends, so
-- these have to be released with mango.off; re-registering does not replace.
local restore_rule_handle = nil
local restore_map_handle = nil

-- Release the restore hooks if they are registered. Idempotent: mango.off on a
-- stale handle returns false and removes nothing, and a second call is a no-op
-- because the handles are cleared here.
local function restore_hooks_release()
    if restore_rule_handle then
        mango.off(restore_rule_handle)
        restore_rule_handle = nil
    end
    if restore_map_handle then
        mango.off(restore_map_handle)
        restore_map_handle = nil
    end
end

-- Walk the client's PID ancestry to find a match against a spawned PID.
-- spawn_with_pid returns the direct child PID which becomes the app after exec.
-- For Electron apps, the window may be created by a renderer subprocess,
-- so we walk up the tree to find the original spawned process.
local function match_by_pid(client_pid)
    if not client_pid or client_pid <= 0 then return nil end

    -- Direct match: spawned PID == client PID (most common: direct exec)
    if restore_spawned_pids[client_pid] then
        return restore_spawned_pids[client_pid]
    end

    -- Ancestry match: walk up to find a spawned ancestor
    local ancestors = mango.proc_ancestors(client_pid)
    if ancestors then
        for _, ancestor_pid in ipairs(ancestors) do
            if restore_spawned_pids[ancestor_pid] then
                return restore_spawned_pids[ancestor_pid]
            end
        end
    end

    return nil
end

-- For session-managed apps (no PID available), match by app_id + title hint
local function match_by_appid(client)
    local best_idx = nil
    local best_score = -1

    for i, p in ipairs(restore_pending) do
        if not p.matched and p.app_id == client.app_id then
            local score = 0

            -- Title substring match (e.g., Firefox window titles)
            if client.title and client.title ~= "" and p.title and p.title ~= "" then
                -- Check if titles share meaningful content (ignore prefix/suffix noise)
                local client_words = {}
                for w in client.title:gmatch("%S+") do client_words[w:lower()] = true end
                local shared = 0
                for w in p.title:gmatch("%S+") do
                    if client_words[w:lower()] then shared = shared + 1 end
                end
                score = score + shared * 5
            end

            -- CWD match for terminals
            if terminal_appids[client.app_id] then
                local cwd = get_cwd(client)
                if cwd and p.cwd and cwd == p.cwd then
                    score = score + 20
                end
            end

            -- Tiebreaker: prefer lower stack_index (earlier in tiling order)
            score = score + (100 - (p.stack_index or 0))

            if score > best_score then
                best_score = score
                best_idx = i
            end
        end
    end

    return best_idx
end

-- on_rule hook: fires inside applyrules() BEFORE setmon().
-- Returning {tags, monitor, ...} makes the compositor place the window
-- correctly from the start — no post-hoc moves needed.
-- IMPORTANT: must always return `monitor` when returning tags, or setmon()
-- will overwrite our tags with the monitor's current visible tag.
local function on_restore_rule(c)
    if not restore_hook_active or not c then return nil end

    -- CRITICAL: skip pre-map fires. Apps like kitty set their title/app_id
    -- BEFORE mapping, which fires on_rule via updatetitle/updateappid while
    -- the client isn't placed yet. If we match then, the entry is consumed
    -- and the overrides get wiped by the commit/map sequence (commitnotify
    -- resets c->mon to NULL), so the real map-time applyrules falls through
    -- to selmon + current tag. A pre-map client isn't in the clients list
    -- yet, so its stack_index is -1.
    if (c.stack_index or -1) < 0 then return nil end

    -- Skip already-matched handles (re-fires from updatetitle/updateappid)
    if restore_matched_handles[c.handle] then return nil end

    -- Try PID-based match first (reliable 1:1 for spawned apps)
    local idx = match_by_pid(c.pid)

    -- Fallback: app_id + title matching (session-managed apps)
    if not idx then
        idx = match_by_appid(c)
    end

    if not idx then return nil end

    local p = restore_pending[idx]
    p.matched = true
    p.handle = c.handle
    restore_matched_handles[c.handle] = true
    restore_by_handle[c.handle] = p

    -- Remove from PID lookup if it was a PID match
    if p.spawned_pid then
        restore_spawned_pids[p.spawned_pid] = nil
    end

    local remaining = 0
    for _, pp in ipairs(restore_pending) do
        if not pp.matched then remaining = remaining + 1 end
    end
    mango.log("rule-placed [" .. p.app_id .. "] → " .. p.monitor
              .. " tag " .. p.tag .. " (" .. remaining .. " remaining)"
              .. " [at-fire: mon=" .. tostring(c.monitor)
              .. " tags=" .. tostring(c.tags)
              .. " si=" .. tostring(c.stack_index) .. "]")

    -- Build the override table. Must include monitor so applyrules()
    -- preserves our tags (see the c->rule_target_monitor check).
    local result = {
        tags    = lshift(1, p.tag - 1),
        monitor = p.monitor,
    }

    if p.is_floating then
        result.is_floating = true
        if p.float_geom then
            result.float_geom = p.float_geom
        end
    end

    return result
end

-- on_client_map hook: fires AFTER applyrules+setmon, i.e. after the
-- compositor has committed to a placement. Verify the OUTCOME against
-- what on_rule requested — and fix it if the C side overrode us.
local function on_restore_map(c)
    if not restore_hook_active or not c then return end

    local p = restore_by_handle[c.handle]
    if not p then return end

    local expected_mask = lshift(1, p.tag - 1)
    local mon_ok  = (c.monitor == p.monitor)
    local tags_ok = (c.tags == expected_mask)

    if mon_ok and tags_ok then
        mango.log("verified [" .. c.app_id .. "] on " .. p.monitor
                  .. " tag " .. p.tag)
        return
    end

    local am = mango.get_active_monitor()
    mango.log("MISMATCH [" .. c.app_id .. "] wanted " .. p.monitor
              .. " tag " .. p.tag .. ", got mon=" .. tostring(c.monitor)
              .. " tags=" .. tostring(c.tags)
              .. " [selmon=" .. tostring(am and am.name)
              .. " selmon_tags=" .. tostring(am and am.active_tags)
              .. "] — correcting")
    if not mon_ok then
        mango.move_to_monitor(c.handle, p.monitor)
    end
    mango.set_tags(c.handle, expected_mask)
end

local function restore_session()
    local f, err = io.open(SESSION_FILE, "r")
    if not f then
        mango.log("restore: no session (" .. tostring(err) .. ")")
        return
    end
    local raw = f:read("*a")
    f:close()

    local session = json.decode(raw)
    if not session then
        mango.log("restore: parse failed")
        return
    end

    -- Reset state
    restore_pending = {}
    restore_spawned_pids = {}
    restore_matched_handles = {}
    restore_by_handle = {}
    local launched = {}

    -- Pass 1: collect all pending entries and set per-tag config
    for _, mon in ipairs(session.monitors or {}) do
        for tag_str, tag_data in pairs(mon.tags or {}) do
            local tag = tonumber(tag_str)
            if not tag then goto continue_tag end

            if tag_data.layout then
                mango.set_layout(mon.name, tag_data.layout)
            end
            if tag_data.nmaster or tag_data.mfact then
                mango.set_pertag(mon.name, tag, {
                    nmaster = tag_data.nmaster,
                    mfact   = tag_data.mfact,
                })
            end

            local clients = tag_data.clients or {}
            table.sort(clients, function(a, b)
                return (a.stack_index or 0) < (b.stack_index or 0)
            end)

            for _, c in ipairs(clients) do
                table.insert(restore_pending, {
                    app_id      = c.app_id,
                    title       = c.title,
                    tag         = tag,
                    monitor     = mon.name,
                    stack_index = c.stack_index,
                    is_floating = c.is_floating,
                    float_geom  = c.float_geom,
                    cwd         = c.cwd,
                    matched     = false,
                    spawned_pid = nil,
                })
            end

            ::continue_tag::
        end
    end

    -- Activate hooks BEFORE spawning anything. Release first: a second restore
    -- before the first one's timeout would otherwise stack a duplicate pair of
    -- handlers, because mango.on appends.
    restore_hooks_release()
    restore_hook_active = true
    restore_rule_handle = mango.on("on_rule", on_restore_rule)
    restore_map_handle = mango.on("on_client_map", on_restore_map)

    -- Pass 2: launch apps. Use spawn_pid for non-session-managed apps
    -- to enable PID-based matching.
    for i, p in ipairs(restore_pending) do
        if session_managed_apps[p.app_id] then
            if not launched[p.app_id] then
                mango.spawn(get_launch_cmd(p))
                launched[p.app_id] = true
            end
        else
            local pid = mango.spawn_pid(get_launch_cmd(p))
            if pid then
                p.spawned_pid = pid
                restore_spawned_pids[pid] = i
            else
                mango.spawn(get_launch_cmd(p))
            end
        end
    end

    -- After a short delay, switch monitors to their first populated tag
    -- so restored windows are actually visible.
    mango.timer(3, function()
        -- Build a map of monitor → first populated tag from the session
        local mon_first_tag = {}
        for _, mon in ipairs(session.monitors or {}) do
            local lowest_tag = 10
            for tag_str, tag_data in pairs(mon.tags or {}) do
                local tag = tonumber(tag_str)
                if tag and tag < lowest_tag and tag_data.clients
                   and #tag_data.clients > 0 then
                    lowest_tag = tag
                end
            end
            if lowest_tag <= 9 then
                mon_first_tag[mon.name] = lowest_tag
            end
        end
        for mon_name, tag in pairs(mon_first_tag) do
            mango.view_tag(mon_name, tag)
        end
    end)

    -- Timeout: clean up hooks and report
    mango.timer(30, function()
        restore_hook_active = false
        local unmatched = 0
        for _, p in ipairs(restore_pending) do
            if not p.matched then
                unmatched = unmatched + 1
                mango.log("unmatched: [" .. p.app_id .. "] tag " .. p.tag
                          .. " mon " .. p.monitor)
            end
        end
        if unmatched == 0 then
            mango.log("restore complete — all windows placed")
        else
            mango.log("restore done — " .. unmatched .. " windows unmatched")
        end
        -- Clear hooks. This used to re-register no-op handlers, which was the
        -- old way to unregister; mango.on now appends, so that idiom would
        -- leave the real handlers running and add two permanent no-ops.
        restore_hooks_release()
        restore_pending = {}
        restore_spawned_pids = {}
        restore_matched_handles = {}
        restore_by_handle = {}
        -- The restored layout is now the state worth autosaving.
        autosave_armed = true
    end)

    mango.log("restore: " .. #restore_pending .. " placements queued ("
              .. "PID-tracked spawns, on_rule placement)")
end

-- Expose for IPC: `mmsg dispatch lua,session_save` / `lua,session_restore`
_G.session_save    = save_session
_G.session_restore = restore_session

-- =========================================================================
-- Plugin entry point
-- =========================================================================
function M.setup()
    mango.bind("SUPER+F2", save_session)
    mango.bind("SUPER+F3", restore_session)

    -- Autosave timer (gated by autosave_armed — see top of file)
    mango.timer(AUTOSAVE_INTERVAL, function()
        if restore_hook_active then return end
        if not autosave_armed then return end
        local clients = mango.get_clients()
        if #clients > 0 then
            save_session()
        end
    end, true)

    -- Arm autosave after 30 minutes of uptime even without F2/F3 — by then
    -- the current layout is the user's real working state.
    mango.timer(1800, function()
        autosave_armed = true
    end)

    mango.log("session plugin loaded — F2 save, F3 restore, autosave every "
              .. AUTOSAVE_INTERVAL .. "s (armed on first save/restore or 30m)")
end

return M
