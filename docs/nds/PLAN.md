# Nintendo DS port: plan

A port of the retail game's C (`src/`) to the Nintendo DS (ARM9, BlocksDS),
kept apart from the matching build: nothing under `src/`, `include/`,
`config/` or `asm/` changes for it, and `./build-and-verify.sh` is unaffected.
Everything DS lives in `ports/nds/` and `docs/nds/`.

This branch is not sent to the upstream repository.

## What was measured

Compiling every `src/` unit with `-DHOST_BUILD` against psyz's headers
(MIT, <https://github.com/Xeeynamo/psyz>): about 480 errors in total, nearly
all of them libgs (`GsSortObject4`, `GsInitCoordinate2`, `GsF_LIGHT`,
`GsOUT_PACKET_P`, `GsIMAGE`). libgte, libgpu, libcd, libspu and libetc
already agree. So the game code needs no rewrite; the DS work is the
platform layer.

## What M1 found: the game's data is not in C

`ports/nds/tools/host_check.sh PSYZ_DIR` now parses all 42 units with 0
errors (compat headers in `ports/nds/compat/`: Sony's libgs layout, libpad,
libapi, libmcrd, sys/file). `--link` lists what is still undefined: about
400 symbols. About 150 are Psy-Q calls (Cd*, Ss*, Gs*, Pad*, Dec*, Lerp...),
about 40 are overlay entry points, and the rest are **the game's globals and
strings**, which the retail link places at fixed PlayStation addresses
(`config/symbols.*`: ~800 data symbols, none in C). The initial values live
in the user's `SLPS_017.62`, and some words in them are pointers into the
PlayStation address space.

So the port needs a host tool (`datagen`) that, from the user's own exe and
the symbols file, writes the data image, a linker fragment giving each symbol
its DS address, and a relocation list for the pointer words (data pointers
shifted, function pointers resolved by symbol name). Nothing derived from the
exe is committed. `ports/nds/tools/psxscan.py` measures how many such words
there are and how many point exactly at a known symbol, before the format is
fixed.

## Layers

1. **Boot** (`ports/nds/src/ds_main.c`): libnds init, console on the
   sub-screen, build banner, frame loop. Milestone M0.
2. **compat**: Psy-Q's API on the DS. GTE in C (psyz's `libgte.c`, ported,
   no float), libgs written against Sony's struct layout (the game pokes
   packets directly), libgpu primitives collected in the ordering table and
   walked at `DrawOTag`.
3. **GX backend**: the walk of the ordering table emits GX polygons.
   Textures come from a converter, not from a VRAM copy.
4. **Converter** (host, Python): reads the user's own disc files, writes DS
   textures (shared palettes), model display lists and audio to the SD card.
5. **Audio**: SPU ADPCM (VAB) converted at build time to IMA-ADPCM, played
   on hardware channels; CD audio/XA as streamed PCM.

Lessons carried over from the Sonic R DS port: no PS1 VRAM shadow copy in
RAM, baked GX lists for static models, shared palettes and half-size pages
where 512 KB of texture memory demands it, hardware sprites for the HUD,
hot loops in ITCM, no texture-bank switching while the 3D engine renders.

## Rules for this port

- No game data, Sony file, disc image, ROM or converted output is committed.
- No identifying information about the operator in any file or commit.
- Build is done by the user with BlocksDS; the sandbox has no ARM compiler,
  so `ports/nds/tools/host_check.sh` only checks that the sources parse.

## Milestones

| | what | status |
| --- | --- | --- |
| M0 | boots, shows a banner on both screens | written, untested |
| M1a | whole game parses against the compat headers | done (0 errors) |
| M1b | datagen: data image, symbol placement, relocations | done, assembles |
| M1c | resident game links on the DS with Psy-Q stubs; `main()` runs and shows its state | written, links on the host cross-compiler, untested on hardware |
| M1d | overlays: each overlay's functions renamed per overlay, entry points through the active overlay; overlay data from the disc files | next |
| M2 | libgs/libgpu to GX, untextured menu | |
| M3 | converter: TIM to DS textures, menu textured | |
| M4 | stage loading, player, camera | |
| M5 | audio | |

## Overlays (found in M1c)

Every overlay C file defines the same names (`StepStageFrame`...) because the
retail overlays all load at one address, and `FUNC_ALIAS` gives each its
entry points. The resident code calls those at fixed addresses. On the DS all
overlays are linked in, so M1d renames each overlay object's own globals with
a per-overlay prefix and generates trampolines for the resident entry points
that jump to the loaded overlay's copy. Overlay data comes from the owner's
overlay files. M1c builds the resident units only.

## Checking without hardware

`ports/nds/tools/link_check.sh` cross-compiles everything the build uses with
zig cc (`pip install ziglang`) for ARM, runs datagen and lists the symbols
still undefined; only libnds, libc and compiler-runtime names may remain.
