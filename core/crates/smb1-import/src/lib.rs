//! Read the NTSC SMB1 cartridge's progression and area streams. Coordinates use NES
//! metatile columns (16 px), raw object rows and CPU addresses. See the crate README.
use mos6502::{
    cpu::CPU,
    instruction::Ricoh2a03,
    memory::{Bus, Memory},
};
use serde::Serialize;
use sha2::{Digest, Sha256};

pub const SCHEMA_VERSION: u8 = 1;
const WORLD_OFFSETS: usize = 0x9cb4;
const PROGRESSION: usize = 0x9cbc;
const ENEMY_BASE: usize = 0x9ce0;
const ENEMY_LO: usize = 0x9ce4;
const ENEMY_HI: usize = 0x9d06;
const AREA_BASE: usize = 0x9d28;
const AREA_LO: usize = 0x9d2c;
const AREA_HI: usize = 0x9d4e;
const LEVEL_DATA_END: usize = 0xaedc;
type Result<T> = std::result::Result<T, String>;

pub struct Cartridge<'a>(&'a [u8]);

#[derive(Serialize)]
pub struct Entry {
    pub level: u8,
    pub area: u8,
    pub raw_pointer: u8,
    pub pipe_intro: bool,
}

#[derive(Serialize)]
pub struct Catalog {
    pub schema_version: u8,
    pub worlds: Vec<Vec<Entry>>,
    pub areas: Vec<u8>,
}

#[derive(Clone, Copy, Serialize)]
pub struct Context {
    pub world: u8,
    pub level: u8,
    pub hidden_one_up: bool,
    pub hard_mode: bool,
}

#[derive(Serialize)]
pub struct TerrainCommand {
    pub address: usize,
    pub column: usize,
    pub row: u8,
    pub raw: [u8; 2],
    pub kind: &'static str,
}

#[derive(Serialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum Event {
    Spawn { id: u8, row: u8, hard_only: bool },
    Transition { area: u8, world: u8, entry_page: u8 },
    SelectPage { page: u8 },
}

#[derive(Serialize)]
pub struct EnemyCommand {
    pub address: usize,
    pub column: usize,
    pub raw: Vec<u8>,
    #[serde(flatten)]
    pub event: Event,
}

#[derive(Serialize)]
pub struct Area {
    pub schema_version: u8,
    pub id: u8,
    pub context: Context,
    pub environment: &'static str,
    pub terrain_address: usize,
    pub enemy_address: usize,
    pub header: [u8; 2],
    /// None means keep the clock on entering a sub-area.
    pub timer: Option<u16>,
    pub terrain: Vec<TerrainCommand>,
    pub enemies: Vec<EnemyCommand>,
    pub columns: Vec<[u8; 13]>,
}

impl Area {
    /// Active destination changes in stream order. A record changes the destination
    /// used by subsequent entries; its trigger column need not coincide with a pipe.
    pub fn transitions(&self) -> impl Iterator<Item = (&EnemyCommand, u8, u8)> {
        self.enemies.iter().filter_map(|cmd| match cmd.event {
            Event::Transition {
                area,
                world,
                entry_page,
            } if world == self.context.world => Some((cmd, area, entry_page)),
            _ => None,
        })
    }
}

impl Cartridge<'_> {
    pub fn from_ines(data: &[u8]) -> Result<Cartridge<'_>> {
        let h = data.get(..16).ok_or("short iNES header")?;
        let extended = h[7] & 0x0c == 8;
        if &h[..4] != b"NES\x1a"
            || h[4] != 2
            || h[6] >> 4 != 0
            || h[7] & 0xf0 != 0
            || (extended && (h[8] & 15 != 0 || h[9] & 15 != 0))
        {
            return Err("expected a standalone 32 KiB NROM iNES cartridge".into());
        }
        let start = 16 + usize::from(h[6] & 4 != 0) * 512;
        let prg = data.get(start..start + 32768).ok_or("truncated PRG")?;
        // Identify the engine and symbol layout independently of the course data.
        let mut hash = Sha256::new();
        hash.update(&prg[..WORLD_OFFSETS - 0x8000]);
        hash.update(&prg[LEVEL_DATA_END - 0x8000..]);
        if format!("{:x}", hash.finalize())
            != "4906f4f0d2a44ff4c1a836be111566393e96c77162f477640ddd453f7298a12b"
        {
            return Err("unsupported engine revision (expected standalone NTSC World)".into());
        }
        Ok(Cartridge(prg))
    }

    fn byte(&self, addr: usize) -> u8 {
        self.0[addr - 0x8000]
    }

    fn indices(&self, id: u8) -> Result<(usize, usize)> {
        let class = usize::from(id >> 5);
        if class >= 4 {
            return Err(format!("invalid area ID {id}"));
        }
        let base = usize::from(self.byte(AREA_BASE + class));
        let end = if class == 3 {
            AREA_HI - AREA_LO
        } else {
            usize::from(self.byte(AREA_BASE + class + 1))
        };
        let idx = usize::from(id & 31);
        let enemy = usize::from(self.byte(ENEMY_BASE + class)) + idx;
        if base + idx >= end || base + idx >= AREA_HI - AREA_LO || enemy >= ENEMY_HI - ENEMY_LO {
            return Err(format!("area ID {id:#04x} outside pointer tables"));
        }
        Ok((base + idx, enemy))
    }

    fn pointer(&self, lo: usize, hi: usize, index: usize) -> Result<usize> {
        let addr = usize::from(u16::from_le_bytes([
            self.byte(lo + index),
            self.byte(hi + index),
        ]));
        if !(AREA_HI + (AREA_HI - AREA_LO)..LEVEL_DATA_END - 2).contains(&addr) {
            return Err(format!("invalid course data pointer {addr:#06x}"));
        }
        Ok(addr)
    }

    /// World N is worlds[N-1]. Pipe intro slots share the following stage number.
    pub fn catalog(&self) -> Result<Catalog> {
        let mut worlds = Vec::new();
        for world in 0..8 {
            let start = usize::from(self.byte(WORLD_OFFSETS + world));
            let end = if world == 7 {
                ENEMY_BASE - PROGRESSION
            } else {
                usize::from(self.byte(WORLD_OFFSETS + world + 1))
            };
            if start >= end || end > ENEMY_BASE - PROGRESSION {
                return Err("invalid world progression offsets".into());
            }
            let mut entries = Vec::new();
            let mut level = 1;
            for n in start..end {
                let raw_pointer = self.byte(PROGRESSION + n);
                let area = raw_pointer & 0x7f;
                let (idx, _) = self.indices(area)?;
                let header = self.byte(self.pointer(AREA_LO, AREA_HI, idx)?);
                let pipe_intro = (header >> 3) & 7 >= 6;
                entries.push(Entry {
                    level,
                    area,
                    raw_pointer,
                    pipe_intro,
                });
                if !pipe_intro {
                    level += 1;
                }
            }
            worlds.push(entries);
        }
        let areas = (0..128).filter(|id| self.indices(*id).is_ok()).collect();
        Ok(Catalog {
            schema_version: SCHEMA_VERSION,
            worlds,
            areas,
        })
    }

    /// Run one linear pass of the cartridge area renderer. Gameplay, including castle
    /// loopbacks and moving actors, stays represented by the source command streams.
    pub fn area(&self, id: u8, ctx: Context) -> Result<Area> {
        if !(1..=8).contains(&ctx.world) || !(1..=4).contains(&ctx.level) {
            return Err("world must be 1..8 and level 1..4".into());
        }
        let (ti, ei) = self.indices(id)?;
        let terrain_address = self.pointer(AREA_LO, AREA_HI, ti)?;
        let enemy_address = self.pointer(ENEMY_LO, ENEMY_HI, ei)?;
        let header = [self.byte(terrain_address), self.byte(terrain_address + 1)];
        let tail = |addr: usize| &self.0[addr - 0x8000..LEVEL_DATA_END - 0x8000];
        let terrain = terrain_commands(tail(terrain_address + 2), terrain_address + 2)?;
        let enemies = enemy_commands(tail(enemy_address), enemy_address)?;
        let mut cpu = CPU::new(Memory::new(), Ricoh2a03);
        cpu.registers.stack_pointer.0 = 0xff; // InitializeArea clears the bottom of the stack page.
        cpu.memory.set_bytes(0x8000, self.0);
        for (addr, value) in [
            (0x0750, id),
            (0x075f, ctx.world - 1),
            (0x075c, ctx.level - 1),
            (0x075d, ctx.hidden_one_up as u8),
            (0x076a, ctx.hard_mode as u8),
        ] {
            cpu.memory.set_byte(addr, value);
        }
        call(&mut cpu, 0x8fe4)?; // InitializeArea
        let timer_index = cpu.memory.get_byte(0x0715);
        let timer = (timer_index != 0)
            .then(|| u16::from(self.byte(0x912d + usize::from(timer_index))) * 100);
        let last_event = enemies.iter().map(|e| e.column).max().unwrap_or(0);
        let mut columns = Vec::new();
        loop {
            call(&mut cpu, 0x93fc)?; // AreaParserCore
            columns.push(std::array::from_fn(|i| {
                cpu.memory.get_byte(0x06a1 + i as u16)
            }));
            let consumed = usize::from(cpu.memory.get_byte(0x072c)) == terrain.len() * 2;
            let exhausted = (0x0730..0x0733).all(|addr| cpu.memory.get_byte(addr) & 128 != 0);
            if consumed && exhausted && columns.len() > last_event && columns.len() % 16 == 0 {
                break;
            }
            if columns.len() >= 4096 {
                return Err("area renderer exceeded its 8-bit page range".into());
            }
            call(&mut cpu, 0x92db)?; // IncrementColumnPos
        }
        Ok(Area {
            schema_version: SCHEMA_VERSION,
            id,
            context: ctx,
            environment: ["water", "ground", "underground", "castle"][usize::from(id >> 5)],
            terrain_address,
            enemy_address,
            header,
            timer,
            terrain,
            enemies,
            columns,
        })
    }
}

fn call(cpu: &mut CPU<Memory, Ricoh2a03>, addr: u16) -> Result<()> {
    const CALL_SITE: u16 = 0x7ff0;
    let [lo, hi] = addr.to_le_bytes();
    cpu.memory.set_bytes(CALL_SITE, &[0x20, lo, hi]); // JSR, with a real stack frame for RTS
    cpu.registers.program_counter = CALL_SITE;
    for _ in 0..40000 {
        if !cpu.single_step() {
            break;
        }
        if cpu.registers.program_counter == CALL_SITE + 3 {
            return Ok(());
        }
    }
    Err(format!("6502 routine {addr:#06x} failed to return"))
}

fn terrain_commands(bytes: &[u8], address: usize) -> Result<Vec<TerrainCommand>> {
    let mut records = Vec::new();
    let mut page = 0usize;
    for offset in (0..256).step_by(2) {
        let first = *bytes.get(offset).ok_or("missing terrain terminator")?;
        if first == 0xfd {
            return Ok(records);
        }
        let second = *bytes.get(offset + 1).ok_or("short terrain command")?;
        let row = first & 15;
        page += usize::from(second >> 7);
        let page_select = row == 13 && second & 0xc0 == 0;
        if page_select {
            page = usize::from(second & 31);
        }
        records.push(TerrainCommand {
            address: address + offset,
            column: page * 16 + usize::from(first >> 4),
            row,
            raw: [first, second],
            kind: terrain_kind(row, second),
        });
    }
    Err("terrain stream exceeds its 8-bit offset".into())
}

// DecodeAreaData dispatches on the row before interpreting the second byte.
// Retain both bytes even for known kinds (length, pipe direction and other operands).
fn terrain_kind(row: u8, operand: u8) -> &'static str {
    let group = usize::from((operand >> 4) & 7);
    let value = usize::from(operand & 15);
    match row {
        12 => [
            "pit",
            "pulley_rope",
            "high_bridge",
            "middle_bridge",
            "low_bridge",
            "water_pit",
            "high_question_row",
            "low_question_row",
        ][group],
        13 if operand & 0x40 == 0 => "page_control",
        13 => [
            "intro_pipe",
            "flagpole",
            "axe",
            "chain",
            "castle_bridge",
            "warp_zone_scroll_lock",
            "scroll_lock",
            "scroll_lock",
            "flying_cheep_frenzy",
            "bullet_or_swimming_frenzy",
            "stop_frenzy",
            "castle_loop",
        ]
        .get(usize::from(operand & 63))
        .copied()
        .unwrap_or("unknown"),
        14 => "change_area_attributes",
        15 => [
            "endless_rope",
            "balance_rope",
            "castle",
            "stairs",
            "side_exit_pipe",
            "flag_balls",
        ]
        .get(group)
        .copied()
        .unwrap_or("unknown"),
        _ if group == 0 => [
            "power_question",
            "coin_question",
            "hidden_coin",
            "hidden_one_up",
            "power_brick",
            "vine_brick",
            "star_brick",
            "multi_coin_brick",
            "one_up_brick",
            "water_pipe",
            "empty_block",
            "spring",
        ]
        .get(value)
        .copied()
        .unwrap_or("unknown"),
        _ if group == 7 && value & 8 != 0 => "enterable_pipe",
        _ => [
            "",
            "area_style_object",
            "brick_row",
            "solid_row",
            "coin_row",
            "brick_column",
            "solid_column",
            "pipe",
        ][group],
    }
}

fn enemy_commands(bytes: &[u8], address: usize) -> Result<Vec<EnemyCommand>> {
    let mut records = Vec::new();
    let mut offset = 0;
    let mut page = 0usize;
    let mut selected = false;
    while offset < 256 {
        let first = *bytes.get(offset).ok_or("missing enemy terminator")?;
        if first == 0xff {
            return Ok(records);
        }
        let second = *bytes.get(offset + 1).ok_or("short enemy command")?;
        if !selected && second & 128 != 0 {
            page += 1;
            selected = true;
        }
        let row = first & 15;
        let len = if row == 14 { 3 } else { 2 };
        let raw = bytes
            .get(offset..offset + len)
            .ok_or("short transition command")?;
        let event = if row == 15 && !selected {
            page = usize::from(second & 63);
            selected = true;
            Event::SelectPage { page: page as u8 }
        } else {
            selected = false;
            if row == 14 {
                Event::Transition {
                    area: second & 127,
                    world: (raw[2] >> 5) + 1,
                    entry_page: raw[2] & 31,
                }
            } else {
                Event::Spawn {
                    id: second & 63,
                    row,
                    hard_only: second & 64 != 0,
                }
            }
        };
        records.push(EnemyCommand {
            address: address + offset,
            column: page * 16 + usize::from(first >> 4),
            raw: raw.to_vec(),
            event,
        });
        offset += len;
    }
    Err("enemy stream exceeds its 8-bit offset".into())
}

#[cfg(test)]
mod tests;
