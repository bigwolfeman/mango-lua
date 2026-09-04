-- Gate probe for tasks.md T058: on_rule with several handlers.
--
-- Three handlers. Each merge rule gets a field that can only be explained one
-- way:
--
--   is_global    set by H1 only          -> a field no later handler mentions
--                                           survives the merge
--   is_overlay   set by H3 only          -> a later handler contributes
--   float_geom   w/h set by BOTH, differently (H1 400x300, H3 700x500)
--                                        -> later wins on a shared key, and
--                                           neither value is a default
--   float_geom   x/y set by H1 only, and H3 supplies a float_geom without them
--                                        -> whole replacement, not deep merge:
--                                           x/y must NOT come back as 100,100
--   H2 returns nil                       -> contributes nothing, clears nothing
--
-- `tags` is dumped too but proves nothing about the merge: the map path resets
-- it after applyrules. tools/gate-conf/lua/rule-single.lua is the control that
-- shows the same value from a single handler.
mango.on("on_rule", function(c)
    io.stderr:write("[probe] rule H1 " .. tostring(c.app_id) .. "\n")
    return {
        tags        = 2,
        is_floating = true,
        is_global   = true,
        float_geom  = { x = 100, y = 100, w = 400, h = 300 },
    }
end)

mango.on("on_rule", function(c)
    io.stderr:write("[probe] rule H2 (returns nil)\n")
    return nil
end)

mango.on("on_rule", function(c)
    io.stderr:write("[probe] rule H3\n")
    return {
        tags       = 4,
        is_overlay = true,
        float_geom = { w = 700, h = 500 },
    }
end)

-- Read the settled result back out of the compositor.
mango.timer(3, function()
    for _, c in ipairs(mango.get_clients()) do
        local fg = c.float_geom or {}
        io.stderr:write(string.format(
            "[probe] merged tags=%s is_floating=%s is_global=%s is_overlay=%s "
            .. "float_geom=%s,%s %sx%s\n",
            tostring(c.tags), tostring(c.is_floating), tostring(c.is_global),
            tostring(c.is_overlay),
            tostring(fg.x), tostring(fg.y), tostring(fg.w), tostring(fg.h)))
    end
end)
