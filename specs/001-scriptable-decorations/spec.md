# Feature Specification: Scriptable Window Decorations

**Feature Branch**: `001-scriptable-decorations`
**Created**: 2026-09-04
**Status**: Draft
**Input**: User description: "Scriptable window decorations for mango-lua: per-edge border widths with per-state variants, plus a Lua-scriptable canvas decoration system for arbitrary geometry attached to windows"

## User Scenarios & Testing *(mandatory)*

### User Story 1 - Per-edge and per-state borders from config (Priority: P1)

A user wants a border on only the top edge of their windows, and wants borders to
disappear entirely on unfocused windows. Today every window gets the same border
thickness on all four sides, and the only per-state control is color. The user
edits their config file, reloads, and sees the border they described.

**Why this priority**: This is the smallest slice that delivers real value on its
own. It needs no scripting, no new drawing surface, and no knowledge of the
extension system. It also covers the two concrete cases that motivated the whole
feature: a top-only border, and a border that only appears on the focused window.
No other window manager in this ecosystem offers per-edge thickness, so this
alone is a differentiator.

**Independent Test**: Set a config with four different edge thicknesses and three
state variants, reload the compositor config, and confirm each edge renders at
the requested thickness and each state renders its own variant. Requires no Lua
script and no other story to be implemented.

**Acceptance Scenarios**:

1. **Given** a config specifying a border only on the top edge, **When** the user
   reloads config, **Then** every window shows a border on its top edge and no
   visible border on the other three edges.
2. **Given** a config with a thickness of zero for the unfocused state and a
   non-zero thickness for the focused state, **When** the user moves focus
   between two windows, **Then** the border appears on the newly focused window
   and disappears from the other, and **neither window changes position or size**.
3. **Given** a config with different thicknesses on adjacent edges and a non-zero
   corner radius, **When** windows render, **Then** the corner where the two
   different thicknesses meet renders as a clean square join rather than a
   stepped arc.
4. **Given** a config with equal thickness on all four edges, **When** windows
   render, **Then** the result is visually identical to the current behavior,
   including corner rounding.
5. **Given** a declaratively generated config, **When** the generator is given
   per-edge values, **Then** the generated config is accepted and invalid values
   are rejected before the compositor starts.

---

### User Story 2 - Custom-shaped decorations painted from a script (Priority: P2)

A user wants a decoration that no border setting can express: a handle standing
off from the window edge, an accent with a triangular notch cut out of it, a bar
along one side with a shape of their choosing. They write a short script that
declares where the decoration sits relative to the window and how to draw it, and
it appears on the windows they choose.

**Why this priority**: This is the capability the user actually asked for, and it
subsumes every future decoration request. It depends on nothing in Story 1 and
can ship independently. It is second only because Story 1 answers the immediate
need with far less surface area.

**Independent Test**: Write a script that attaches a decoration drawn as a simple
filled shape to every window on one tag, and confirm it appears in the right
place, moves and resizes with its window, and disappears when the window closes.

**Acceptance Scenarios**:

1. **Given** a script that attaches a decoration anchored to a window's top edge,
   **When** a window opens, **Then** the decoration appears at that edge at the
   requested size.
2. **Given** an attached decoration, **When** its window is moved or resized,
   **Then** the decoration stays correctly positioned relative to the window
   throughout the motion.
3. **Given** an attached decoration, **When** the window closes, **Then** the
   decoration is removed and no visual artifact remains.
4. **Given** a decoration script containing an error, **When** the compositor
   invokes it, **Then** a diagnostic is written to the log, that decoration fails
   to draw, and the compositor continues running normally.
5. **Given** decorations attached to windows, **When** the user reloads their
   config, **Then** all previous decorations are removed and only decorations
   declared by the new configuration are present.
6. **Given** a decoration declared to draw over window content, **When** its
   window enters fullscreen, **Then** the decoration is hidden.

---

### User Story 3 - A ready-made shape vocabulary (Priority: P3)

A user wants a chamfered corner, a hexagon, an arrow, or a rounded bar without
working out the curve mathematics themselves. They name the shape they want and
supply its parameters.

**Why this priority**: Story 2 is usable without this, but only by users willing
to write path geometry by hand. This is what turns the capability from a
primitive into something people actually build with. It is a pure addition on top
of Story 2 with no changes to anything else.

**Independent Test**: Write a script that draws each provided shape into a
decoration on its own window, and visually confirm every shape renders as its
name describes.

**Acceptance Scenarios**:

1. **Given** the shape vocabulary, **When** a user names a shape and supplies its
   parameters, **Then** the decoration renders that shape.
2. **Given** a shape, **When** the user applies a translation, scale, or rotation
   to it, **Then** the rendered result reflects that transformation.
3. **Given** a shape drawn at two different sizes, **When** both render, **Then**
   each is correctly proportioned to its own size.

---

### User Story 4 - Decorations that follow and trail window motion (Priority: P4)

A user wants their decorations to feel attached to the window rather than
mechanically welded to it: during a resize the decoration keeps up, and once the
window settles the decoration eases into its final form, optionally a beat
behind, so the motion reads as deliberate.

**Why this priority**: Pure refinement of Story 2. Everything works without it;
it is what makes the result feel finished rather than functional.

**Independent Test**: Open and resize a window with a decoration attached and
observe that the decoration keeps pace during the motion and settles smoothly
afterwards, with a configured delay taking visible effect.

**Acceptance Scenarios**:

1. **Given** a decoration on a window, **When** the window is resized, **Then**
   the decoration tracks the window throughout without visible tearing or lag
   spikes.
2. **Given** a configured settle delay, **When** a window finishes resizing,
   **Then** the decoration completes its transition after that delay.
3. **Given** a window shrinking below the size its decoration content needs,
   **When** the shrink completes, **Then** the decoration has re-laid-out to fit
   rather than appearing squashed.
4. **Given** many windows animating at once, **When** all their decorations
   update, **Then** the compositor does not drop frames.

---

### Edge Cases

- **Adjacent edges of different thickness meeting at a rounded corner.** The
  corner renders as a square join. Rounding is applied only where the two edges
  meeting at that corner have equal thickness.
- **A state whose border is thinner than another state's.** Space is reserved for
  the thickest state, so a thinner state leaves a transparent gap rather than
  moving the window. Focus changes never move or resize a window.
- **A decoration script that raises an error, loops, or returns nothing.** The
  failure is contained: it is logged, that decoration does not draw, and the
  compositor keeps running.
- **More decorations requesting redraws than can be served in one frame.** A
  ceiling applies. Excess redraws are deferred and a warning is logged.
  Decorations may appear briefly stale; frame rate is never sacrificed.
- **Configuration reload while decorations exist.** All decorations are removed
  and recreated from the new configuration. A decoration deleted from the config
  never survives a reload.
- **A window moving to a display with a different scale factor.** Decorations are
  redrawn for the new scale and remain crisp.
- **A window whose size shrinks below the space its borders reserve.** The window
  remains valid and visible; no negative or wrapped dimensions occur.
- **Fullscreen, and any existing setting that suppresses borders.** Border-level
  decorations follow the existing suppression rules. Decorations drawn over
  window content are always hidden in fullscreen.
- **A window with no decorations at all.** Behavior and performance are unchanged
  from today.

## Requirements *(mandatory)*

### Functional Requirements

#### Borders

- **FR-001**: Users MUST be able to specify border thickness independently for
  each of a window's four edges.
- **FR-002**: The configuration MUST accept a single value meaning all four
  edges, and MUST continue to accept every existing configuration unchanged with
  identical visual results.
- **FR-003**: Users MUST be able to specify a separate set of edge thicknesses
  for each of the three existing window states: normal, focused, and urgent.
- **FR-004**: Changing window state MUST NOT change any window's position or
  size. Space is reserved per edge for the thickest configured state.
- **FR-005**: Corner rounding MUST apply where the two edges meeting at a corner
  have equal thickness, and MUST render a square join where they differ.
- **FR-006**: Invalid border configuration MUST be rejected with a diagnostic
  identifying the offending value, both at compositor startup and in the
  declarative configuration generator.
- **FR-007**: Existing settings that suppress borders MUST continue to suppress
  all edges.

#### Scripted decorations

- **FR-008**: Users MUST be able to attach a decoration to a window from a
  script, declaring where it sits relative to that window and how large it is.
- **FR-009**: Users MUST be able to draw arbitrary two-dimensional shapes into a
  decoration, including filled and outlined paths, curves, and transparency.
- **FR-010**: A decoration MUST be able to be drawn either behind or over its
  window's content, declared by the user.
- **FR-011**: Decorations MUST track their window's position and size through
  every movement, resize, and animation.
- **FR-012**: Decorations MUST be removed automatically when their window closes.
- **FR-013**: Users MUST be able to detach a decoration explicitly and to request
  that a decoration redraw itself.
- **FR-014**: An error in user drawing code MUST NOT terminate or destabilize the
  compositor. It MUST be logged and contained to that decoration.
- **FR-015**: All decorations MUST be removed on configuration reload, and only
  those declared by the new configuration recreated.
- **FR-016**: Decorations drawn over window content MUST be hidden while their
  window is fullscreen.
- **FR-017**: The system MUST provide a named vocabulary of common shapes so that
  users are not required to express geometry as raw curves.
- **FR-018**: Users MUST be able to apply translation, scale, and rotation to a
  shape.
- **FR-019**: Decorations MUST be redrawn when their window's display scale
  changes, so they remain crisp on every display.

#### Motion

- **FR-020**: Decorations MUST follow window motion without requiring the user's
  drawing code to run on every frame.
- **FR-021**: A decoration MUST complete a transition to its correct appearance
  after its window's motion settles.
- **FR-022**: Users MUST be able to configure the duration, easing, and an
  optional delay for that settling transition, with the delay bounded.
- **FR-023**: When a window shrinks far enough that a decoration can no longer
  simply be stretched, the decoration MUST be redrawn at intermediate sizes
  rather than on every frame, and MUST redraw no more than 5 times over a single
  resize gesture regardless of that gesture's duration.
- **FR-024**: The system MUST enforce a configurable per-frame ceiling on user
  drawing work. Beyond that ceiling, redraws are deferred to a later frame and a
  warning naming the affected decoration is logged. Compositor frame rate takes
  precedence over decoration freshness.

#### Scripting surface

- **FR-025**: Multiple independent scripts MUST be able to observe the same
  compositor event without displacing each other's handlers.
- **FR-026**: Users MUST be able to remove a previously registered event handler.
- **FR-027**: Users MUST be able to observe window resize events, at a rate
  bounded so that a handler cannot degrade compositor performance.
- **FR-028**: Users MUST be able to set border appearance per window and per tag
  in response to compositor events.
- **FR-029**: The decoration interface MUST accept the declarations needed for
  future pointer interaction and reject them with a clear "not yet supported"
  diagnostic, so that adding interaction later does not change the interface
  shape.

### Key Entities

- **Border specification**: The thickness of each of a window's four edges, for
  each window state, plus corner rounding. Resolved from global configuration,
  per-tag settings, per-window rules, and script overrides.
- **Decoration**: A user-defined visual element attached to one window. Carries
  its anchor relative to the window, its size, whether it draws behind or over
  window content, its drawing procedure, and its motion behavior.
- **Shape**: A named, parameterized geometric form that can be drawn into a
  decoration and transformed.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: A user can produce a border on a single chosen edge by editing
  configuration only, with no scripting, and see it take effect on the next
  config reload.
- **SC-002**: With borders configured to appear only on the focused window,
  moving focus across every window on a display causes **zero** windows to change
  position or size.
- **SC-003**: Every existing configuration in use today produces pixel-identical
  output after the change.
- **SC-004**: A user can attach a custom-shaped decoration to a window with a
  script of fewer than 20 lines.
- **SC-005**: Every shape in the provided vocabulary renders correctly, verified
  by a single script that draws all of them side by side.
- **SC-006**: With a decoration attached to every visible window on a display,
  opening, closing, moving, and resizing windows sustains the display's full
  refresh rate with no dropped frames.
- **SC-007**: A deliberately broken decoration script logs a diagnostic and the
  compositor continues running with no other decoration affected.
- **SC-008**: After a configuration reload that removes a decoration, zero
  instances of it remain on screen.
- **SC-009**: Two independent scripts registering handlers for the same event
  both receive it.
- **SC-010**: A window dragged from full-screen size down to its minimum ends
  with its decoration correctly laid out, having redrawn at most 5 times during
  the drag, against the hundreds of frames the drag spans.
- **SC-011**: A user who has never seen the configuration format can produce a
  border on one edge only, in three states, using the reference documentation
  alone and without reading source code.

## Assumptions

- The audience is users who configure the compositor by editing its
  configuration file, and users who extend it with scripts. Both groups already
  exist for this project.
- The existing per-state color handling and its animation are reused for state
  transitions rather than replaced.
- The three window states already recognized by the compositor, normal, focused
  and urgent, are the complete set. A larger matrix of states crossed with window
  modes is deliberately out of scope; scripts can express those cases directly.
- Pointer interaction with **user-scripted** decorations is out of scope for the
  first release; the interface reserves room for it. The compositor's existing
  built-in decorations already handle clicks, and that behavior is unchanged.
- Text rendering inside decorations is not part of this feature's scope. The
  compositor already draws text, and this feature neither extends nor changes it.
- The compositor already ships two built-in decoration types attached to windows,
  one used for window-group tabs and one for jump-mode labels. This feature adds
  a user-facing way to define decorations; it does not replace or alter either
  existing type.
- Twenty existing appearance settings for those built-in decorations are absent
  from the shipped example configuration and from the declarative configuration
  generator, so users of either cannot reach them today. Bringing them into line
  with the settings this feature adds is desirable but is **not** in scope here,
  and is recorded so the gap is not mistaken for something this feature caused.
- Borders affect the space available to the window's own content within the area
  the tiling layout already assigns. Making borders push neighbouring windows
  apart is explicitly out of scope.
- The declarative configuration generator is updated in the same change as the
  configuration schema, so declaratively configured users are never silently
  broken.
- All runtime validation happens in a virtual machine. The developer's own
  desktop runs this compositor and is never used as a test target.
- Existing published behavior of the scripting interface may change in one
  specific way, event handler registration, and the shipped scripts that depend
  on the old behavior are updated in the same change.
