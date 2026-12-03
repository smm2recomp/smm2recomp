use super::*;

#[test]
fn terrain_page_changes_and_operands_are_lossless() {
    let bytes = [0x2d, 3, 0x1b, 0xf8, 0x2e, 0x41, 0x3d, 0x4b, 0xfd];
    let r = terrain_commands(&bytes, 0xa000).unwrap();
    assert_eq!(
        r.iter().map(|c| (c.column, c.kind)).collect::<Vec<_>>(),
        [
            (50, "page_control"),
            (65, "enterable_pipe"),
            (66, "change_area_attributes"),
            (67, "castle_loop")
        ]
    );
    assert_eq!(r[1].address, 0xa002);
    assert_eq!(r[1].raw, [0x1b, 0xf8]);
    assert_eq!(terrain_kind(15, 0x70), "unknown");
    assert!(terrain_commands(&[0x10], 0xa000).is_err());
}

#[test]
fn enemy_pages_world_selectors_and_hard_mode_survive() {
    let b = [0x0f, 3, 0x24, 0xc6, 0x3e, 0xc2, 0x65, 0xff];
    let e = enemy_commands(&b, 0xa000).unwrap();
    assert!(matches!(e[0].event, Event::SelectPage { page: 3 }));
    // Explicit page select suppresses a second increment on the next record.
    assert_eq!(e[1].column, 50);
    assert!(matches!(
        e[1].event,
        Event::Spawn {
            id: 6,
            row: 4,
            hard_only: true
        }
    ));
    assert_eq!((e[2].address, e[2].column), (0xa004, 67));
    assert!(matches!(
        e[2].event,
        Event::Transition {
            area: 0x42,
            world: 4,
            entry_page: 5
        }
    ));
    assert!(enemy_commands(&b[..6], 0xa000).is_err());
}

#[test]
fn rejects_truncated_images_and_unknown_engines() {
    assert!(Cartridge::from_ines(b"NES").is_err());
    let mut image = vec![0; 16 + 32768];
    image[..5].copy_from_slice(b"NES\x1a\x02");
    assert!(Cartridge::from_ines(&image).is_err());
    image[6] = 4;
    assert!(Cartridge::from_ines(&image).is_err());
}

#[test]
fn runs_nested_subroutines_with_a_real_stack() {
    let mut cpu = CPU::new(Memory::new(), Ricoh2a03);
    cpu.registers.stack_pointer.0 = 0xff;
    cpu.memory
        .set_bytes(0x8000, &[0x20, 0x04, 0x80, 0x60, 0xe6, 0x20, 0x60]);
    call(&mut cpu, 0x8000).unwrap();
    assert_eq!(cpu.memory.get_byte(0x20), 1);
    assert_eq!(cpu.registers.stack_pointer.0, 0xff);
}

#[test]
#[ignore = "set SMB1_ROM to a local standalone World iNES file"]
fn retail_worlds_and_areas() {
    let mut bytes = std::fs::read(std::env::var_os("SMB1_ROM").expect("set SMB1_ROM")).unwrap();
    let rom = Cartridge::from_ines(&bytes).unwrap();
    let catalog = rom.catalog().unwrap();
    let ctx = Context {
        world: 1,
        level: 1,
        hidden_one_up: true,
        hard_mode: false,
    };
    assert_eq!((catalog.worlds.len(), catalog.areas.len()), (8, 34));
    for (w, world) in catalog.worlds.iter().enumerate() {
        assert_eq!(
            world
                .iter()
                .filter(|e| !e.pipe_intro)
                .map(|e| e.level)
                .collect::<Vec<_>>(),
            [1, 2, 3, 4]
        );
        for entry in world {
            let a = rom
                .area(
                    entry.area,
                    Context {
                        world: w as u8 + 1,
                        level: entry.level,
                        ..ctx
                    },
                )
                .unwrap();
            assert!(!a.columns.is_empty());
        }
    }
    for &id in &catalog.areas {
        let a = rom.area(id, ctx).unwrap();
        for e in a.enemies {
            if let Event::Transition { area, .. } = e.event {
                assert!(catalog.areas.contains(&area));
            }
        }
    }
    let id = catalog.worlds[0][0].area;
    let a = rom.area(id, ctx).unwrap();
    assert_eq!(a.columns[64][6], 0x60);
    assert_ne!(
        rom.area(
            id,
            Context {
                hidden_one_up: false,
                ..ctx
            }
        )
        .unwrap()
        .columns[64][6],
        0x60
    );
    let (_, room, page) = a.transitions().next().unwrap();
    let bonus = rom.area(room, ctx).unwrap();
    let first = usize::from(page) * 16;
    assert_eq!(
        bonus.columns[first..first + 16]
            .iter()
            .flatten()
            .filter(|&&t| t == 0xc2)
            .count(),
        19
    );
    assert!(
        bonus
            .transitions()
            .any(|(_, area, page)| area == id && page == 10)
    );

    // Data-only level edits retain the engine layout. Move the first question block.
    let command = a
        .terrain
        .iter()
        .find(|c| c.kind == "coin_question")
        .unwrap();
    let prg_start = 16 + usize::from(bytes[6] & 4 != 0) * 512;
    bytes[prg_start + command.address - 0x8000] += 0x10;
    let edited = Cartridge::from_ines(&bytes).unwrap().area(id, ctx).unwrap();
    assert_ne!(edited.columns[16][7], a.columns[16][7]);
    assert_eq!(edited.columns[17][7], a.columns[16][7]);
}
