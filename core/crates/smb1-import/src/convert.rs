//! One downstream policy: adapt the first overworld and its coin room to SMM2.
use mmk_editor::{DEFAULT_FLAGS, EditError, Editor, parts::Dir};
use mmk_formats::smm2::Course;
use mmk_smb1_import::{Area, Cartridge, Context, Event};

fn transition(a: &Area, to: Option<u8>) -> Result<(u8, u8), String> {
    a.transitions()
        .find(|(_, area, _)| to.is_none_or(|id| id == *area))
        .map(|(_, area, page)| (area, page))
        .ok_or_else(|| "missing coin-room transition".into())
}

pub fn world_one_one(rom: &Cartridge) -> Result<Course, String> {
    let ctx = Context {
        world: 1,
        level: 1,
        hidden_one_up: true,
        hard_mode: false,
    };
    let catalog = rom.catalog()?;
    let main = rom.area(catalog.worlds[0][0].area, ctx)?;
    let (dest, page) = transition(&main, None)?;
    let bonus = rom.area(dest, ctx)?;
    let (_, back) = transition(&bonus, Some(main.id))?;
    let goal = main
        .columns
        .iter()
        .position(|c| c.contains(&0x24))
        .ok_or("missing flagpole")?;
    let start = usize::from(page) * 16;
    let room = bonus
        .columns
        .get(start..start + 16)
        .ok_or("missing bonus room page")?;
    let mut e = Editor::new("WU");
    e.set_name("World 1-1 (NSMBU)");
    e.set_description("World 1-1 from the NES cartridge, including the underground coin room.");
    e.course.header.management_flags = 1;
    e.course.header.game_version = 1;
    e.course.header.clear_check_time = u32::MAX;
    e.course.header.year = 2000;
    e.course.header.month = 1;
    e.course.header.day = 1;
    e.set_timer(main.timer.ok_or("no starting timer")? as i16);
    e.set_start_goal(2, 2);
    e.set_area_width(goal as i32 + 10).map_err(edit)?;
    let mut inbound = None;
    let mut outbound = None;
    for (x, col) in main.columns[..=goal].iter().enumerate() {
        let x = x as i32;
        for (r, &tile) in col.iter().enumerate() {
            let y = 12 - r as i32;
            if e.protected(x, y) || x == goal as i32 {
                continue;
            }
            let part = match tile {
                0x54 => {
                    e.paint_ground(x, y).map_err(edit)?;
                    continue;
                }
                0x10 | 0x12 => {
                    let height = 1 + col[r + 1..].iter().take_while(|&&t| t == 0x14).count();
                    let index = e
                        .place_pipe(x, y + 1 - height as i32, height as u8, Dir::Up, 0)
                        .map_err(edit)?;
                    if tile == 0x10 {
                        inbound = Some(index);
                    } else if x / 16 == i32::from(back) {
                        outbound = Some(index);
                    }
                    continue;
                }
                0x51 => (4, None),
                0x61 => (6, None),
                0xc0 => (5, None),
                0xc1 => (5, Some((34, DEFAULT_FLAGS | 0x40000))),
                0x58 => (4, Some((8, DEFAULT_FLAGS))),
                0x57 => (4, Some((35, DEFAULT_FLAGS))),
                0x60 => (29, Some((33, DEFAULT_FLAGS))),
                _ => continue,
            };
            let obj = e.place(part.0, x, y).map_err(edit)?;
            if let Some((id, flags)) = part.1 {
                e.try_set_child(obj, id, flags).map_err(edit)?;
            }
        }
    }
    for cmd in &main.enemies {
        if let Event::Spawn {
            id,
            row,
            hard_only: false,
        } = cmd.event
        {
            let x = cmd.column as i32;
            match id {
                0 | 6 => {
                    e.place(if id == 6 { 0 } else { 1 }, x, 14 - i32::from(row))
                        .map_err(edit)?;
                }
                0x37..=0x3e => {
                    // The NES group starts at the camera edge when the trigger is 48 px ahead.
                    let group = id - 0x37;
                    for i in 0..2 + (group & 1) {
                        let half = 2 * (x - 3) + 3 * i32::from(i);
                        let index = e
                            .place(
                                if group < 4 { 0 } else { 1 },
                                half / 2,
                                if group & 2 != 0 { 7 } else { 3 },
                            )
                            .map_err(edit)?;
                        e.course.main.objects.items[index].x += (half % 2) * 80;
                    }
                }
                _ => return Err(format!("unsupported enemy {id} in the 1-1 adaptation")),
            }
        }
    }
    e.set_area(1);
    e.set_theme(1);
    e.set_area_width(24).map_err(edit)?;
    let mut exit = None;
    // Centre the NES screen in SMM2's minimum 24-tile sub-area.
    for (x, col) in room.iter().enumerate() {
        let x = x as i32 + 4;
        for (r, &tile) in col.iter().enumerate() {
            let y = 12 - r as i32;
            match tile {
                0x52 | 0xc2 | 0x14 => {
                    let id = match tile {
                        0x52 => 4,
                        0xc2 => 8,
                        _ => 6,
                    };
                    e.place(id, x, y).map_err(edit)?;
                }
                0x1c => {
                    exit = Some(e.place_pipe(x, y - 1, 3, Dir::Left, 0).map_err(edit)?);
                }
                _ => {}
            }
        }
    }
    for x in 0..24 {
        for y in 0..15 {
            if y < 2 || !(4..20).contains(&x) || (y >= 13 && !(6..8).contains(&x)) {
                e.paint_ground(x, y).map_err(edit)?;
            }
        }
    }
    let ceiling = e.place_pipe(6, 12, 3, Dir::Down, 0).map_err(edit)?;
    e.link_pipes(inbound.ok_or("missing surface entrance")?, ceiling)
        .map_err(edit)?;
    e.link_pipes(
        outbound.ok_or("missing return pipe")?,
        exit.ok_or("missing room exit")?,
    )
    .map_err(edit)?;
    for a in [&mut e.course.main, &mut e.course.sub] {
        a.header.liquid_start_height = 1;
        a.header.liquid_end_height = 1;
    }
    Ok(e.course)
}

fn edit(e: EditError) -> String {
    format!("SMM2 placement: {e:?}")
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    #[ignore = "set SMB1_ROM to a local standalone World iNES file"]
    fn editable_course_preserves_both_routes() {
        let image = std::fs::read(std::env::var_os("SMB1_ROM").unwrap()).unwrap();
        let c = world_one_one(&Cartridge::from_ines(&image).unwrap()).unwrap();
        let c = Course::parse(&c.to_bytes().unwrap()).unwrap();
        assert_eq!((c.header.timer, c.header.goal_x), (400, 1985));
        assert_eq!(c.header.game_style.as_str_lossy(), "WU");
        let holes: Vec<_> = (7..198)
            .filter(|x| !c.main.ground.iter().any(|t| t.x == *x && t.y == 0))
            .collect();
        assert_eq!(holes, [69, 70, 86, 87, 88, 153, 154]);
        let main = &c.main.objects;
        assert!(
            main.iter()
                .any(|o| o.id == 29 && o.child_id == 33 && (o.x - 80) / 160 == 64)
        );
        assert_eq!(main.iter().filter(|o| o.id == 0).count(), 16);
        assert_eq!(main.iter().filter(|o| o.id == 1).count(), 1);
        assert_eq!(c.sub.objects.iter().filter(|o| o.id == 8).count(), 19);
        let pipe_info: Vec<_> = main
            .iter()
            .filter(|o| o.id == 9)
            .map(|o| ((o.x - 80) / 160, o.height, (o.flags >> 20) & 31))
            .collect();
        assert_eq!(
            pipe_info,
            [
                (28, 2, 0),
                (38, 3, 0),
                (46, 4, 0),
                (57, 4, 1),
                (163, 2, 2),
                (179, 2, 0)
            ]
        );
        let mut other: Vec<_> = c
            .sub
            .objects
            .iter()
            .filter(|o| o.id == 9)
            .map(|o| ((o.flags >> 20) & 31, (o.flags >> 5) & 3))
            .collect();
        other.sort();
        assert_eq!(other, [(1, 3), (2, 1)]);
    }
}
