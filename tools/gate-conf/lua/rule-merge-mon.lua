-- Companion to tools/probe/rule-apply-count.sh.
--
-- Three on_rule handlers, two of which return a table naming a monitor. The
-- instrumented build counts how often the monitor branch and the final
-- arrange() run per fire: both must be 1, not 2, however many handlers
-- returned a table.
local function this_monitor()
    local m = mango.get_active_monitor()
    return m and m.name or nil
end

mango.on("on_rule", function(c)
    return { tags = 2, is_floating = true, monitor = this_monitor() }
end)

mango.on("on_rule", function(c)
    return nil
end)

mango.on("on_rule", function(c)
    return { tags = 4, monitor = this_monitor() }
end)
