mod convert;

use clap::{Parser, Subcommand};
use mmk_formats::smm2::crypto;
use mmk_smb1_import::{Cartridge, Context};
use std::{
    error::Error,
    fs,
    io::{self, Write},
    path::PathBuf,
};

/// Inspect NES Super Mario Bros. level data or run the example SMM2 adaptation.
#[derive(Parser)]
struct Args {
    /// Local standalone NTSC World iNES image.
    rom: PathBuf,
    #[command(subcommand)]
    action: Action,
}

#[derive(Subcommand)]
enum Action {
    /// List all world progression entries and available area IDs as JSON.
    Catalog,
    /// Decode one area (decimal or 0x-prefixed ID) to JSON on stdout.
    Area {
        #[arg(value_parser=parse_id)]
        id: u8,
        #[arg(long, default_value_t = 1)]
        world: u8,
        #[arg(long, default_value_t = 1)]
        level: u8,
        /// Allow a conditional hidden 1-Up to render.
        #[arg(long)]
        hidden_one_up: bool,
        /// Select the game's primary hard mode.
        #[arg(long)]
        hard_mode: bool,
    },
    /// Example conversion of World 1-1 into New Super Mario Bros. U style.
    ExportOneOne {
        /// New .bin (direct boot) or .bcd (encrypted) file.
        output: PathBuf,
        /// Local course key table for .bcd.
        #[arg(long)]
        keys: Option<PathBuf>,
    },
}

fn parse_id(s: &str) -> Result<u8, String> {
    match s.strip_prefix("0x") {
        Some(hex) => u8::from_str_radix(hex, 16),
        None => s.parse(),
    }
    .map_err(|e| e.to_string())
}

fn main() -> Result<(), Box<dyn Error>> {
    let args = Args::parse();
    let image = fs::read(args.rom)?;
    let rom = Cartridge::from_ines(&image)?;
    let mut out = io::BufWriter::new(io::stdout().lock());
    match args.action {
        Action::Catalog => serde_json::to_writer(&mut out, &rom.catalog()?)?,
        Action::Area {
            id,
            world,
            level,
            hidden_one_up,
            hard_mode,
        } => serde_json::to_writer(
            &mut out,
            &rom.area(
                id,
                Context {
                    world,
                    level,
                    hidden_one_up,
                    hard_mode,
                },
            )?,
        )?,
        Action::ExportOneOne { output, keys } => return export(&rom, output, keys),
    }
    writeln!(out)?;
    out.flush()?;
    Ok(())
}

fn export(rom: &Cartridge, output: PathBuf, keys: Option<PathBuf>) -> Result<(), Box<dyn Error>> {
    let table = match (output.extension().and_then(|s| s.to_str()), keys) {
        (Some("bin"), None) => None,
        (Some("bcd"), Some(path)) => Some(crypto::table_from_bytes(&fs::read(path)?)?),
        (Some("bcd"), None) => return Err(".bcd export requires --keys".into()),
        _ => return Err("use .bin for direct boot or .bcd with --keys".into()),
    };

    let course = convert::world_one_one(rom)?;
    let body = course.to_bytes()?;
    let mut header = crypto::default_header();
    header[8..12].copy_from_slice(&crc32fast::hash(&body).to_le_bytes());
    let bytes = if let Some(table) = table {
        let mut iv = [0; 16];
        getrandom::fill(&mut iv)?;
        let state = [
            getrandom::u32()?,
            getrandom::u32()?,
            getrandom::u32()?,
            getrandom::u32()?,
        ];
        crypto::encrypt_bcd(&body, &table, header, iv, state)?
    } else {
        [header.as_slice(), &body].concat()
    };
    let mut file = fs::File::create_new(&output)?;
    if let Err(err) = file.write_all(&bytes).and_then(|()| file.sync_all()) {
        drop(file);
        fs::remove_file(&output)?;
        return Err(err.into());
    }
    Ok(())
}
