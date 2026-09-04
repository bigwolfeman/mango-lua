---------------------------------------------------------------------------
-- G2: a script attaches a decoration and it draws, and `state` is real.
--
-- Driven by `mmsg dispatch lua,attach_all`. Two clients, so the focused one
-- and the unfocused one paint different colours: a `state` table that were
-- hardcoded, stale, or always-false would show up as two strips of the same
-- colour, which the probe counts separately.
---------------------------------------------------------------------------

DECOS = {}

local function paint(cr, w, h, state)
    if state.focused then
        cr:set_source_rgba(0, 1, 0, 1) -- 00ff00 on the focused window
    else
        cr:set_source_rgba(1, 0, 0, 1) -- ff0000 on the unfocused one
    end
    cr:rectangle(0, 0, w, h)
    cr:fill()
end

function attach_all()
    local n = 0
    for _, c in ipairs(mango.get_clients()) do
        local handle, err = mango.deco.attach(c.handle, {
            anchor = "top",
            extent = 24,
            standoff = 4,
            layer = "below",
            paint = paint,
        })
        if handle then
            DECOS[#DECOS + 1] = handle
            n = n + 1
        else
            mango.log("PROBE attach failed: " .. tostring(err))
        end
    end
    mango.log("PROBE attached=" .. n)
end

-- Detach everything, to prove a handle round-trips and the node really goes.
function detach_all()
    local ok = 0
    for _, handle in ipairs(DECOS) do
        if mango.deco.detach(handle) then ok = ok + 1 end
    end
    -- A second detach of the same handle must report false, not true and not
    -- a crash: the slot is free and the generation no longer matches.
    local again = 0
    for _, handle in ipairs(DECOS) do
        if mango.deco.detach(handle) then again = again + 1 end
    end
    mango.log("PROBE detached=" .. ok .. " again=" .. again)
end
