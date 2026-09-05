local function P(s) io.stderr:write("BLURTEST " .. s .. "\n") end
mango.on("on_client_map", function(c)
    local function try(label, blur)
        local ok, h, err = pcall(mango.deco.attach, c.handle, {
            anchor = "top", extent = 6, blur = blur,
            paint = function(cr, w, hh) cr:set_source_rgba(1,0,1,1); cr:rectangle(0,0,w,hh); cr:fill() end,
        })
        if not ok then P(string.format("%-16s -> RAISED: %s", label, tostring(h)))
        elseif h then P(string.format("%-16s -> accepted", label)); mango.deco.detach(h)
        else P(string.format("%-16s -> rejected: %s", label, tostring(err))) end
    end
    try("true",        true)
    try("full table",  { strength = 0.8, alpha = 0.9, radius = 6 })
    try("strength=3",  { strength = 3 })
    try("alpha=-1",    { alpha = -1 })
    try("radius=999",  { radius = 999 })
    try("unknown key", { bogus = 1 })
    try("string",      "yes")
    try("omitted",     nil)
end)
