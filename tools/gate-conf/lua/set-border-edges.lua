-- Gate probe for tasks.md T031: the twelve per-edge keys on the
-- mango.get_config / mango.set_config path.
--
-- Driven with `mmsg dispatch lua,probe_set_edges`. Each edge is set to a
-- different width so that an edge wired to the wrong field shows up as a
-- swapped measurement rather than passing by symmetry.
function probe_set_edges()
    mango.set_config("borderpx_top", 10)
    mango.set_config("borderpx_right", 4)
    mango.set_config("borderpx_bottom", 6)
    mango.set_config("borderpx_left", 2)
    io.stderr:write("[probe] edges " ..
        mango.get_config("borderpx_top") .. "," ..
        mango.get_config("borderpx_right") .. "," ..
        mango.get_config("borderpx_bottom") .. "," ..
        mango.get_config("borderpx_left") .. "\n")
    io.stderr:write("[probe] focus inherits " ..
        mango.get_config("focusborderpx_top") .. "," ..
        mango.get_config("focusborderpx_right") .. "," ..
        mango.get_config("focusborderpx_bottom") .. "," ..
        mango.get_config("focusborderpx_left") .. "\n")
    io.stderr:write("[probe] urgent inherits " ..
        mango.get_config("urgentborderpx_top") .. "," ..
        mango.get_config("urgentborderpx_left") .. "\n")
end

-- A per-edge write must clamp on its own path too.
function probe_set_edge_clamp()
    mango.set_config("borderpx_top", -7)
    mango.set_config("borderpx_right", 5000)
    io.stderr:write("[probe] clamped " ..
        mango.get_config("borderpx_top") .. "," ..
        mango.get_config("borderpx_right") .. "\n")
end

-- lua_Integer is 64 bits. Narrowing before clamping would wrap 2^32 to 0 and
-- report a clamp that never happened, so this must come back as 200.
function probe_set_overflow()
    mango.set_config("borderpx", 4294967296)
    io.stderr:write("[probe] overflow gives " ..
        mango.get_config("borderpx") .. "\n")
end
