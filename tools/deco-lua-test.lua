#!/usr/bin/env luajit
---------------------------------------------------------------------------
-- Unit checks for assets/deco/init.lua and assets/deco/color.lua.
--
-- Run from the repository root:
--     luajit tools/deco-lua-test.lua
--
-- Exits 0 when every case matches, 1 otherwise. LuaJIT 2.1 is the
-- interpreter the compositor embeds; the system lua is not.
---------------------------------------------------------------------------

-- "assets/?/init.lua" is what resolves require("deco") to
-- assets/deco/init.lua. LuaJIT's default path has no "./?/init.lua" entry.
package.path = "assets/?.lua;assets/?/init.lua;assets/vendor/awesome/?.lua;"
    .. package.path

local failures = 0
local checks = 0

local function report(ok, what, detail)
    checks = checks + 1
    if not ok then
        failures = failures + 1
        io.write("FAIL ", what, " -- ", tostring(detail), "\n")
    end
end

local function near(a, b)
    return type(a) == "number" and type(b) == "number" and math.abs(a - b) < 1e-12
end

---------------------------------------------------------------------------
-- Shapes: count what the wrapper re-exports against the vendored module.
---------------------------------------------------------------------------

local deco = require("deco")
local vendored = require("shape")

local vendored_count = 0
for _, fn in pairs(vendored) do
    if type(fn) == "function" then
        vendored_count = vendored_count + 1
    end
end

local wrapper_count = 0
local missing = {}
for name, fn in pairs(vendored) do
    if type(fn) == "function" then
        if deco.shape[name] == fn then
            wrapper_count = wrapper_count + 1
        else
            missing[#missing + 1] = name
        end
    end
end

report(wrapper_count == vendored_count, "shape re-export count",
    wrapper_count .. " reachable of " .. vendored_count
    .. ", missing: " .. table.concat(missing, ", "))
report(deco.shape_count == vendored_count, "deco.shape_count",
    tostring(deco.shape_count))
report(deco.shape_paints_directly.radial_progress == true,
    "radial_progress flagged as painting directly", nil)

io.write(string.format("SHAPES: wrapper=%d vendored=%d missing=%d\n",
    wrapper_count, vendored_count, #missing))

-- contracts/lua-api.md section 7 imports the shapes as their own module.
-- Both spellings must reach the same table.
report(require("deco.shape") == deco.shape,
    "require(\"deco.shape\") is the same table as deco.shape", nil)
report(require("deco.color") == deco.color,
    "require(\"deco.color\") is the same table as deco.color", nil)

---------------------------------------------------------------------------
-- Colour: hex forms.
---------------------------------------------------------------------------

local color = require("deco.color")

-- { input, r, g, b, a }
local hex_cases = {
    { "#f00",       1,        0,         0,        1 },
    { "#0f08",      0,        1,         0,        8 / 15 },
    { "#0066cc",    0,        102 / 255, 204 / 255, 1 },
    { "#0066ccff",  0,        102 / 255, 204 / 255, 1 },
    { "#000000",    0,        0,         0,        1 },
    { "#00000000",  0,        0,         0,        0 },
    { "#ffffff",    1,        1,         1,        1 },
    { "#FFFFFF",    1,        1,         1,        1 },
    -- 9 digits: three channels of three.
    { "#000fff000", 0,        1,         0,        1 },
    -- 12 digits divide by both 3 and 4. Upstream tests 3 first, so this is
    -- three channels of four, not four channels of three.
    { "#000f000f0000", 15 / 65535, 15 / 65535, 0, 1 },
    -- 16 digits: four channels of four.
    { "#ffff0000000000ff", 1, 0, 0, 255 / 65535 },
}

for _, case in ipairs(hex_cases) do
    local r, g, b, a = color.parse_color(case[1])
    local ok = near(r, case[2]) and near(g, case[3]) and near(b, case[4])
        and near(a, case[5])
    report(ok, "parse_color(" .. case[1] .. ")",
        tostring(r) .. "," .. tostring(g) .. "," .. tostring(b) .. "," .. tostring(a))
end

---------------------------------------------------------------------------
-- Colour: malformed input is rejected, and never as black.
---------------------------------------------------------------------------

local bad_hex = {
    "#", "#f", "#ff", "#fffff", "#fffffff", "#ffffffffff",
    "#ffffffffffffffffffff",  -- 20 digits: four channels of five, too many
    "#ggg", "#12g", "0066cc", "red", "rgb(1,2,3)", "", " #ff0000",
    nil, 42, {}, true,
}

-- A nil literal in the middle of the constructor still occupies its
-- positional index, so walk the range rather than using ipairs.
for i = 1, 18 do
    local input = bad_hex[i]
    local r, err = color.parse_color(input)
    report(r == nil, "parse_color rejects " .. string.format("%q", tostring(input)),
        "returned " .. tostring(r))
    report(type(err) == "string" and #err > 0,
        "parse_color explains " .. string.format("%q", tostring(input)), err)
end

-- The failure this gate exists for: a bad hex must not come back as black.
local black_r, black_g, black_b, black_a = color.parse_color("#gg")
report(black_r == nil, "bad hex is not silently black",
    tostring(black_r) .. "," .. tostring(black_g) .. ","
    .. tostring(black_b) .. "," .. tostring(black_a))
local desc = color.parse("#gg")
report(desc == nil, "color.parse of a bad hex is not a black descriptor",
    type(desc) == "table" and desc.type or tostring(desc))

---------------------------------------------------------------------------
-- Colour: the "x0,y0:x1,y1:stops" gradient grammar.
---------------------------------------------------------------------------

local lin = color.parse("linear:0,0:0,32:0,#ff0000:1,#0000ff")
report(type(lin) == "table" and lin.type == "linear", "linear parses", lin)
if type(lin) == "table" then
    report(lin.from[1] == 0 and lin.from[2] == 0 and #lin.from == 2,
        "linear from", table.concat(lin.from, ","))
    report(lin.to[1] == 0 and lin.to[2] == 32 and #lin.to == 2,
        "linear to", table.concat(lin.to, ","))
    report(#lin.stops == 2, "linear stop count", #lin.stops)
    report(lin.stops[1].offset == 0 and near(lin.stops[1].r, 1)
        and near(lin.stops[1].g, 0) and near(lin.stops[1].b, 0)
        and near(lin.stops[1].a, 1), "linear stop 1", nil)
    report(lin.stops[2].offset == 1 and near(lin.stops[2].b, 1),
        "linear stop 2", nil)
end

local rad = color.parse("radial:50,50,10:55,55,30:0,#ff0000:0.5,#00ff00:1,#0000ff")
report(type(rad) == "table" and rad.type == "radial", "radial parses", rad)
if type(rad) == "table" then
    report(#rad.from == 3 and rad.from[3] == 10, "radial from", nil)
    report(#rad.to == 3 and rad.to[3] == 30, "radial to", nil)
    report(#rad.stops == 3 and rad.stops[2].offset == 0.5, "radial stops", nil)
end

local neg = color.parse("linear:-5,0.5:10,0:0,#000:1,#fff")
report(type(neg) == "table" and neg.from[1] == -5 and neg.from[2] == 0.5,
    "linear accepts negative and fractional coordinates", neg)

local spaced = color.parse("linear:0, 0 : 0, 32 : 0, #000 : 1, #fff")
report(type(spaced) == "table" and #spaced.stops == 2,
    "linear tolerates spaces around the separators", spaced)

local solid = color.parse("solid:#ff0000")
report(type(solid) == "table" and solid.type == "solid" and near(solid.r, 1),
    "solid: prefix", solid)

local bare = color.parse("#0066cc")
report(type(bare) == "table" and bare.type == "solid" and near(bare.g, 102 / 255),
    "bare hex is a solid descriptor", bare)

local bad_specs = {
    "linear:0,0:0,32",                          -- no stops
    "linear:0,0:0,32:0,#ff0000",                -- one stop paints nothing
    "linear:0,0,0:0,32:0,#000:1,#fff",          -- three numbers in a linear point
    "radial:0,0:0,32:0,#000:1,#fff",            -- two numbers in a radial point
    "linear:0,0:0,32:2,#000:1,#fff",            -- offset outside 0..1
    "linear:0,0:0,32:-1,#000:1,#fff",           -- offset outside 0..1
    "linear:0,0:0,32:x,#000:1,#fff",            -- offset is not a number
    "linear:0,0:0,32:0,#zz:1,#fff",             -- stop colour is not hex
    "linear:0,0:0,32:0,red:1,#fff",             -- named stop colour
    "png:/tmp/some.png",                        -- no image loader here
    "conic:0,0:1,1:0,#000:1,#fff",              -- unknown type
    "solid:red",                                -- named colour behind solid:
}

for _, spec in ipairs(bad_specs) do
    local out, err = color.parse(spec)
    report(out == nil, "parse rejects " .. string.format("%q", spec),
        type(out) == "table" and out.type or tostring(out))
    report(type(err) == "string" and #err > 0,
        "parse explains " .. string.format("%q", spec), err)
end

for _, spec in ipairs({ 42, {}, true }) do
    local out, err = color.parse(spec)
    report(out == nil and type(err) == "string",
        "parse rejects a " .. type(spec), tostring(out))
end
local nil_out, nil_err = color.parse(nil)
report(nil_out == nil and type(nil_err) == "string",
    "parse rejects nil instead of defaulting to black", tostring(nil_out))

---------------------------------------------------------------------------

io.write(string.format("RESULT: %d checks, %d failed\n", checks, failures))
if failures > 0 then
    os.exit(1)
end
os.exit(0)
