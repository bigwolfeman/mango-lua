---
title: Animations
description: Configure smooth transitions for windows and layers.
---

## Enabling Animations

mangowm supports animations for both standard windows and layer shell surfaces (like bars and notifications).

```ini
animations=1
layer_animations=1
```

## Animation Types

You can define different animation styles for opening and closing windows and layer surfaces.

Available types: `slide`, `zoom`, `fade`, `none`.

```ini
animation_type_open=zoom
animation_type_close=slide
layer_animation_type_open=slide
layer_animation_type_close=slide
```

## Fade Settings

Control the fade-in and fade-out effects for animations.

```ini
animation_fade_in=1
animation_fade_out=1
fadein_begin_opacity=0.5
fadeout_begin_opacity=0.5
```

- `animation_fade_in` — Enable fade-in effect (0: disable, 1: enable)
- `animation_fade_out` — Enable fade-out effect (0: disable, 1: enable)
- `fadein_begin_opacity` — Starting opacity for fade-in animations (0.0–1.0)
- `fadeout_begin_opacity` — Starting opacity for fade-out animations (0.0–1.0)

## Zoom Settings

Adjust the zoom ratios for zoom animations.

```ini
zoom_initial_ratio=0.4
zoom_end_ratio=0.8
```

- `zoom_initial_ratio` — Initial zoom ratio
- `zoom_end_ratio` — End zoom ratio

## Durations

Control the speed of animations (in milliseconds).

| Setting | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `animation_duration_move` | integer | `500` | Move animation duration (ms) |
| `animation_duration_open` | integer | `400` | Open animation duration (ms) |
| `animation_duration_tag` | integer | `300` | Tag animation duration (ms) |
| `animation_duration_close` | integer | `300` | Close animation duration (ms) |
| `animation_duration_focus` | integer | `0` | Focus change (opacity transition) animation duration (ms) |

```ini
animation_duration_move=500
animation_duration_open=400
animation_duration_tag=300
animation_duration_close=300
animation_duration_focus=0
```

## Custom Bezier Curves

Bezier curves determine the "feel" of an animation (e.g., linear vs. bouncy). The format is `x1,y1,x2,y2`.

You can visualize and generate curve values using online tools like [cssportal.com](https://www.cssportal.com/css-cubic-bezier-generator/) or [easings.net](https://easings.net).

| Setting | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `animation_curve_open` | string | `0.46,1.0,0.29,0.99` | Open animation bezier curve |
| `animation_curve_move` | string | `0.46,1.0,0.29,0.99` | Move animation bezier curve |
| `animation_curve_tag` | string | `0.46,1.0,0.29,0.99` | Tag animation bezier curve |
| `animation_curve_close` | string | `0.46,1.0,0.29,0.99` | Close animation bezier curve |
| `animation_curve_focus` | string | `0.46,1.0,0.29,0.99` | Focus change (opacity transition) animation bezier curve |
| `animation_curve_opafadein` | string | `0.46,1.0,0.29,0.99` | Open opacity animation bezier curve |
| `animation_curve_opafadeout` | string | `0.5,0.5,0.5,0.5` | Close opacity animation bezier curve |

```ini
animation_curve_open=0.46,1.0,0.29,0.99
animation_curve_move=0.46,1.0,0.29,0.99
animation_curve_tag=0.46,1.0,0.29,0.99
animation_curve_close=0.46,1.0,0.29,0.99
animation_curve_focus=0.46,1.0,0.29,0.99
animation_curve_opafadein=0.46,1.0,0.29,0.99
animation_curve_opafadeout=0.5,0.5,0.5,0.5
```

## Decoration motion

Script-drawn decorations (`mango.deco.*`) are children of their window's scene
tree, so a move, resize or tag animation carries them along with no script and
no repaint. These five keys control what happens once the window stops.

The *settle* is the transition over that stop. The window takes its final box
immediately; the decorations keep the box they had, hold for `deco_settle_delay`
milliseconds, then ease into place over `deco_settle_duration`. It is what
separates a decoration welded to the window from one that trails it.

| Setting | Type | Default | Range | Description |
| :--- | :--- | :--- | :--- | :--- |
| `deco_settle_duration` | integer | `animation_duration_move` | 0-2000 | Settle length, ms |
| `deco_settle_delay` | integer | `0` | 0-500 | Hold before the settle starts, ms |
| `deco_settle_curve` | string | `animation_curve_move` | - | Settle bezier curve, four numbers |
| `deco_repaint_threshold` | integer | `25` | 1-100 | Size drift, as a percentage of the last painted size, past which a decoration is redrawn rather than stretched |
| `deco_paint_budget` | integer | `32` | 1-256 | Script paint calls allowed per frame |

`deco_settle_duration` and `deco_settle_curve` inherit from the corresponding
move keys, so raising `animation_duration_move` lengthens the settle too unless
you name a value of your own. Setting `deco_settle_duration=0` is a value, not
"unset": the decorations snap with the window.

`deco_settle_delay` is capped at 500 ms. A decoration trailing further than that
stops reading as style and starts reading as lag.

`deco_repaint_threshold` is the throttle that keeps a resize cheap. A decoration
that declares itself stretchable along an axis is never redrawn for a size change
on that axis: the scene node scales the pixels it already has. One that does not
is redrawn, but only once the size has drifted past this percentage, and no more
than five times over a single resize gesture however long the gesture lasts. The
last of those five is the one that runs when the settle finishes, so the pixels
always end up correct.

`deco_paint_budget` is a ceiling on how much script drawing one frame may do.
Past it, repaints are deferred to a later frame and a warning naming the
decoration is logged. Compositor frame rate always wins over decoration
freshness.

```ini
# no delay, half-second settle, redraw at 25% drift, 32 paints a frame
deco_settle_delay=0
deco_repaint_threshold=25
deco_paint_budget=32

# a decoration that trails a quarter second behind, then eases in over one second
deco_settle_delay=250
deco_settle_duration=1000
deco_settle_curve=0.46,1.0,0.29,0.99
```

## Tag Animation Direction

Control the direction of tag switch animations.

| Setting | Default | Description |
| :--- | :--- | :--- |
| `tag_animation_direction` | `1` | Tag animation direction (1: horizontal, 0: vertical) |