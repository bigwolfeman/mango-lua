# Agent Note: apply_window_snap reads the global border width with an inverted condition

Status: proposed

## Problem

Floating-window edge snapping is off by a border width, in the wrong
direction, for any client whose own border width differs from the global
default.

`apply_window_snap` (`src/mango.c:1971`) computes a "content box" per client
to snap against, stripping the border out of the raw geometry:

```c
uint32_t cbw = !render_border || c->fake_no_border ? config.borderpx : 0;
uint32_t tcbw;
uint32_t cx, cy, cw, ch, tcx, tcy, tcw, tch;
cx = c->geom.x + cbw;
cy = c->geom.y + cbw;
cw = c->geom.width - 2 * cbw;
ch = c->geom.height - 2 * cbw;
```

confirmed verbatim at line **1981**, matching `tasks.md`'s citation exactly
(no drift). The same pattern repeats for the target client `tc` a few lines
below with `tcbw`.

Two things are wrong at once:

1. **Wrong source.** `cbw` reads the global `config.borderpx`. Every other
   border-aware site in this codebase (`client_draw_border`,
   `client_draw_shadow`, `client_draw_blur`, `setclient_coordinate_center`)
   reads the client's own `c->bw`, which can differ from the global default
   per client (`isnoborder`, per-tag/per-window rules, and — after this
   feature ships — per-edge widths). Using the global value means snap
   geometry is correct only for clients whose border happens to equal the
   global default.

2. **Inverted condition.** The ternary computes `cbw = config.borderpx` when
   `!render_border || c->fake_no_border` is true, i.e. **when the border is
   not actually being drawn**, and `cbw = 0` when it is. Every other site
   with this same shape (`client_draw_border:630-638`,
   `setclient_coordinate_center:94`) does the opposite: it subtracts a
   border allowance only when the border *is* rendered and reserving space
   for it. Here, a client with no visible border gets a border-sized
   deduction it doesn't have, and a client with a real, visible border gets
   none. `c->geom` already includes border space whenever a border is
   actually reserved, independent of `render_border`/`fake_no_border`
   toggling the *painted* colour, so the correct condition is closer to "the
   border is occupying geometry space", not "the border is invisible".

Net effect: floating-window snap targets are computed against the wrong
edge, by a border width, and in the wrong direction from what every other
border-aware code path in the file does — for any client whose visible
border state differs from `config.borderpx`'s literal value.

## Proposal

Read the client's own border width and correct the condition to match the
polarity used everywhere else in the file:

```c
uint32_t cbw = (!c->fake_no_border) ? c->bw : 0;
```

(subject to re-deriving `render_border`'s role, since the other sites fold
global-vs-per-client border visibility into `c->fake_no_border` and `c->bw`
already, per `client_draw_border`'s own logic at `animation/client.h:630-638`
— `render_border` may not need a separate term here at all). The matching
`tc`/`tcbw` computation a few lines below needs the identical fix.

## Alternatives considered

**Fix in this feature's diff.** Rejected per `PLAN.md`'s scope decision.
`L1-BW` owns `mango.c` in this feature and this line is squarely inside its
file, but `apply_window_snap` is not one of the 182 `bw`-touching sites
`research.md` D-04/D-05 enumerated as needing a four-value split; snapping
stays scalar (there is no "which edge's width" question for a snap
distance the way there is for a drawn edge). Fixing it here would be a
correctness change riding along with a mechanical split, in a function the
split doesn't need to touch, which is exactly the kind of pixel-diff noise
`SC-003` exists to catch.

**Treat the inverted condition as intentional** (perhaps snapping was meant
to measure against the *visual* outer edge including invisible reserved
border space, as a deliberate design choice distinct from every other
border-aware site). Rejected: there is no comment, doc, or spec language
supporting a deliberately different snap semantics, and the polarity match
against `client_draw_border`'s `hit_no_border`/`fake_no_border` handling is
strong enough that treating it as intentional would need positive evidence,
not just absence of a bug report.

## Acceptance criteria

Not directly exercised by the current 7 scenarios: none of them enables
`config.enable_floating_snap` or drags a floating window, and all seven use
uniform borders equal to `config.borderpx`, which is exactly the case where
this bug is invisible (a global-default border width and its per-client
value happen to agree). Proof needs a new scenario: two floating clients,
one with a non-default `c->bw` (via a window rule or, once this feature
ships, a per-edge override), dragged toward each other with
`enable_floating_snap=1`.

- Before the fix: the snapped resting position is offset from the visually
  correct snap point by `|config.borderpx - c->bw|`, in the direction implied
  by the inverted condition.
- After the fix: the client's own border edge (per `tools/measure-border.py`'s
  `content=` origin) lands flush against the target's edge, independent of
  `config.borderpx`.

`tools/gate-suite.sh`'s per-client `geom=` line in the manifest is the right
place to capture the resulting position once such a scenario exists.

## Risks

- `render_border` is a separate global toggle from `c->fake_no_border`; the
  proposed condition drops it without having traced every call site that
  sets `fake_no_border` versus every path that flips `render_border`
  directly. Confirming they're redundant (or handling both) is part of
  doing the fix, not settled by this filing.
- Floating-window snapping is a low-traffic code path (`config.
  enable_floating_snap` opt-in); the blast radius of getting the new
  condition subtly wrong is small compared to a border-drawing bug, but
  worth an explicit manual drag-and-drop check in the guest before landing.
