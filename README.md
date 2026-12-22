# barbie can

A six-voice synth engine for the OP-1 Field, made as a pack for [open-field](https://github.com/LaP0573/open-field). After a 1982 polysynth with one oscillator a voice, plus a wave folder, phase distortion, a stereo CMOS-like drive, and drops and snags like a worn tape's. Its page is a sculpture of three towers that the knobs take apart.

![The brut page](pictures/page-brut.png)

> **Unofficial.** barbie can and open-field are not made, endorsed or supported by Teenage Engineering. The name is a play on the Barbican in London; the pack has nothing to do with Mattel, the Barbican Centre or Roland.

## Install

Pick `barbie can` on the [open-field install page](https://lap0573.github.io/open-field/), or copy `barbie can.pack` into `packs` on a unit that runs open-field with `base.pack` (base 65 or later). How to play it: [manual.md](manual.md).

## Files

| Path | What |
| --- | --- |
| `barbie can.pack` | The built pack, for OS 1.7.3 |
| `manual.md`, `pictures/` | The manual shown on the install page. The pictures are drawn by the pack's own code on a computer, with a stand-in font |
| `changes.json` | What changed in each version |
| `thumb.png` | The picture on the install page |
| `source/` | The source: the engine and its page (`barbiecan.cpp`), its tables and towers, the recipe, the bundled sounds, a desktop test and the tools for towers and sounds |
| `CREDITS.md` | Whose work it stands on |

## Building

Copy `source/` to `barbie-can/` at the root of an open-field checkout, install the Blackfin toolchain ([open-field's docs/build.md](https://github.com/LaP0573/open-field/blob/main/docs/build.md)), and from the root:

```bash
python -I tools/pack_build.py build3 --recipe barbie-can/recipe.json --profile profiles/op1f-1.7.3.json --out "barbie can.pack"
```

After a change to the recipe, delete `barbiecan_card.s` and make it again first:

```bash
python -I tools/pack_build.py card --recipe barbie-can/recipe.json --out barbie-can/barbiecan_card.s
```

The desktop test needs clang with wasm32 and Node, not the toolchain:

```bash
sh barbie-can/host/build.sh && node barbie-can/host/test.mjs out/barbie-can
```

## Licence

The code is MIT, see [LICENSE](LICENSE). The drawings, `thumb.png` and `pictures/`, are not under that licence: all rights reserved, though the open-field install page and its copies may show them with the pack. Credits and genloss's MIT notice are in [CREDITS.md](CREDITS.md).
