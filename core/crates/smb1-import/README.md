# SMB1 cartridge reader

Read a local standalone NTSC World Super Mario Bros. iNES image. Extract a zipped image first. The Rust library and the JSON commands share the same NES decoder. The SMM2 example is a separate consumer in `src/convert.rs`.

From `core/`:

```sh
cargo run -p mmk-smb1-import -- smb.nes catalog
cargo run -p mmk-smb1-import -- smb.nes area 0x25 --world 1 --level 1 --hidden-one-up > area.json
cargo run -p mmk-smb1-import -- smb.nes area 0x65 --world 8 --level 4 > castle.json
```

## Reading the JSON

Both commands emit one JSON document with `schema_version: 1`. World and level numbers are one-based. The catalog's `worlds[0]` contains World 1's progression slots in order. Intro pipe sequences share the following slot's level number. `areas` lists every addressable area, including shared underground rooms. Select a slot's `area` to decode its map in that world's context.

An area includes its header, environment, timer, CPU addresses of both source streams, terrain commands, enemy commands and rendered columns. `columns[x][row]` is the NES metatile ID at column `x`, with rows 0–12 running downwards below the status bar. One tile is 16×16 pixels. Terrain and enemy commands retain their bytes, CPU addresses and page-resolved columns. Special command rows encode operations; enemy rows use the NES sprite coordinate system. Group IDs represent spawn instructions, so an agent can choose how to place their individual enemies.

A transition updates the current warp destination. Its source column is the trigger position. To follow it, select a transition whose `world` matches the current world, decode its destination `area` in the same context and begin at column `entry_page * 16`. Several worlds or bonus rooms can share a stream. The Rust `Area::transitions()` iterator applies the world selector. Keep other records when reconstructing that area's use in a different world.

The reader runs the cartridge's own area renderer on a Ricoh 2A03 CPU core. `--hidden-one-up` selects the eligible hidden-block state (on when starting World 1 fresh), and `--hard-mode` selects the primary hard-mode flag. The default for both is off. Each render starts at page zero and ends on a page boundary after the terrain stream, its active objects and the last enemy record. This is a linear map. Gameplay-driven castle loopbacks, camera scrolling, group spawns and warp-zone choices still require their game rules. Source commands remain available to downstream tools.

The supported revision uses the NTSC World engine and its original pointer-table layout. Engine identification excludes the level-data region, so edits to the level streams there are accepted. PAL, FDS, relocated engines and mapper conversions need their own address profiles. No game bytes or keys are bundled.

## Example SMM2 consumer

```sh
cargo run -p mmk-smb1-import -- smb.nes export-one-one world-1-1.bin
RECOMP_BOOT_COURSE="$PWD/world-1-1.bin" smm2recomp --play
cargo run -p mmk-smb1-import -- smb.nes export-one-one world-1-1.bcd --keys course_table.bin
```

The example emits a new direct-boot file or an editable encrypted course using your own SMM2 course key table. It maps World 1-1 to the NSMBU style. The bonus room is centred in SMM2's minimum-width sub-area and uses a downward pipe for the NES drop-in entrance. Movement, enemies and camera behaviour use SMM2 physics. Other adaptations can consume the same Rust `Cartridge::catalog` and `Cartridge::area` APIs or the JSON, and supply their own rules.

## Verification

```sh
cargo test -p mmk-smb1-import
SMB1_ROM=/path/to/smb.nes cargo test -p mmk-smb1-import -- --ignored
```

The opt-in test uses the unmodified World cartridge. The ordinary tests use synthetic command streams and a small 6502 subroutine. Address and command names follow the [annotated SMB1 disassembly](https://www.6502disassembly.com/nes-smb/SuperMarioBros.html). For the column-rendering technique see [Matthew Earl's level extraction notes](https://matthewearl.github.io/2018/06/28/smb-level-extractor/).
