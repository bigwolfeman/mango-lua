# Gates: L1-VENDOR — vendor the AwesomeWM shape and matrix libraries

Scope: tasks.md T073-T075. Files and licensing only. No bindings, no wrapper.

- [ ] G1: both files are vendored at the agreed paths
  CHECK: ls assets/vendor/awesome/shape.lua assets/vendor/awesome/matrix.lua
  EXPECT: /shape.lua/
  EVIDENCE: pending

- [ ] G2: shape.lua has exactly the four agreed edits and no others
  EVIDENCE: pending

- [ ] G3: matrix.lua no longer requires lgi at load time (T074). The upstream
      line 9 `require("lgi").cairo` would pull a GObject binding into the
      compositor process.
  CHECK: grep -c "lgi" assets/vendor/awesome/matrix.lua
  EXPECT: 0
  EVIDENCE: pending

- [ ] G4: both files load under the interpreter the compositor uses
  CHECK: luajit -e "package.path='assets/vendor/awesome/?.lua;'..package.path; local m=require('matrix'); local s=require('shape'); print(type(s.rounded_rect), type(m.identity))"
  EXPECT: function
  EVIDENCE: pending

- [ ] G5: the shape count is known and stated, not assumed to be 23
  CHECK: luajit -e "package.path='assets/vendor/awesome/?.lua;'..package.path; local s=require('shape'); local n=0; for k,v in pairs(s) do if type(v)=='function' then n=n+1 end end; print(n)"
  EXPECT: /^[0-9]+$/
  EVIDENCE: pending

- [ ] G6: licensing obligation met (T075). AwesomeWM is GPL-2.0-or-later and
      combines into this project's GPL-3.0. The files carry no license header,
      only LDoc tags, so the obligation is preserving those plus a dated
      modification notice.
  CHECK: ls LICENSE.awesome && grep -c "@copyright\|@author" assets/vendor/awesome/shape.lua
  EXPECT: /^LICENSE.awesome/
  EVIDENCE: pending

- [ ] G7: provenance recorded — upstream commit or tag the files came from
  EVIDENCE: pending
