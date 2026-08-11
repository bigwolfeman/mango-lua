-- util/spawn_target.lua
--
-- PID-based window targeting. Solves the "Steam/Proton game always spawns on
-- the leftmost monitor" problem: by the time Proton sets the real appid, the
-- window has already mapped and on_rule has already run against the wrong
-- appid. Since we know the exact pid we fork, we match by process ancestry
-- instead — the pid tree is stable the moment fork() returns.
--
-- Usage:
--   local spawn_target = require "util.spawn_target"
--   spawn_target.spawn_target("steam steam://rungameid/570", {
--       monitor = "HDMI-A-2",
--       tags = {3},
--       fullscreen = true,
--   })
--
-- After `require`, the helper is also exposed as `mango.spawn_target(cmd, tgt)`
-- so plugins don't all have to re-require it.

local M = {}

-- Pending launches, keyed by the pid we got back from mango.spawn_pid. Each
-- entry is a target table; we drop it the moment a descendant window maps
-- (or after the cleanup timer fires, whichever comes first).
local pending = {}

-- Expire stale entries so a spawn that never maps a window (crashed, denied
-- by rate limiter, etc.) doesn't leak memory forever. 30s is enough for
-- Steam's prelaunch dance but short enough that an unrelated later pid reuse
-- can't hit it.
local CLEANUP_SECONDS = 30

-- Bit-ops shim: LuaJIT 2.1 (default in this project) exposes only the
-- `bit` library; Lua 5.4 has native `|`/`<<` operators. Avoid the native
-- syntax so this file loads under either runtime. 32 tags is plenty
-- (mangowc is 9 by default), so staying in 32-bit range is fine.
local bit = rawget(_G, "bit") or rawget(_G, "bit32")
local bor, lshift
if bit then
    bor, lshift = bit.bor, bit.lshift
else
    bor = function(a, b) return a + b end      -- tags don't overlap in input
    lshift = function(a, n) return a * (2 ^ n) end
end

local function tags_to_mask(tags)
    local mask = 0
    for _, tag in ipairs(tags) do
        mask = bor(mask, lshift(1, tag - 1))   -- 1-based tag -> bitmask
    end
    return mask
end

local function apply_target(client, target)
    if target.monitor then
        pcall(mango.move_to_monitor, client.handle, target.monitor)
    end
    if target.tags then
        local mask = tags_to_mask(target.tags)
        if mask ~= 0 then
            pcall(mango.set_tags, client.handle, mask)
        end
    end
    if target.floating ~= nil then
        pcall(mango.set_floating, client.handle, target.floating)
    end
    if target.fullscreen then
        pcall(mango.set_fullscreen, client.handle, true)
    end
    if target.geom then
        local g = target.geom
        pcall(mango.resize, client.handle, g.x or 0, g.y or 0, g.w or 0, g.h or 0)
    end
end

function M.spawn_target(cmd, target)
    target = target or {}
    local pid = mango.spawn_pid(cmd)
    if not pid or pid <= 0 then
        mango.log("spawn_target: spawn_pid failed for: " .. tostring(cmd))
        return nil
    end
    pending[pid] = target
    -- Auto-expire so failed spawns don't pile up.
    mango.timer(CLEANUP_SECONDS, function()
        pending[pid] = nil
    end)
    return pid
end

-- Per-client-map handler: check the new client's pid and each ancestor pid
-- against `pending`. First match wins (the nearest ancestor is most likely
-- to be the intended parent launcher).
local function on_map(client)
    if not client or not client.pid or client.pid <= 0 then return end

    -- Fast path: the spawn we care about IS the client itself.
    local t = pending[client.pid]
    if t then
        pending[client.pid] = nil
        apply_target(client, t)
        return
    end

    -- Slow path: walk up the process tree. Steam/Proton typically has a
    -- long chain (steam -> reaper -> proton -> wine -> game).
    local ancestors = mango.proc_ancestors(client.pid)
    if not ancestors then return end
    for _, pid in ipairs(ancestors) do
        t = pending[pid]
        if t then
            pending[pid] = nil
            apply_target(client, t)
            return
        end
    end
end

mango.on("on_client_map", on_map)

-- Convenience alias so plugins can just call mango.spawn_target without
-- having to require the module first.
mango.spawn_target = M.spawn_target

return M
