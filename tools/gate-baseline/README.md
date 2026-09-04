# Gate 0 baseline

Captured from the unmodified tree at commit `ec37a83` by:

    tools/gate-suite.sh <outdir>

`manifest.txt` is the reference every later border gate diffs against. It holds,
per scenario, the capture's sha256, the measured drawn border width of each edge
for the focused and unfocused window, and the exact geometry of every client as
the compositor reports it.

Captures are byte-reproducible across compositor launches, so a later run that
changes nothing visible reproduces these sha256 values exactly. That is what
makes SC-003 ("every existing configuration produces pixel-identical output") a
command rather than an opinion:

    tools/gate-suite.sh /tmp/g1 && diff tools/gate-baseline/manifest.txt /tmp/g1/manifest.txt

The PNGs are not stored. The sha256 in the manifest identifies them, and
regenerating the set takes about 30 seconds.

Two things this baseline does not cover, and cannot: output scale is always
1.0, and the resolution is fixed at 1280x720 because wlroots 0.20 ignores
`WLR_HEADLESS_OUTPUT_SIZE`.
