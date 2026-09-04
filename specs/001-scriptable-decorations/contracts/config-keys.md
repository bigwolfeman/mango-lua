# Contract: configuration key surface

**Feature**: `001-scriptable-decorations` | **Date**: 2026-09-04

Covers `~/.config/mango/config.conf`, the `setoption` keybind path, and the Nix
`settings` attribute set. All three reach the same parser.

---

## 1. Border widths

### Value grammar

A border width value is **1, 2, or 4 integers**, separated by commas or spaces.
Arity follows the CSS convention:

| Arity | Meaning |
|---|---|
| 1 | all four edges |
| 2 | vertical (top, bottom), then horizontal (right, left) |
| 4 | top, right, bottom, left |

Any other arity is an error. `parse_option` returns `false`, the offending line is
reported with its file and line number, and the compositor continues with the
default for that key — matching how `animation_curve_*` already handles a bad arity.

Each integer is clamped to `[0, 200]`.

**Both delimiters are accepted.** Commas because every one of the fourteen existing
multi-value keys in this file uses them, and because the `setoption` keybind path
joins its trailing fields with commas. Spaces because the CSS convention reads
naturally and costs one extra delimiter character in the split.

### Keys

| Key | Default | Applies when |
|---|---|---|
| `borderpx` | `4` | Always. Also the fallback for the two below. |
| `focusborderpx` | inherits `borderpx` | The window is focused. |
| `urgentborderpx` | inherits `borderpx` | The window is urgent. |

Each also accepts four single-value forms, which override the corresponding edge of
the grouped key regardless of line order:

```
borderpx_top, borderpx_right, borderpx_bottom, borderpx_left
focusborderpx_top, ...
urgentborderpx_top, ...
```

These exist because Nix's `flattenAttrs` joins nested attributes with an underscore,
so a nested Nix attribute set produces exactly this form with no Nix module change.

### Examples

```ini
# uniform, identical to today
borderpx=4

# top only, three edges bare
borderpx=4 0 0 0

# thick top, thin sides, comma form
borderpx=6,2,2,2

# vertical 6, horizontal 2
borderpx=6 2

# no border unless focused
borderpx=0
focusborderpx=3

# individual edge override
borderpx=3
borderpx_top=8
```

### Space reservation, and why it matters

Space reserved per edge is the **maximum across all three states**:

```
reserved[edge] = max(borderpx[edge], focusborderpx[edge], urgentborderpx[edge])
```

Only the drawn width changes with state. This is what guarantees that moving focus
never moves or resizes a window.

The visible consequence, stated plainly because a user will otherwise report it as
a bug: with `borderpx=0` and `focusborderpx=3`, an unfocused window still reserves
3 pixels per edge, drawn transparent. Hiding the border on unfocused windows does
not give their content that space back.

### Corner rounding

A corner is rounded only where its two adjoining edges have the **same drawn
width**. Where they differ it renders as a square mitre. So `borderpx=4` with
`border_radius=6` rounds all four corners as today, while `borderpx=6,2,2,2` rounds
only the bottom two.

Existing monitor-edge suppression still applies on top: a corner touching a screen
edge is squared regardless.

### Compatibility

Every existing single-value `borderpx` line parses to four equal values and renders
identically. This is asserted by SC-003 and is the primary regression guard.

---

## 2. Decoration motion

| Key | Type | Default | Range |
|---|---|---|---|
| `deco_settle_duration` | int, ms | `animation_duration_move` | `[0, 2000]` |
| `deco_settle_delay` | int, ms | `0` | `[0, 500]` |
| `deco_settle_curve` | 4 doubles, comma-separated | `animation_curve_move` | — |
| `deco_repaint_threshold` | int, percent | `25` | `[1, 100]` |
| `deco_paint_budget` | int | `32` | `[1, 256]` |

`deco_settle_curve` uses the same cubic bezier control-point form as the existing
`animation_curve_*` keys and is parsed by the same helper.

`deco_settle_delay` is capped at 500 ms because a decoration trailing further than
that stops reading as style and starts reading as lag.

`deco_repaint_threshold` is the size drift, as a percentage of the last painted
size, past which a stretched decoration is repainted rather than scaled. The default
of 25 produces roughly three to four repaints across a full-screen-to-minimum drag,
within the cap of 5 that FR-023 sets.

`deco_paint_budget` is the number of script paint calls permitted per frame. Beyond
it, repaints are deferred to a later frame and a warning naming the decoration is
logged. Compositor frame rate always wins.

---

## 3. Nix

The Nix module declares **no** config keys. `settings` is a free-form recursive
type, so every key here flows through with no module change. Two shapes work:

```nix
settings = {
  borderpx = 4;                    # flat, as today

  borderpx = {                     # nested → borderpx_top = 6, borderpx_right = 2, ...
    top = 6; right = 2; bottom = 2; left = 2;
  };

  focusborderpx = "3,1,1,1";       # string, rendered raw
};
```

**A Nix list must not be used.** `toMango` sets `listsAsDuplicateKeys = true`, so
`borderpx = [ 6 2 ];` emits two separate `borderpx` lines and the last one wins.
The nested attribute set is the correct shape and gives Nix-level type checking on
each number.

Build-time validation continues to run the real binary as `mango -c $out -p` at
derivation time, so a malformed value fails the build.

> **Caveat, pre-existing and out of scope.** That gate is weaker than it looks.
> `parse_config()` ends with `return parse_correct || keybindings_conflict`, and the
> conflict checker returns true *when it finds a conflict*. A config with both a
> malformed line and a keybind conflict currently reports success. Fixing it is a
> separate change; it is recorded here because this feature's validation inherits
> the hole.

---

## 4. Documentation to update in the same change

| File | What |
|---|---|
| `docs/visuals/theming.md:6-16` | The Dimensions table. The one-line cell cannot carry the arity rules, so this needs a short prose subsection under the table. |
| `assets/config.conf:130` | Example lines after `borderpx=4`. Note the parser does **not** strip inline comments, so any explanation must be on its own `#` line. |
| `README.md:170` | Fix the existing broken example `mango.set_config("border_width", "2")`, which names a key in neither whitelist and passes a string where an integer is required. |

`docs/nix-options.md` needs no change; it is generated from module option
descriptions, and the module declares no per-key options.
