---------------------------------------------------------------------------
-- G8: the vendored AwesomeWM shape library runs through these bindings.
--
-- The compositor's working directory is the repository root, because
-- tools/gate-run.sh cds there before launching it. T080 will install the
-- module properly; this script only has to reach it from the source tree.
--
-- Three decorations, three different things being proved:
--
--   top     rounded_rect  -- a path-appending shape, corners really cut
--   bottom  radial_progress -- the one shape that paints as it goes, with
--                              ten stroke calls; the caller sets the source
--                              and the line width first and must not stroke
--   left    transform(rectangle):translate(0, 10)
--                           -- shape.transform calls cr:save(),
--                              cr:transform(<plain keyed table>), the shape,
--                              then cr:restore(). The 10px offset is
--                              measurable, so a transform that silently did
--                              nothing shows up as a box in the wrong place.
---------------------------------------------------------------------------

package.path = "assets/?.lua;assets/?/init.lua;assets/vendor/awesome/?.lua;"
    .. package.path

local ok, deco = pcall(require, "deco")
if not ok then
    mango.log("PROBE shape_require_failed: " .. tostring(deco))
    deco = nil
end

function attach_all()
    if not deco then
        mango.log("PROBE shapes=unavailable")
        return
    end
    mango.log("PROBE shape_count=" .. tostring(deco.shape_count))

    local c = mango.get_clients()[1]
    local attached = 0

    local function add(spec)
        local handle, err = mango.deco.attach(c.handle, spec)
        if handle then
            attached = attached + 1
        else
            mango.log("PROBE attach failed: " .. tostring(err))
        end
    end

    add({
        anchor = "top", extent = 24, standoff = 4,
        paint = function(cr, w, h)
            cr:set_source_rgba(1, 0, 0, 1)
            deco.shape.rounded_rect(cr, w, h, 8)
            cr:fill()
        end,
    })

    add({
        anchor = "bottom", extent = 24, standoff = 4,
        paint = function(cr, w, h)
            -- radial_progress strokes for itself. Source and width first.
            cr:set_source_rgba(0, 1, 0, 1)
            cr:set_line_width(4)
            deco.shape.radial_progress(cr, w, h, 0.75)
        end,
    })

    add({
        anchor = "left", extent = 24, standoff = 4,
        paint = function(cr, w, h)
            cr:set_source_rgba(0, 0, 1, 1)
            local shifted = deco.shape.transform(deco.shape.rectangle)
                :translate(0, 10)
            shifted(cr, w, h - 10)
            cr:fill()
        end,
    })

    mango.log("PROBE attached=" .. attached)
end
