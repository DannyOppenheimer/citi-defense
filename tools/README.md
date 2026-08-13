# Asset pipeline and host tests

Everything under `src/sprites/*.bin` and `src/generated.h` is generated. They
are committed, so `./build.sh` works on its own — you only need these tools
after changing the artwork in `temp/` or the route in `guide/guide.png`.

## `mkassets.py`

```
python3 tools/mkassets.py
```

Reads the PNGs and writes the packed binaries plus `src/generated.h`. It does
all the work the Mac Plus cannot afford at runtime:

- Converts `BostonBackground.png` and the alpha-masked
  `BostonForeground.png` into a street plan, tree occluder mask, and tree line
  art. The mask is a superset of the art so the compositor can skip any
  32-pixel cell whose mask word is zero without losing a tree trunk.
- Traces the red route out of `guide.png` and resamples it to one point per
  pixel. Snakes then walk the table by index — no per-frame geometry at all,
  and bullet lead prediction is just `index + speed * flight_time`.
- Builds transparency masks by closing each outline and flood filling it, and
  derives the west/south gun poses by mirroring the east/north artwork.
- Slices `Numbers.png` (which runs 1–9 then 0) into digits and lifts the coin
  glyph out of `MoneyCounter.png`.

Small sprites are stored one big-endian `uint32` per row, left aligned; HUD
panels keep their natural rowBytes because they are opaque and byte aligned.

## `preview.py`

Renders a mock frame to a PNG using the same coordinates as `src/level1.c`.
Useful for checking HUD and shop placement without an emulator.

## `hosttest/`

Compiles the real `src/level1.c` on the build host and plays the level headless.
`U32` is redefined as a byte-swapping stand-in, so every long access in the
compositor behaves exactly as it does on a 68000.

```
g++ -O1 -fsanitize=address,undefined -std=c++17 -Itools/hosttest \
    -o /tmp/harness tools/hosttest/harness.cpp
/tmp/harness /tmp/frames <dump-every> src/sprites <script> <verify-every>
```

`script` is 0 (sweep the route), 1 (build nothing, lose), or 2 (park the cursor
at each compass point so all four gun facings and the turning delay run).

The useful part is `verify-every`: pass 1 and every frame is compared against a
repaint of the whole field from the same game state. Anything other than
`0 pixels` means the incremental renderer erased too much or left something
behind. It also reports a rough 68000 cycle cost for the busiest frame.
