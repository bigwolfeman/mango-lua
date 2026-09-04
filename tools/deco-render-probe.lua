#!/usr/bin/env luajit
---------------------------------------------------------------------------
-- Prove that the shapes behind mango.deco.shape really draw.
--
-- Run from the repository root:
--     luajit tools/deco-render-probe.lua
--
-- The compositor reaches Cairo through C bindings that do not exist yet, so
-- this probe builds its own minimum context out of the LuaJIT FFI and
-- libcairo, renders into an ARGB32 image surface, and asserts on the
-- resulting pixels. Asserting that a call raised no error would prove
-- nothing: every shape here only appends to a path, so a shape that quietly
-- drew nothing would still "pass".
--
-- The shim below is also the shape of the contract the real binding has to
-- satisfy. Two parts of it are easy to get wrong and are covered here:
--   * cr:transform() receives a plain table of the six matrix components,
--     because the vendored matrix.lua no longer builds a Cairo matrix
--   * shape.radial_progress paints as it goes and must not be stroked again
--
-- Exits 0 when every assertion holds, 1 on a mismatch, and 2 when libcairo
-- cannot be loaded at all.
---------------------------------------------------------------------------

package.path = "assets/?.lua;assets/?/init.lua;assets/vendor/awesome/?.lua;"
    .. package.path

local ffi = require("ffi")
local bit = require("bit")

ffi.cdef [[
typedef struct _cairo cairo_t;
typedef struct _cairo_surface cairo_surface_t;
typedef struct { double xx, yx, xy, yy, x0, y0; } cairo_matrix_t;

cairo_surface_t *cairo_image_surface_create(int format, int width, int height);
cairo_t         *cairo_create(cairo_surface_t *target);
void             cairo_destroy(cairo_t *cr);
void             cairo_surface_destroy(cairo_surface_t *surface);
void             cairo_surface_flush(cairo_surface_t *surface);
unsigned char   *cairo_image_surface_get_data(cairo_surface_t *surface);
int              cairo_image_surface_get_stride(cairo_surface_t *surface);
int              cairo_status(cairo_t *cr);
const char      *cairo_status_to_string(int status);

void cairo_save(cairo_t *cr);
void cairo_restore(cairo_t *cr);
void cairo_move_to(cairo_t *cr, double x, double y);
void cairo_line_to(cairo_t *cr, double x, double y);
void cairo_rel_line_to(cairo_t *cr, double dx, double dy);
void cairo_close_path(cairo_t *cr);
void cairo_new_sub_path(cairo_t *cr);
void cairo_rectangle(cairo_t *cr, double x, double y, double w, double h);
void cairo_arc(cairo_t *cr, double xc, double yc, double r, double a1, double a2);
void cairo_arc_negative(cairo_t *cr, double xc, double yc, double r, double a1, double a2);
void cairo_translate(cairo_t *cr, double tx, double ty);
void cairo_rotate(cairo_t *cr, double angle);
void cairo_transform(cairo_t *cr, const cairo_matrix_t *matrix);
void cairo_set_source_rgba(cairo_t *cr, double r, double g, double b, double a);
void cairo_set_line_width(cairo_t *cr, double width);
void cairo_fill(cairo_t *cr);
void cairo_stroke(cairo_t *cr);
]]

local cairo
do
    local ok, lib = pcall(ffi.load, "cairo")
    if not ok then
        io.write("ABANDON: libcairo could not be loaded by the LuaJIT FFI: ",
            tostring(lib), "\n")
        os.exit(2)
    end
    cairo = lib
end

local CAIRO_FORMAT_ARGB32 = 0

---------------------------------------------------------------------------
-- The minimum Cairo context the vendored shapes need. shape.lua calls
-- exactly these seventeen methods; nothing here is a stand-in.
---------------------------------------------------------------------------

local context = {}
context.__index = context

function context:save()                      cairo.cairo_save(self.cr) end
function context:restore()                   cairo.cairo_restore(self.cr) end
function context:move_to(x, y)               cairo.cairo_move_to(self.cr, x, y) end
function context:line_to(x, y)               cairo.cairo_line_to(self.cr, x, y) end
function context:rel_line_to(x, y)           cairo.cairo_rel_line_to(self.cr, x, y) end
function context:close_path()                cairo.cairo_close_path(self.cr) end
function context:new_sub_path()              cairo.cairo_new_sub_path(self.cr) end
function context:rectangle(x, y, w, h)       cairo.cairo_rectangle(self.cr, x, y, w, h) end
function context:translate(x, y)             cairo.cairo_translate(self.cr, x, y) end
function context:rotate(a)                   cairo.cairo_rotate(self.cr, a) end
function context:set_line_width(w)           cairo.cairo_set_line_width(self.cr, w) end
function context:fill()                      cairo.cairo_fill(self.cr) end
function context:stroke()                    cairo.cairo_stroke(self.cr) end

function context:arc(xc, yc, r, a1, a2)
    cairo.cairo_arc(self.cr, xc, yc, r, a1, a2)
end

function context:arc_negative(xc, yc, r, a1, a2)
    cairo.cairo_arc_negative(self.cr, xc, yc, r, a1, a2)
end

function context:set_source_rgba(r, g, b, a)
    cairo.cairo_set_source_rgba(self.cr, r, g, b, a)
end

-- matrix.lua:to_cairo_matrix() hands over a plain table, not a Cairo object.
function context:transform(m)
    local native = ffi.new("cairo_matrix_t")
    native.xx, native.yx = m.xx, m.yx
    native.xy, native.yy = m.xy, m.yy
    native.x0, native.y0 = m.x0, m.y0
    cairo.cairo_transform(self.cr, native)
end

local function new_context(width, height)
    local surface = cairo.cairo_image_surface_create(
        CAIRO_FORMAT_ARGB32, width, height)
    local cr = cairo.cairo_create(surface)
    -- An image surface keeps its buffer and stride for its whole life, so
    -- read them once instead of on every pixel.
    return setmetatable({
        cr = cr,
        surface = surface,
        width = width,
        height = height,
        data = cairo.cairo_image_surface_get_data(surface),
        stride = cairo.cairo_image_surface_get_stride(surface),
    }, context)
end

function context:destroy()
    cairo.cairo_destroy(self.cr)
    cairo.cairo_surface_destroy(self.surface)
end

--- Read one pixel as red, green, blue, alpha bytes.
-- ARGB32 is premultiplied and stored as a native-endian 32-bit word, so the
-- bytes come out as blue, green, red, alpha on a little-endian host.
function context:pixel(x, y)
    cairo.cairo_surface_flush(self.surface)
    local px = ffi.cast("uint32_t *", self.data + y * self.stride)[x]
    return bit.band(bit.rshift(px, 16), 0xff),
           bit.band(bit.rshift(px, 8), 0xff),
           bit.band(px, 0xff),
           bit.band(bit.rshift(px, 24), 0xff)
end

function context:check_status()
    local status = cairo.cairo_status(self.cr)
    if status ~= 0 then
        return ffi.string(cairo.cairo_status_to_string(status))
    end
    return nil
end

---------------------------------------------------------------------------

local failures = 0
local checks = 0

local function report(ok, what, detail)
    checks = checks + 1
    if not ok then
        failures = failures + 1
        io.write("FAIL ", what, " -- ", tostring(detail), "\n")
    end
end

local function opaque(cr, x, y, what)
    local r, g, b, a = cr:pixel(x, y)
    report(a == 255, what .. " at " .. x .. "," .. y .. " is painted",
        string.format("rgba %d,%d,%d,%d", r, g, b, a))
end

local function clear(cr, x, y, what)
    local r, g, b, a = cr:pixel(x, y)
    report(a == 0, what .. " at " .. x .. "," .. y .. " is untouched",
        string.format("rgba %d,%d,%d,%d", r, g, b, a))
end

local deco = require("deco")
local shape = deco.shape

---------------------------------------------------------------------------
-- 1. A plain rectangle fills its corner. The control for case 2.
---------------------------------------------------------------------------

local cr = new_context(64, 64)
cr:set_source_rgba(1, 1, 1, 1)
shape.rectangle(cr, 64, 64)
cr:fill()
opaque(cr, 32, 32, "rectangle centre")
opaque(cr, 1, 1, "rectangle corner")
report(cr:check_status() == nil, "rectangle leaves Cairo in a good state",
    cr:check_status())
cr:destroy()

---------------------------------------------------------------------------
-- 2. A rounded rectangle cuts the same corner away, and only the corner.
--    This is what separates a drawn shape from a drawn box.
---------------------------------------------------------------------------

cr = new_context(64, 64)
cr:set_source_rgba(1, 1, 1, 1)
shape.rounded_rect(cr, 64, 64, 16)
cr:fill()
opaque(cr, 32, 32, "rounded_rect centre")
opaque(cr, 32, 1, "rounded_rect top edge")
opaque(cr, 1, 32, "rounded_rect left edge")
clear(cr, 1, 1, "rounded_rect top left corner")
clear(cr, 62, 1, "rounded_rect top right corner")
clear(cr, 1, 62, "rounded_rect bottom left corner")
clear(cr, 62, 62, "rounded_rect bottom right corner")
cr:destroy()

---------------------------------------------------------------------------
-- 3. A circle reaches its own edge midpoints and misses the corners.
---------------------------------------------------------------------------

cr = new_context(64, 64)
cr:set_source_rgba(1, 1, 1, 1)
shape.circle(cr, 64, 64)
cr:fill()
opaque(cr, 32, 32, "circle centre")
opaque(cr, 32, 2, "circle top")
clear(cr, 2, 2, "circle corner")
cr:destroy()

---------------------------------------------------------------------------
-- 4. shape.transform pushes the matrix through cr:transform(). The moved
--    rectangle lands on the right half and leaves the left half empty.
---------------------------------------------------------------------------

cr = new_context(64, 64)
cr:set_source_rgba(1, 1, 1, 1)
shape.transform(shape.rectangle):translate(32, 0)(cr, 32, 32)
cr:fill()
opaque(cr, 40, 10, "transformed rectangle in the moved half")
clear(cr, 10, 10, "transformed rectangle out of the original half")
report(cr:check_status() == nil, "transform leaves Cairo in a good state",
    cr:check_status())
cr:destroy()

---------------------------------------------------------------------------
-- 5. The documented exception. radial_progress paints on its own, so
--    pixels appear with no fill or stroke from the caller.
---------------------------------------------------------------------------

cr = new_context(64, 24)
cr:set_source_rgba(1, 1, 1, 1)
cr:set_line_width(4)
shape.radial_progress(cr, 64, 24, 1)
-- No cr:fill() and no cr:stroke() here, on purpose.
local painted = 0
for y = 0, 23 do
    for x = 0, 63 do
        local _, _, _, a = cr:pixel(x, y)
        if a > 0 then
            painted = painted + 1
        end
    end
end
report(painted > 0, "radial_progress paints without a caller stroke", painted)
report(deco.shape_paints_directly.radial_progress == true,
    "radial_progress is flagged in shape_paints_directly", nil)
cr:destroy()

---------------------------------------------------------------------------
-- 6. Every remaining shape puts something on the surface. transform is a
--    combinator rather than a painter and is covered by case 4.
---------------------------------------------------------------------------

local drew, blank = 0, {}
for name, fn in pairs(shape) do
    if name ~= "transform" then
        local probe = new_context(64, 64)
        probe:set_source_rgba(1, 1, 1, 1)
        probe:set_line_width(4)
        local ok, err = pcall(fn, probe, 64, 64)
        if not ok then
            report(false, name .. " runs", err)
        else
            if not deco.shape_paints_directly[name] then
                probe:fill()
            end
            local found = false
            for y = 0, 63, 2 do
                for x = 0, 63, 2 do
                    local _, _, _, a = probe:pixel(x, y)
                    if a > 0 then
                        found = true
                        break
                    end
                end
                if found then break end
            end
            if found then
                drew = drew + 1
            else
                blank[#blank + 1] = name
            end
        end
        probe:destroy()
    end
end

report(#blank == 0, "every shape marks the surface", table.concat(blank, ", "))
io.write(string.format("RENDER: %d of %d shapes marked the surface\n",
    drew, drew + #blank))
io.write(string.format("RENDER: %d checks, %d failed\n", checks, failures))

if failures > 0 then
    os.exit(1)
end
os.exit(0)
