//! The optional offline course pack (0.7.20; the contract is `recomp/docs/course-supply.md`,
//! "I3"), built on the player's own device from Hugging Face's public copy of TheGreatRambler's
//! `mm2_level` dataset (26.6M Course World courses up to February 2022, CC BY-NC-SA 4.0): nothing
//! is hosted by the project (OWNER_DECISIONS 1). The dataset viewer API (`/filter`, pages of at most
//! 100 rows with the course data as base64 zlib) is read one request at a time, at least
//! [`MIN_INTERVAL_S`] apart, with no token; each page that is kept becomes one piece file.
//!
//! On disk, in the pack's folder (`coursepack/` in the data folder):
//! - `pack.json`: the plan (seed, size, the bands' totals, every page asked for and whether it is
//!   done) and the attribution; written again after each piece.
//! - `pieces/pNNNN.mmkp`: one piece per page ([`write_piece`]): `"MMKP"`, u32 version, u32 count,
//!   u32 index length, the index (JSON: the records in TGRCode's shape, each with the offset,
//!   length and CRC-32 of its course), then the courses as the dataset has them (zlib streams of
//!   the plain 0x5BFC0-byte body). Written as `.part`, then renamed: a piece there is whole.
//! - `played.u32`: the data IDs of the pack's courses dealt so far (little-endian u32s, appended).
//!
//! The hub deals a pack course by importing it into its cache when it is about to be dealt
//! ([`Archive`], an upstream source); the pack itself is never imported whole.
//!
//! WP0 skeleton: the constants, the URLs and the types are the contract; the rest are stubs (WP3
//! fills them in), and the `#[ignore]`d tests say what they must do.

use std::path::{Path, PathBuf};

use mmk_modes::endless::Difficulty;
use serde_json::{Value, json};

use crate::upstream::{Source, SourceError};
use mmk_modes::supply::PackUse;

pub const MAGIC: [u8; 4] = *b"MMKP";
pub const VERSION: u32 = 1;
/// The courses: the dataset, pinned to its last revision (it will not change: its card says so).
pub const DATASET: &str = "TheGreatRambler/mm2_level";
pub const REVISION: &str = "c53dad48e14e0df066905a4e4bd5893b9e790e49";
/// The makers' names (joined by `uploader_pid`).
pub const USERS: &str = "TheGreatRambler/mm2_user";
/// Hugging Face's dataset viewer API.
pub const VIEWER: &str = "https://datasets-server.huggingface.co";
pub const LICENSE: &str = "CC BY-NC-SA 4.0";
/// Shown in the app (ABOUT THESE COURSES, the notices) and kept in `pack.json`.
pub const ATTRIBUTION: &str = "Courses made by Super Mario Maker 2 players, archived from Nintendo's Course World \
    up to February 2022 by TheGreatRambler (huggingface.co/datasets/TheGreatRambler/mm2_level, with maker names \
    from TheGreatRambler/mm2_user), licensed CC BY-NC-SA 4.0 (creativecommons.org/licenses/by-nc-sa/4.0). This \
    app downloads a selection to your device and repacks it; not for sale.";
/// Rows per request (the viewer's most: `length` over 100 is refused, HTTP 422).
pub const PAGE: u64 = 100;
/// Seconds from one request's start to the next's, at least.
pub const MIN_INTERVAL_S: u64 = 3;
/// One request's limit (a new `/filter` query took up to 22 s, 2026-12-08).
pub const TIMEOUT_S: u64 = 60;
pub const USER_AGENT: &str = "SMM2Recomp (course pack; +https://github.com/smm2recomp/smm2recomp)";
/// Asked of every row (the viewer's `where`; it can't compare two columns, so likes >= boos is
/// checked here: [`keep`]).
pub const QUALITY: &str = "\"attempts\">=20 AND \"plays\">=20";
/// Tags never kept: Auto Mario (5), Music (9), Art (10).
pub const SKIP_TAGS: [u64; 3] = [5, 9, 10];
/// Makers looked up per `mm2_user` request (an OR of their `pid`s).
pub const PIDS_PER_LOOKUP: usize = 40;
/// Bytes on disk per course, estimated before a pack has measured its own (course-supply.md I3).
pub const BYTES_PER_COURSE_EST: u64 = 2900;

/// A clear-rate band (percent): the edges of both rulesets' bands together (SMM2's Endless 34 /
/// 12 / 3, SMM1's fail-rate bands 66 / 26 / 5 / 4), so one pack serves both.
#[derive(Clone, Copy, Debug)]
pub struct Band {
    pub name: &'static str,
    pub clause: &'static str,
}

pub const BANDS: [Band; 7] = [
    Band {
        name: "66-100",
        clause: "\"clear_rate\">=66",
    },
    Band {
        name: "34-66",
        clause: "\"clear_rate\">=34 AND \"clear_rate\"<66",
    },
    Band {
        name: "26-34",
        clause: "\"clear_rate\">=26 AND \"clear_rate\"<34",
    },
    Band {
        name: "12-26",
        clause: "\"clear_rate\">=12 AND \"clear_rate\"<26",
    },
    Band {
        name: "5-12",
        clause: "\"clear_rate\">=5 AND \"clear_rate\"<12",
    },
    Band {
        name: "3-5",
        clause: "\"clear_rate\">=3 AND \"clear_rate\"<5",
    },
    Band {
        name: "0-3",
        clause: "\"clear_rate\"<3",
    },
];
/// One page of castle courses (`"theme"=2`: 100 Mario's last course) per this many courses of a
/// band.
pub const CASTLE_EVERY: u32 = 1000;

fn enc(s: &str) -> String {
    let mut out = String::with_capacity(s.len() * 3);
    for b in s.bytes() {
        if b.is_ascii_alphanumeric() || b"-_.~".contains(&b) {
            out.push(b as char);
        } else {
            out.push_str(&format!("%{b:02X}"));
        }
    }
    out
}

/// The `/filter` request for a page of a band (castles only, or not) at `offset`.
pub fn filter_url(band: usize, castle: bool, offset: u64) -> String {
    let mut w = format!("{} AND {}", QUALITY, BANDS[band].clause);
    if castle {
        w.push_str(" AND \"theme\"=2");
    }
    format!(
        "{VIEWER}/filter?dataset={}&config=default&split=train&where={}&offset={offset}&length={PAGE}",
        enc(DATASET),
        enc(&w)
    )
}

/// The `/filter` request for one band's total (`num_rows_total`, a page of one row).
pub fn total_url(band: usize, castle: bool) -> String {
    filter_url(band, castle, 0).replace(&format!("&length={PAGE}"), "&length=1")
}

/// The `/rows` request at `offset` (the fallback: the whole dataset, no filter: [`keep`] does it all).
pub fn rows_url(offset: u64) -> String {
    format!(
        "{VIEWER}/rows?dataset={}&config=default&split=train&offset={offset}&length={PAGE}",
        enc(DATASET)
    )
}

/// The `mm2_user` request for some makers (`pid`s as the dataset gives them, decimal strings).
pub fn users_url(pids: &[&str]) -> String {
    let w = pids
        .iter()
        .map(|p| format!("\"pid\"='{}'", p.replace('\'', "''")))
        .collect::<Vec<_>>()
        .join(" OR ");
    format!(
        "{VIEWER}/filter?dataset={}&config=default&split=train&where={}&offset=0&length={PAGE}",
        enc(USERS),
        enc(&w)
    )
}

/// The pack's state (`GET /api/pack` `state`; the numbers are the C side's `EMBED_PACK_*`).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PackState {
    None = 0,
    Planned = 1,
    Downloading = 2,
    Paused = 3,
    Ready = 4,
    Error = 5,
    Missing = 6,
}

impl PackState {
    pub fn name(self) -> &'static str {
        match self {
            PackState::None => "none",
            PackState::Planned => "planned",
            PackState::Downloading => "downloading",
            PackState::Paused => "paused",
            PackState::Ready => "ready",
            PackState::Error => "error",
            PackState::Missing => "missing",
        }
    }
}

/// `GET /api/pack`, `mmk_pack_status`.
#[derive(Clone, Debug)]
pub struct PackStatus {
    pub state: PackState,
    pub have: u32,
    pub want: u32,
    pub played: u32,
    pub bytes: u64,
    pub total_est: u64,
    pub pack_use: PackUse,
    pub error: String,
}

impl PackStatus {
    pub fn to_json(&self) -> Value {
        json!({
            "state": self.state.name(), "have": self.have, "want": self.want, "played": self.played,
            "bytes": self.bytes, "total_est": self.total_est,
            "use": match self.pack_use { PackUse::Fallback => "fallback", PackUse::Never => "never" },
            "error": self.error, "license": LICENSE, "attribution": ATTRIBUTION,
        })
    }
}

/// One page of the plan.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PlannedPage {
    pub band: u8,
    pub castle: bool,
    pub offset: u64,
    /// Its piece is there (`pieces/<piece>`).
    pub done: bool,
    pub piece: String,
    /// Rows the page had, rows kept.
    pub seen: u32,
    pub kept: u32,
}

/// What to fetch for a pack of `want` courses (`pack.json`).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Plan {
    pub seed: u64,
    pub want: u32,
    /// `num_rows_total` per band (the castle pages' after them), asked for once.
    pub totals: Vec<u64>,
    pub pages: Vec<PlannedPage>,
}

/// The plan for `want` courses: each band's share (want / 7, more pages than that as rows are
/// dropped by [`keep`]), plus a castle page per [`CASTLE_EVERY`]; the pages' offsets a seeded
/// permutation of the band's pages (`seed`: chosen once per device, kept in `pack.json`). A
/// larger `want` keeps every page of the smaller plan and adds to it (so a bigger size downloads
/// only the difference, and a smaller one drops pages from the end).
pub fn plan(_want: u32, _seed: u64, _totals: &[u64]) -> Plan {
    Plan::default() // (TODO WP3)
}

/// A row of the dataset (as the viewer gives it) is kept: likes >= boos, no tag in
/// [`SKIP_TAGS`], no word of the word list in its name or description, `level_data` inflates to
/// exactly 0x5BFC0 bytes (the course parses: checked when the piece is written).
pub fn keep(_row: &Value) -> bool {
    false // (TODO WP3)
}

#[derive(Debug, PartialEq, Eq)]
pub enum PackError {
    /// Not a piece, or a damaged one: refused whole.
    Corrupt(String),
    Io(String),
    NotImplemented,
}

/// A piece file from records in TGRCode's shape (`course_id`, `data_id`, `name`, `description`,
/// `uploader{name, code}`, `game_style`, `theme`, `uploaded`, `plays`, `clears`, `attempts`,
/// `likes`, `boos`, `difficulty`, `tags`) and each one's course as the dataset has it (zlib).
pub fn write_piece(_courses: &[(Value, Vec<u8>)]) -> Vec<u8> {
    Vec::new() // (TODO WP3)
}

/// A piece's records, each with where its course is in `bytes` (checked: the header, the index,
/// every offset and length; the CRC-32 when the course is read).
pub fn read_piece(_bytes: &[u8]) -> Result<Vec<(Value, std::ops::Range<usize>)>, PackError> {
    Err(PackError::NotImplemented) // (TODO WP3)
}

/// Fetching over HTTP for the downloader (a trait so the tests can stand in for Hugging Face):
/// the status, the body and a Retry-After.
pub trait Http: Send {
    fn get(&mut self, url: &str) -> Result<(u16, Vec<u8>, Option<u64>), String>;
}

/// The pack in its folder: its status, size, download and deletion. One per hub.
pub struct Pack {
    pub dir: PathBuf,
}

impl Pack {
    pub fn open(dir: &Path) -> Pack {
        Pack {
            dir: dir.to_path_buf(),
        } // (TODO WP3: pack.json, pieces, played.u32; stray .part files removed)
    }

    pub fn status(&self) -> PackStatus {
        PackStatus {
            state: PackState::None,
            have: 0,
            want: 0,
            played: 0,
            bytes: 0,
            total_est: 0,
            pack_use: PackUse::Fallback,
            error: String::new(),
        } // (TODO WP3)
    }

    /// The size (0: none: the pieces deleted) and the use, kept in `pack.json`.
    pub fn configure(&self, _courses: u32, _pack_use: PackUse) -> Result<(), PackError> {
        Err(PackError::NotImplemented) // (TODO WP3)
    }

    /// Start or go on with the download on its own thread (`start`), or pause it.
    pub fn download(&self, _start: bool, _http: Box<dyn Http>) -> Result<(), PackError> {
        Err(PackError::NotImplemented) // (TODO WP3)
    }

    /// Delete it all; `keep(code)`: a cached copy of a pack course that stays (in a run's queue).
    pub fn delete(&self, _keep: &dyn Fn(&str) -> bool) -> Result<(), PackError> {
        Err(PackError::NotImplemented) // (TODO WP3)
    }
}

/// The pack as an upstream source of the hub: `endless(d, count)` gives records of courses of
/// difficulty `d` not dealt yet (in the 100 Mario bands, or SMM2's, as the hub asks: the records
/// carry their clears and attempts), `course(code)` the plain body.
pub struct Archive {
    pub dir: PathBuf,
}

impl Source for Archive {
    fn endless(&mut self, _d: Difficulty, _count: usize) -> Result<Vec<Value>, SourceError> {
        Err(SourceError::Failed(
            "the course pack is not done yet".into(),
        )) // (TODO WP3)
    }

    fn course(&mut self, _code: &str) -> Result<Vec<u8>, SourceError> {
        Err(SourceError::Failed(
            "the course pack is not done yet".into(),
        )) // (TODO WP3)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn urls_as_measured() {
        let u = filter_url(6, true, 1200);
        assert!(u.starts_with(
            "https://datasets-server.huggingface.co/filter?dataset=TheGreatRambler%2Fmm2_level&"
        ));
        assert!(u.contains("%22attempts%22%3E%3D20%20AND%20%22plays%22%3E%3D20"));
        assert!(u.contains("%22clear_rate%22%3C3%20AND%20%22theme%22%3D2"));
        assert!(u.ends_with("&offset=1200&length=100"));
        assert!(total_url(0, false).ends_with("&offset=0&length=1"));
        assert!(rows_url(5).ends_with("&offset=5&length=100"));
        let u = users_url(&["17312866075761392174", "5218390885570355093"]);
        assert!(u.contains("TheGreatRambler%2Fmm2_user"));
        assert!(u.contains("%22pid%22%3D%2717312866075761392174%27%20OR%20%22pid%22"));
    }

    #[test]
    #[ignore = "WP3: plan"]
    fn plan_is_seeded_shared_out_and_grows_by_its_end() {
        let totals = [
            94_145, 229_074, 87_251, 202_305, 174_254, 60_419, 141_247, 27_904,
        ];
        let a = plan(10_000, 7, &totals);
        assert_eq!(a, plan(10_000, 7, &totals), "the same seed: the same plan");
        assert_ne!(a.pages, plan(10_000, 8, &totals).pages);
        for b in 0..7u8 {
            assert!(a.pages.iter().filter(|p| p.band == b && !p.castle).count() >= 15);
            assert!(a.pages.iter().any(|p| p.band == b && p.castle));
        }
        assert!(a.pages.iter().all(|p| p.offset % PAGE == 0));
        let bigger = plan(25_000, 7, &totals);
        assert_eq!(&bigger.pages[..a.pages.len()], &a.pages[..]);
    }

    #[test]
    #[ignore = "WP3: the row filter"]
    fn keep_drops_disliked_tagged_and_broken_rows() {
        // (zlib of 0x5BFC0 zero bytes, base64: the size the game's course body has)
        let body = format!("eNrtwTEBAAAAwqD1T20KP6{}D4GwAsAAQ==", "A".repeat(487));
        let ok = json!({"likes": 5, "boos": 2, "tag1": 3, "tag2": 8, "name": "A", "description": "",
                        "level_data": body});
        assert!(keep(&ok));
        let mut v = ok.clone();
        v["level_data"] = json!("eJwDAAAAAAE=");
        assert!(!keep(&v), "level_data must inflate to 0x5BFC0 bytes");
        let mut v = ok.clone();
        v["boos"] = json!(9);
        assert!(!keep(&v));
        let mut v = ok.clone();
        v["tag2"] = json!(9);
        assert!(!keep(&v));
    }

    #[test]
    #[ignore = "WP3: pieces"]
    fn pieces_round_trip_and_damage_is_refused() {
        let rec = json!({"course_id": "4RFXV8WCG", "data_id": 3_000_004, "name": "A"});
        let bytes = write_piece(&[(rec.clone(), vec![1, 2, 3])]);
        assert_eq!(&bytes[..4], b"MMKP");
        let back = read_piece(&bytes).unwrap();
        assert_eq!(back.len(), 1);
        assert_eq!(back[0].0["data_id"], 3_000_004);
        assert_eq!(&bytes[back[0].1.clone()], &[1, 2, 3]);
        assert!(matches!(
            read_piece(&bytes[..bytes.len() - 1]),
            Err(PackError::Corrupt(_))
        ));
        let mut bad = bytes.clone();
        bad[0] = b'X';
        assert!(matches!(read_piece(&bad), Err(PackError::Corrupt(_))));
    }

    #[test]
    #[ignore = "WP3: status"]
    fn a_new_folder_has_no_pack() {
        let dir = std::env::temp_dir().join(format!("mmk-pack-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let p = Pack::open(&dir);
        assert_eq!(p.status().state, PackState::None);
        p.configure(1000, PackUse::Fallback).unwrap();
        assert_eq!(p.status().state, PackState::Planned);
        assert_eq!(p.status().want, 1000);
        let _ = std::fs::remove_dir_all(&dir);
    }
}
