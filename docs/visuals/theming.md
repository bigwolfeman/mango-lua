---
title: Theming
description: Customize the visual appearance of borders, colors, and the cursor.
---

## Dimensions

Control the sizing of window borders and gaps.

| Setting | Default | Description |
| :--- | :--- | :--- |
| `borderpx` | `4` | Border width in pixels. 1, 2 or 4 values, see below. |
| `focusborderpx` | `borderpx` | Width drawn while the window is focused. |
| `urgentborderpx` | `borderpx` | Width drawn while the window is urgent. |
| `gappih` | `5` | Horizontal inner gap (between windows). |
| `gappiv` | `5` | Vertical inner gap. |
| `gappoh` | `10` | Horizontal outer gap (between windows and screen edges). |
| `gappov` | `10` | Vertical outer gap. |

### Per-edge widths

The three border-width keys each take 1, 2 or 4 integers, separated by commas
or spaces. The arity follows the CSS convention:

| Values | Meaning |
| :--- | :--- |
| 1 | all four edges |
| 2 | vertical (top, bottom), then horizontal (right, left) |
| 4 | top, right, bottom, left |

Any other count is an error. The line is reported with its file and line
number and the key keeps its default. Each integer is clamped to `[0, 200]`.

```ini
# uniform, identical to a plain borderpx=4
borderpx=4

# thick top, thin sides
borderpx=6,2,2,2

# vertical 6, horizontal 2
borderpx=6 2
```

A single edge can also be set on its own, and wins over the grouped key no
matter which line comes first:

```ini
borderpx=3
borderpx_top=8
```

The same twelve single-edge keys exist for all three widths:
`borderpx_top`, `borderpx_right`, `borderpx_bottom`, `borderpx_left`, and the
`focusborderpx_` and `urgentborderpx_` forms of each. `focusborderpx` and
`urgentborderpx` inherit from `borderpx` edge by edge wherever they are unset.

### Per-state widths, and the space they reserve

Space is reserved per edge as the **maximum across all three states**:

```
reserved[edge] = max(borderpx[edge], focusborderpx[edge], urgentborderpx[edge])
```

Only the width that is painted changes with state. That is what guarantees
that moving focus never moves or resizes a window.

The consequence surprises people, so it is worth stating plainly: with
`borderpx=0` and `focusborderpx=3`, an unfocused window still reserves 3
pixels per edge and leaves them transparent. Hiding the border on unfocused
windows does not give their content that space back.

```ini
# no border unless the window is focused
borderpx=0
focusborderpx=3
```

### Corner rounding

A corner is rounded to `border_radius` only where its two adjoining edges are
painted at the same width. Where they differ it renders as a square mitre.
So `borderpx=4` rounds all four corners, while `borderpx=6,2,2,2` rounds only
the bottom two.

A corner that touches a screen edge is squared regardless, as before.

## Colors

Colors are defined in `0xRRGGBBAA` hex format.

```ini
# Background color of the root window
rootcolor=0x323232ff

# Inactive window border
bordercolor=0x444444ff

# Drop shadow when dragging windows
dropcolor=0x8FBA7C55

# Split window border color in manual dwindle layout
splitcolor=0xEB441EFF

# Active window border
focuscolor=0xc66b25ff

# Urgent window border (alerts)
urgentcolor=0xad401fff
```

### State-Specific Colors

You can also color-code windows based on their state:

| State | Config Key | Default Color |
| :--- | :--- | :--- |
| Maximized | `maximizescreencolor` | `0x89aa61ff` |
| Scratchpad | `scratchpadcolor` | `0x516c93ff` |
| Global | `globalcolor` | `0xb153a7ff` |
| Overlay | `overlaycolor` | `0x14a57cff` |

> **Tip:** For scratchpad window sizing, see [Scratchpad](/docs/window-management/scratchpad) configuration.

### Overview Jump Mode
| Setting | Default | Description |
| :--- | :--- | :--- |
| `jump_label_decorate_fg_color` | `0xc4939dff` | text color. |
| `jump_label_decorate_bg_color` | `0x201b14ff` | background color.|
| `jump_label_decorate_focus_fg_color` | `0x201b14ff` |  text color for focus. |
| `jump_label_decorate_focus_bg_color` | `0xc4939dff` | background color for focus.|
| `jump_label_decorate_border_color` | `0x8BAA9Bff` | border color.|
| `jump_label_decorate_border_width` | `4` | border width.|
| `jump_label_decorate_corner_radius` | `5` | corner radius.|
| `jump_label_decorate_padding_x` | `10` | horizontal padding.|
| `jump_label_decorate_padding_y` | `10` | vertical padding.|
| `jump_label_decorate_font_desc` | `monospace Bold 16` | font set.|

### Tab Bar For Monocle Layout
| Setting | Default | Description |
| :--- | :--- | :--- |
| `group_bar_height` | `50` | Height of the tab bar for monocle layout. |
| `group_bar_decorate_fg_color` | `0xc4939dff` | text color.
| `group_bar_decorate_bg_color` | `0x201b14ff` | background color.|
| `group_bar_decorate_focus_fg_color` | `0x201b14ff` | text color for focus. |
| `group_bar_decorate_focus_bg_color` | `0xc4939dff` | background color for focus.|
| `group_bar_decorate_border_color` | `0x8BAA9Bff` | border color.|
| `group_bar_decorate_border_width` | `4` | border width.|
| `group_bar_decorate_corner_radius` | `5` | corner radius.|
| `group_bar_decorate_padding_x` | `0` | horizontal padding.|
| `group_bar_decorate_padding_y` | `0` | vertical padding.|
| `group_bar_decorate_font_desc` | `monospace Bold 16` | font set.|

## Borders

Control the appearance of window borders.

## Cursor Theme

Set the size and theme of your mouse cursor.

```ini
cursor_size=24
cursor_theme=Adwaita
```
