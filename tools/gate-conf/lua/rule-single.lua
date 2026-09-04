-- Control for tools/gate-conf/lua/rule-merge.lua: one on_rule handler,
-- returning the same overrides the three-handler probe ends up merged to.
-- Any difference between this and the merged run is the merge's fault; any
-- value that disagrees with what was returned in BOTH runs is something else
-- in the map path.
mango.on("on_rule", function(c)
    io.stderr:write("[probe] rule single\n")
    return {
        tags        = 4,
        is_floating = true,
        is_global   = true,
        is_overlay  = true,
        float_geom  = { w = 700, h = 500 },
    }
end)

mango.timer(3, function()
    for _, c in ipairs(mango.get_clients()) do
        local fg = c.float_geom or {}
        io.stderr:write(string.format(
            "[probe] single tags=%s is_floating=%s is_global=%s is_overlay=%s "
            .. "float_geom=%s,%s %sx%s\n",
            tostring(c.tags), tostring(c.is_floating), tostring(c.is_global),
            tostring(c.is_overlay),
            tostring(fg.x), tostring(fg.y), tostring(fg.w), tostring(fg.h)))
    end
end)
