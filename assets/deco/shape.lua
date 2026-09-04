---------------------------------------------------------------------------
-- mango.deco.shape -- the shape painters, as their own module.
--
-- contracts/lua-api.md section 7 writes the import as
--
--     local shape = require("mango.deco.shape")
--
-- so this file exists to make that form work. It is the same table as
-- require("mango.deco").shape, not a second copy. Everything is documented
-- in assets/deco/init.lua.
--
-- Hazard for whoever writes the install rules: never put assets/deco itself
-- on package.path. The vendored module is required as "shape", so a search
-- path pointing straight at this directory would resolve that name here and
-- recurse. Put the parent directory on the path, which is what init.lua
-- does for itself.
---------------------------------------------------------------------------

return require("deco").shape
