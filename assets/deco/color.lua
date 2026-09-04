---------------------------------------------------------------------------
-- mango.deco.color -- colour and gradient parsing for decoration scripts.
--
-- This is a reimplementation of the parsing half of AwesomeWM's
-- lib/gears/color.lua (commit 0a5e50cf7ee214fae47159e0e976ab4a78d2ed4f). It
-- is not vendored: every create_*_pattern there wraps a Cairo constructor
-- reached through the GObject-introspection binding, and named colours route
-- through Pango. The compositor links neither. So this module parses and
-- returns plain numbers, and mango.deco.pattern.* builds the Cairo object.
--
--     local color = require("mango.deco.color")
--     local r, g, b, a = color.parse_color("#0066cc")     -- 0, 0.4, 0.8, 1
--     local spec = color.parse("linear:0,0:0,32:0,#000:1,#fff")
--
-- Every function reports a malformed input as nil plus a message. Nothing
-- falls back to black: a bad colour that renders as black is invisible in a
-- screenshot and cannot be debugged from one.
--
-- Grammar, kept compatible with the upstream one:
--   "#rgb" "#rgba" "#rrggbb" "#rrggbbaa"  and any hex whose digit count
--        divides into 3 or 4 channels of at most 4 digits each
--   "solid:<hex>"
--   "linear:x0,y0:x1,y1:<off>,<hex>:<off>,<hex>[:...]"
--   "radial:x0,y0,r0:x1,y1,r1:<off>,<hex>:<off>,<hex>[:...]"
--
-- Deliberate divergences from upstream, each to turn a silent wrong render
-- into a message:
--   * named colours ("red") are rejected; there is no Pango here
--   * "png:" patterns are rejected; there is no surface loader here
--   * a nil or non-string spec is rejected instead of defaulting to black
--   * a stop offset outside 0..1 is rejected instead of being clamped
--   * a gradient needs at least two stops; fewer paints nothing
--
-- Inherited ambiguity, preserved: a digit count that divides by both 3 and 4
-- (12 digits) is read as 3 channels of 4 digits, because upstream tests the
-- 3-channel case first.
---------------------------------------------------------------------------

local color = {}

local PREFIX = "deco.color: "

local function fail(fmt, ...)
    return nil, PREFIX .. string.format(fmt, ...)
end

--- Strip the prefix off a message that is about to be quoted inside another.
local function unprefix(message)
    return (tostring(message):gsub("^" .. PREFIX:gsub("%.", "%%."), ""))
end

--- Parse a hex colour into four components in 0..1.
-- @tparam string spec A hex colour such as "#0066cc" or "#0066ccff".
-- @treturn ?number red, or nil on a malformed input
-- @treturn number|string green, or the failure message when red is nil
-- @treturn number blue
-- @treturn number alpha, 1 when the input carries no alpha channel
function color.parse_color(spec)
    if type(spec) ~= "string" then
        return fail("colour must be a string, got %s", type(spec))
    end
    if not spec:match("^#%x+$") then
        return fail("%q is not a hex colour; named colours are unsupported, "
            .. "write #rgb, #rgba, #rrggbb or #rrggbbaa", spec)
    end

    local hex = spec:sub(2)
    local channels
    if #hex % 3 == 0 then
        channels = 3
    elseif #hex % 4 == 0 then
        channels = 4
    else
        return fail("%q has %d hex digits, which is not 3 or 4 equal channels",
            spec, #hex)
    end

    local per_channel = #hex / channels
    if per_channel > 4 then
        return fail("%q has %d hex digits per channel, at most 4 are allowed",
            spec, per_channel)
    end

    local divisor = (0x10 ^ per_channel) - 1
    local out = {}
    for i = 1, #hex, per_channel do
        out[#out + 1] = tonumber(hex:sub(i, i + per_channel - 1), 16) / divisor
    end
    if channels == 3 then
        out[4] = 1
    end
    return out[1], out[2], out[3], out[4]
end

--- Pull every number out of a string, in order.
local function numbers(text)
    local out = {}
    for match in text:gmatch("%-?%d+%.?%d*") do
        out[#out + 1] = tonumber(match)
    end
    return out
end

--- Parse the shared "from:to:stops" body of a linear or radial gradient.
-- @tparam string kind "linear" or "radial"
-- @tparam string body The spec with its "kind:" prefix already removed
-- @tparam number arity 2 coordinates per point for linear, 3 for radial
local function parse_gradient(kind, body, arity)
    local fields = {}
    for field in body:gmatch("[^:]+") do
        fields[#fields + 1] = field
    end
    if #fields < 4 then
        return fail("%s needs a start point, an end point and at least two "
            .. "stops, got %d colon-separated field(s)", kind, #fields)
    end

    local from, to = numbers(fields[1]), numbers(fields[2])
    if #from ~= arity or #to ~= arity then
        return fail("%s wants %d numbers per point, got %d and %d",
            kind, arity, #from, #to)
    end

    local stops = {}
    for i = 3, #fields do
        local at, hex = fields[i]:match("^%s*([^,]+),%s*(.-)%s*$")
        if not at then
            return fail("%s stop %d is %q, expected \"offset,#hex\"",
                kind, i - 2, fields[i])
        end
        local offset = tonumber(at)
        if not offset then
            return fail("%s stop %d has offset %q, which is not a number",
                kind, i - 2, at)
        end
        if offset < 0 or offset > 1 then
            return fail("%s stop %d has offset %s, outside 0..1",
                kind, i - 2, tostring(offset))
        end
        -- parse_color returns nil plus the message, so the second value is
        -- the message on failure and the green channel on success.
        local r, g, b, a = color.parse_color(hex)
        if r == nil then
            return fail("%s stop %d: %s", kind, i - 2, unprefix(g))
        end
        stops[#stops + 1] = { offset = offset, r = r, g = g, b = b, a = a }
    end

    return { type = kind, from = from, to = to, stops = stops }
end

--- Parse any colour spec into a descriptor that mango.deco.pattern consumes.
-- @tparam string spec A hex colour or a "type:arguments" pattern string.
-- @treturn ?table One of
--   { type = "solid",  r, g, b, a }
--   { type = "linear", from = {x0,y0},    to = {x1,y1},    stops = {...} }
--   { type = "radial", from = {x0,y0,r0}, to = {x1,y1,r1}, stops = {...} }
--   where each stop is { offset = n, r = n, g = n, b = n, a = n }.
--   nil on a malformed input.
-- @treturn string The failure message, when the first value is nil.
function color.parse(spec)
    if type(spec) ~= "string" then
        return fail("colour spec must be a string, got %s", type(spec))
    end

    local kind, body = spec:match("^(%a+):(.*)$")
    if kind == "linear" then
        return parse_gradient(kind, body, 2)
    elseif kind == "radial" then
        return parse_gradient(kind, body, 3)
    elseif kind == "png" then
        return fail("png patterns need an image loader this compositor does "
            .. "not have")
    elseif kind == "solid" then
        spec = body
    elseif kind then
        return fail("unknown colour type %q, expected solid, linear or radial",
            kind)
    end

    local r, g, b, a = color.parse_color(spec)
    if r == nil then
        return nil, tostring(g)
    end
    return { type = "solid", r = r, g = g, b = b, a = a }
end

return color
