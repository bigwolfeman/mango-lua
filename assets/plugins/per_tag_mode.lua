-- plugins/per_tag_mode.lua
--
-- Per-tag output mode switching: when you view a tag on a monitor, the
-- compositor can switch that monitor to a different resolution/refresh rate.
-- Useful for e.g. running a "gaming" tag at 1080p144 and a "desktop" tag at
-- 4K60 on the same display.
--
-- This file is shipped as a blank template. Drop it into
-- ~/.config/mango/lua/plugins/ and edit the `per_tag` table below to fill in
-- your monitor names and desired modes. Use `mango.get_output_modes(name)`
-- from a running session to discover supported modes for a given output.
--
-- Example shape (leave empty to disable):
--   local per_tag = {
--       ["DP-1"] = {
--           [3] = { w = 1920, h = 1080, refresh_mhz = 144000 },
--           [4] = { w = 3840, h = 2160, refresh_mhz = 60000 },
--       },
--   }

local M = {}

local per_tag = {
    -- ["YOUR-OUTPUT-NAME"] = {
    --     [tag_number] = { w = 1920, h = 1080, refresh_mhz = 144000 },
    -- },
}

-- LuaJIT 2.1 exposes only the `bit` library; Lua 5.4 has native `&`/`<<`.
-- Avoid native bitop syntax so this file loads under either runtime.
local bit = rawget(_G, "bit") or rawget(_G, "bit32")
local band, lshift
if bit then
    band, lshift = bit.band, bit.lshift
else
    band = function(a, b)
        local r, p = 0, 1
        while a > 0 and b > 0 do
            if (a % 2) == 1 and (b % 2) == 1 then r = r + p end
            a = math.floor(a / 2); b = math.floor(b / 2); p = p * 2
        end
        return r
    end
    lshift = function(a, n) return a * (2 ^ n) end
end

local function first_set_bit(tags)
    for i = 1, 32 do
        if band(tags, lshift(1, i - 1)) ~= 0 then return i end
    end
    return nil
end

local function on_tag_view(mon, new_tags, _old_tags)
    if not mon or not mon.name then return end
    local config = per_tag[mon.name]
    if not config then return end

    local active = first_set_bit(new_tags)
    if not active then return end

    local mode = config[active]
    if not mode then return end

    local ok, err = mango.set_output_mode(mon.name, mode.w, mode.h, mode.refresh_mhz)
    if not ok then
        mango.log("per_tag_mode: set_output_mode failed for "
            .. mon.name .. ": " .. tostring(err))
    end
end

function M.setup()
    mango.on("on_tag_view", on_tag_view)
end

function M.teardown()
    -- Hook refs are cleared on reload; nothing external to release here.
end

return M
