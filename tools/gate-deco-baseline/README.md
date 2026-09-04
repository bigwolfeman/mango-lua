# Decoration gate baseline

Captured from the pre-L1-CAIRO binary (commit `c1638b8`, before
`src/draw/cairo-node.c` existed), so a leaf that changes the shared Cairo node
diffs against the behaviour of the code that predates it.

Regenerate only when the decoration itself is meant to change:

```sh
bash tools/gate-deco.sh /tmp/deco && cp /tmp/deco/manifest.txt \
    tools/gate-deco-baseline/manifest.txt
```

The seven scenarios in `tools/gate-baseline/` never draw a group bar or a jump
label, which are the only two consumers of `src/draw/cairo-node.c`. This
baseline covers those. `decoration-pixels` is the presence assertion: a zero
count means the decoration did not draw at all, a failure a sha256 comparison
reports but cannot name.

Both suites share `/tmp/mgh-$UID` as their harness root, so **run one at a
time**. Two concurrent runs delete each other's compositor state and produce a
manifest that looks like a regression.
