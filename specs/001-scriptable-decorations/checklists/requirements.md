# Specification Quality Checklist: Scriptable Window Decorations

**Purpose**: Validate specification completeness and quality before proceeding to planning
**Created**: 2026-09-04
**Feature**: [spec.md](../spec.md)

## Content Quality

- [x] No implementation details (languages, frameworks, APIs)
- [x] Focused on user value and business needs
- [x] Written for non-technical stakeholders
- [x] All mandatory sections completed

## Requirement Completeness

- [x] No [NEEDS CLARIFICATION] markers remain
- [x] Requirements are testable and unambiguous
- [x] Success criteria are measurable
- [x] Success criteria are technology-agnostic (no implementation details)
- [x] All acceptance scenarios are defined
- [x] Edge cases are identified
- [x] Scope is clearly bounded
- [x] Dependencies and assumptions identified

## Feature Readiness

- [x] All functional requirements have clear acceptance criteria
- [x] User scenarios cover primary flows
- [x] Feature meets measurable outcomes defined in Success Criteria
- [x] No implementation details leak into specification

## Validation record

Two iterations were run.

**Iteration 1** found two requirements that failed "testable and unambiguous"
and one success criterion that failed "measurable":

- FR-023 said the decoration is redrawn at "a small number of intermediate
  sizes". No tester could decide whether an implementation passed.
- FR-024 required a per-frame ceiling with no way to observe that it had been
  reached.
- SC-010 said "no more than a handful of times", which is not a measurement.

**Iteration 2** resolved all three. FR-023 now bounds the redraw count at 5 per
resize gesture. FR-024 now requires the ceiling to be configurable and to log a
warning naming the affected decoration. SC-010 now states a concrete scenario
(full-screen size down to minimum) with a concrete bound (at most 5 redraws
across hundreds of frames). SC-011 was added to cover documentation quality,
which no other criterion measured.

All items pass as of iteration 2.

## Notes

- Zero [NEEDS CLARIFICATION] markers were needed. Every open decision was
  resolved in a structured design interview before this spec was written; the
  record of that interview is the source for the Assumptions section.
- The riskiest assumption at iteration 2 was that the compositor's existing text
  drawing is available and unchanged, and that no part of this feature already
  exists. **This has since been verified against the target branch and the
  assumption held.** The Assumptions section was updated to record what was
  found: two built-in decoration types already attached to windows, an existing
  text drawing path, and twenty appearance settings for the built-in types that
  are unreachable from the shipped example config and from the declarative
  generator. That last gap is named as explicitly out of scope so it is not
  attributed to this feature.
- No functional requirement or success criterion changed as a result of that
  verification. Scope did not shrink. The existing machinery is narrower than
  this feature needs and serves different purposes.
- Success criteria SC-002, SC-003, and SC-008 are the regression guards. They
  assert that existing users see no change unless they ask for one. Treat a
  failure in any of the three as blocking.
