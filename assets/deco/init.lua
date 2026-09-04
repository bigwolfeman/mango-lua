---------------------------------------------------------------------------
-- mango.deco -- the mango-owned decoration surface for Lua plugins.
--
-- This module is the only name a plugin imports. It re-exports the shape
-- painters vendored from AwesomeWM and the mango colour parser, so a
-- mango-owned shape is added by assigning into the table below rather than
-- by editing a vendored file. Every edit to a vendored file is a conflict
-- the next time it is re-vendored, so there are none.
--
--     local deco = require("mango.deco")
--     deco.shape.rounded_rect(cr, w, h, 6)
--     cr:fill()
--
-- Shape calling convention: context first, then width and height, then the
-- shape's own parameters. A shape only appends to the current path. The
-- caller chooses fill, stroke or clip.
--
-- One documented exception, inherited from upstream and preserved rather
-- than fixed: shape.radial_progress paints as it goes, with ten stroke
-- calls, so the caller must set the source and the line width before
-- calling it and must not stroke afterwards. deco.shape_paints_directly
-- names it.
--
-- Vendored files: assets/vendor/awesome/{shape,matrix}.lua, from AwesomeWM
-- commit 0a5e50cf7ee214fae47159e0e976ab4a78d2ed4f, GPL-2.0-or-later.
---------------------------------------------------------------------------

local deco = {}

-- The vendored shape.lua does require("matrix") at load time, so the vendor
-- directory has to be on package.path before shape.lua is required. Derive
-- the paths from this file's own location instead of demanding that every
-- caller set them. Prepending is idempotent: each entry is added once.
local function add_search_paths()
    local source = debug.getinfo(1, "S").source
    if source:sub(1, 1) ~= "@" then
        return
    end
    local dir = source:sub(2):match("^(.*)[/\\][^/\\]*$")
    if not dir then
        return
    end
    local base = dir .. "/.."
    for _, entry in ipairs({ base .. "/?.lua", base .. "/vendor/awesome/?.lua" }) do
        if not package.path:find(entry, 1, true) then
            package.path = entry .. ";" .. package.path
        end
    end
end

add_search_paths()

local ok, vendored = pcall(require, "shape")
if not ok then
    error("mango.deco: cannot load the vendored shape module. package.path is "
        .. package.path .. "\n" .. tostring(vendored), 0)
end

--- The shape painters vendored from AwesomeWM, as of the pinned commit.
-- This list exists so that a shape lost in a re-vendor fails loudly at load
-- time instead of becoming a nil call inside a draw handler. Functions that
-- upstream adds later are still re-exported; only a missing one is an error.
local VENDORED_SHAPES = {
    "arc",
    "arrow",
    "circle",
    "cross",
    "hexagon",
    "infobubble",
    "isosceles_triangle",
    "losange",
    "octogon",
    "parallelogram",
    "partial_squircle",
    "partially_rounded_rect",
    "pie",
    "powerline",
    "radial_progress",
    "rectangle",
    "rectangular_tag",
    "rounded_bar",
    "rounded_rect",
    "solid_rectangle_shadow",
    "squircle",
    "star",
    "transform",
}

local shape = {}
for name, fn in pairs(vendored) do
    if type(fn) == "function" then
        shape[name] = fn
    end
end

-- Add mango-owned shapes here. They follow the same convention: append to
-- the current path, paint nothing.

local missing = {}
for _, name in ipairs(VENDORED_SHAPES) do
    if type(shape[name]) ~= "function" then
        missing[#missing + 1] = name
    end
end
if #missing > 0 then
    error("mango.deco: the vendored shape module lost " .. #missing
        .. " shape(s): " .. table.concat(missing, ", "), 0)
end

--- Shape painters, keyed by name.
deco.shape = shape

--- Names of the shapes that paint instead of only building a path.
-- A canvas layer that picks fill or stroke for itself must check this table
-- first.
deco.shape_paints_directly = {
    radial_progress = true,
}

--- How many shapes are reachable through deco.shape.
-- Counted from the table at load time, not written down, so it tracks what
-- the wrapper really re-exports.
do
    local n = 0
    for _ in pairs(shape) do
        n = n + 1
    end
    deco.shape_count = n
end

--- Colour and gradient parsing. See assets/deco/color.lua.
deco.color = require("deco.color")

return deco
