# Requirement traceability: 001-scriptable-decorations

**Date**: 2026-09-04 | **Gates**: 114 across 13 ledgers, all met

Every functional requirement in `spec.md`, and what actually verifies it. This
table was written after the fact, when a review asked whether the feature was
finished end to end and found that only 10 of 29 requirements were cited by ID
anywhere outside `spec.md`. The gates did cover the other 19; nothing named the
link. That is the gap this file closes.

Read the Verified column strictly. **Observed** means a gate ran code and
asserted on the result. **Reviewed** means the code was read and no gate
executes it.

| FR | Requirement | Verified by | How |
|----|-------------|-------------|-----|
| FR-001 | Per-edge thickness | l2-config G1, G3; l2-border G3; l1-bw G8 | Observed. `edge-mapping.sh` gives each edge a distinct width and measures all four. |
| FR-002 | Single value means four edges; existing configs unchanged | l2-config G7; l2-border G7; l1-bw G6 | Observed. Seven-scenario matrix against the Gate 0 baseline, compared by sha256. |
| FR-003 | Per-state thickness sets | l2-config G1; l2-border G2 | Observed. |
| FR-004 | State change moves nothing; space reserved per edge at the thickest state | l2-border G2; l1-bw G6 | Observed. Geometry from `mmsg get all-clients`, not pixels alone. |
| FR-005 | Round where adjoining edges match, square where they differ | l2-border G4 | Observed. `measure-border.py` reports each corner, and reports `none` where neither edge is painted. |
| FR-006 | Invalid border config rejected with a diagnostic | l2-config G2 | **Partial.** Startup rejection is observed: bad arity and non-integers exit 1 naming the value. The declarative half is compromised by a filed defect, below. |
| FR-007 | Border-suppressing settings still suppress | l2-border G5, G6 | Observed. `borderpx=0` and monitor-edge suppression. |
| FR-008 | Attach a decoration with placement and size | l2-canvas G8; l3-lua G2 | Observed, on pixel counts. |
| FR-009 | Arbitrary 2D shapes, fill, stroke, curves, transparency | l3-lua G2, G8 | Observed through the 34-method context. |
| FR-010 | Behind or over content, user's choice | l2-canvas G4 | Observed. `deco_below` and `deco_above` straddle `scene_surface`. |
| FR-011 | Track position and size through movement, resize, animation | l2-canvas G6, G8; l4-motion G6 | Observed. |
| FR-012 | Removed when the window closes | l2-canvas G7 | Observed, teardown ordering. |
| FR-013 | Explicit detach, and request a redraw | l3-lua G13; l2-canvas G8 | Observed. `deco-lua.sh --only refs-detach`; `deco-canvas.sh` asserts the `decoration_redraw()` path. |
| FR-014 | Script error must not destabilise the compositor | l3-lua G6 | Observed. A raising paint leaves the previously drawn pixels and logs. |
| FR-015 | Reload removes all, recreates only what the new config declares | l3-lua G12 | Observed. |
| FR-016 | Over-content decorations hidden while fullscreen | l2-canvas G5 | Observed. |
| FR-017 | Named shape vocabulary | l3-shape G1, G2; l1-vendor G5 | Observed. The count is measured at load time, not written down. |
| FR-018 | Translate, scale, rotate a shape | l3-lua G8 | Observed. `deco-lua.sh:225` asserts `cr:transform` moved a rectangle down by exactly 10 logical pixels. |
| FR-019 | Redraw when display scale changes | guest G2, G3, G4 | **Observed on the guest.** Scale 1 to 2 took the paint count 1 to 5; fractional 2 to 1.5 took it 5 to 8. A control commit that does not touch scale repaints nothing, and `--mutate noscale` holds the scale still and fails. Not reachable on the host: headless renders at 1.0 only. |
| FR-020 | Follow motion without per-frame user code | l4-motion G6 | Observed. The node stretches; the paint callback does not run. |
| FR-021 | Reach correct appearance after motion settles | l4-motion G4; l5-polish G8 | Observed, from all four motion-end paths. The fourth was found during the work and was not in the task list. |
| FR-022 | Configurable duration, easing, bounded delay | l4-motion G1, G3; l5-polish G2 | Observed. The delay gates before easing, which matters because the curve never returns zero. |
| FR-023 | Redraw at intermediate sizes when stretching is no longer enough | l4-motion G6 | Observed, drift threshold and per-gesture cap. |
| FR-024 | Per-frame ceiling on drawing work, defer and warn | l4-motion G7 | Observed. |
| FR-025 | Independent scripts observe the same event | l2-hook G3, G4 | Observed. This repaired two shipped plugins that were silently disabling each other. |
| FR-026 | Remove a registered handler | l2-hook G5 | Observed, including that a stale handle is rejected. |
| FR-027 | Observe resize, rate bounded | l5-polish G3 | Observed. One event per gesture, 100 ms floor per window. |
| FR-028 | Border appearance per window and per tag from events | l2-config G5; l2-hook G7 | Observed. `set_config` reaches live windows; `on_rule` merges field by field. |
| FR-029 | Accept future pointer declarations, reject clearly | l3-lua G7 | Observed. `on_click`/`on_enter`/`on_leave` are accepted and rejected by name. |

## The requirement that was not observed, and now is

**FR-019 was reviewed, not observed, until the guest was booted.** The code
path existed and was short enough to read with confidence, but reading is not
running. That is now closed. `tools/probe/scale-redraw.sh` drives the wayland
backend nested inside a running compositor, where wlr-output-management sets
scale at runtime, and counts paint-callback invocations. The paint count is
the right observable: a buffer stretched to the new scale looks almost the
same as one re-rasterised at it, so pixels cannot separate the two.

The measurements, from `.agents/gates/guest.md`:

```
control: an output commit that does not change scale   paints 1 -> 1
scale 1 -> 2                                           paints 1 -> 5
scale 2 -> 1.5  (fractional, previously unreachable)   paints 5 -> 8
--mutate noscale, holding the scale still              paints 1 -> 1, run fails
```

The control is what makes the second line mean anything, and the scale change
deliberately goes through wlr-output-management rather than a config reload: a
reload destroys and recreates every decoration, so it would have repainted
whether or not scale mattered.

Multi-monitor at mixed DPI is observed too. Two outputs, WL-1 at scale 1
beside WL-2 at scale 2, and a decoration follows its window across. That gate
claims only the follow, not a scale attribution, because the `samescale`
mutation showed a move between equal-scale displays also repaints.

**FR-006 is half observed.** Startup rejection works and is measured:

```
borderpx=abc        exit 1  "Invalid integer in array: abc"
borderpx=1 2 3      exit 1  "expected 1, 2 or 4 integers"
borderpx=1,2,3,4,5  exit 1  "expected 1, 2 or 4 integers"
borderpx=-5         exit 0  clamped to 0, by design
```

`-5` exiting 0 is correct and deliberate. `src/config/parse_config.h:600`
records the reasoning: range is not grammar, so `override_config()` clamps
every border width to `[0,200]` rather than reporting a range error as a syntax
error. Confirmed by execution rather than by reading: `borderpx=-5` and
`borderpx=0` produce byte-identical captures, sha256
`7a483abbf38cca475fb4a5416fd1bbafdff3d8cd9e3637f44bbe96a97f751a9b`, and
identical geometry `10,10+1260x700`. No negative width reaches geometry.

The declarative half of FR-006 is the problem. The requirement asks for
rejection "at compositor startup **and** in the declarative configuration", and
the Nix path cannot deliver it while `mango -p` has the validation hole filed in
`.agents/notes/proposed/bug-fix/2026-09-04-config-validation-silent-success.md`:
a malformed config alone exits 1, but the same config with a duplicate keybind
added exits 0. `nix/hm-modules.nix:235` runs exactly that command as the
module's only validation. The defect is filed and not fixed, because fixing it
would perturb the pixel baseline that makes SC-003 meaningful.

## Success criteria

| SC | Criterion | Verified by | How |
|----|-----------|-------------|-----|
| SC-001 | One edge by configuration alone, effective on reload | l2-config G1, G3; l2-border G3 | Observed. |
| SC-002 | Moving focus across every window moves zero windows | l2-border G2; l1-bw G6 | Observed, on geometry from `mmsg get all-clients` rather than pixels. |
| SC-003 | Existing configurations produce pixel-identical output | wave0 G5, G9; l1-bw G6 | Observed. Captures are byte-reproducible, so this is a `sha256sum` comparison. |
| SC-004 | A custom decoration in fewer than 20 lines | l5-polish G11 | Observed. The 14-line example is extracted from `docs/lua-decorations.md` and run; its decoration lands at `60,32 1160x24` against a window at `60,60+1160x600`. |
| SC-005 | Every shape in the vocabulary renders | l3-shape G7 | Observed. `deco-render-probe.lua` reports `22 of 22 shapes marked the surface`. |
| SC-006 | Full refresh rate with a decoration on every window, no dropped frames | none | **Not verified.** No gate measures frame timing. The headless backend has no real refresh cycle, so this needs the guest. |
| SC-007 | A broken script logs and affects nothing else | l3-lua G6 | Observed. |
| SC-008 | Reload leaves zero instances of a removed decoration | l3-lua G12 | Observed. |
| SC-009 | Two scripts on one event both receive it | l2-hook G3 | Observed. |
| SC-010 | Drag to minimum redraws at most 5 times | l4-motion G6, G7 | Observed. `DECO_GESTURE_REPAINT_MAX` is 5, at `src/deco/decoration.h:400`. |
| SC-011 | A newcomer configures one edge in three states from the docs alone | l2-border G8 | **Partial.** The documentation exists and is checked for content. Whether a person succeeds with it is not machine-checkable and was not trialled. |

## What is genuinely not finished

Three things, and none of them can be closed on this machine.

1. **SC-006, frame timing.** Nothing measures it. Headless has no refresh cycle
   to drop frames against.
2. **FR-019, redraw on scale change.** Implemented and read, never run.
3. **SC-011, documentation usability.** Not trialled with a person.

Beyond the specification, seven defects are filed and unfixed in
`.agents/notes/proposed/bug-fix/`, one of them a SIGSEGV reachable from a value
the parser accepts (`group_bar_height=0`). They are deliberately unfixed:
each would perturb the pixel baseline that makes SC-003 a real gate.
