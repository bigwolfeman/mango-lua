-- Gate probe for tasks.md T032: does mango.set_config reach live windows?
--
-- Driven with `mmsg dispatch lua,probe_set_border`. On unmodified code this
-- draws a 12px border around an unchanged content box, so the right and bottom
-- stripes disappear. After the fix all four edges must measure 12.
function probe_set_border()
    mango.set_config("borderpx", 12)
    io.stderr:write("[probe] borderpx now " ..
                    tostring(mango.get_config("borderpx")) .. "\n")
end

-- Clamp probe. A negative value must clamp to 0, not cast through uint32_t
-- to 4294967295.
function probe_set_negative()
    mango.set_config("borderpx", -1)
    io.stderr:write("[probe] borderpx after -1 is " ..
                    tostring(mango.get_config("borderpx")) .. "\n")
end

-- Upper clamp probe: 9999 must clamp to 200.
function probe_set_huge()
    mango.set_config("borderpx", 9999)
    io.stderr:write("[probe] borderpx after 9999 is " ..
                    tostring(mango.get_config("borderpx")) .. "\n")
end
