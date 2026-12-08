//! The optional offline course pack (0.7.20; the contract is `recomp/docs/course-supply.md`,
//! "I3"), built on the player's own device from Hugging Face's public copy of TheGreatRambler's
//! `mm2_level` dataset (26.6M Course World courses up to February 2022, CC BY-NC-SA 4.0): nothing
//! is hosted by the project (OWNER_DECISIONS 1). The dataset viewer API is read one request at a
//! time, at least [`MIN_INTERVAL_S`] apart, with no token; each page that is kept becomes one
//! piece file.
//!
//! Where the courses come from (the owner's resolution of 2026-12-08: mix the years): `/rows` pages
//! at seeded random offsets over the whole dataset (2019 to 2022; every check made here), and
//! `/filter` pages per clear-rate band where they help: `/filter` only indexes the dataset's first
//! 1.2M rows (ten days of 2019), but it is the only way to the scarce bands (3-5 % is about one
//! row in sixty) and to castle courses in a band without reading thousands of rows. The plan
//! ([`plan`]) is made of units of [`UNIT`] courses: [`ROWS_PER_UNIT`] `/rows` pages, then
//! [`FILTER_PER_UNIT`] `/filter` pages per band, then one castle page per band; a page whose
//! band (or, for `/rows`, every band) already has its share is skipped without a request, so the
//! `/filter` pages only fill what the years-mixed `/rows` pages left short.
//!
//! On disk, in the pack's folder (`coursepack/` in the data folder):
//! - `pack.json`: the plan (seed, size, the bands' totals, every page asked for and whether it is
//!   done) and the attribution; written again (`.part` + rename) after each piece.
//! - `pieces/<page>.mmkp`: one piece per page ([`write_piece`]): `"MMKP"`, u32 version, u32 count,
//!   u32 index length, the index (JSON: the records in TGRCode's shape, each with the offset,
//!   length and CRC-32 of its course), then the courses as the dataset has them (zlib streams of
//!   the plain 0x5BFC0-byte body). Written as `.part`, then renamed: a piece there is whole.
//! - `played.u32`: the data IDs of the pack's courses dealt so far (little-endian u32s, appended).
//!
//! The hub deals a pack course by importing it into its cache when it is about to be dealt
//! ([`Archive`], an upstream source); the pack itself is never imported whole. The hub starts the
//! pack with [`start`]; its routes (`/api/pack`, [`route`]) and the C API (`mmk_pack_*`) find it
//! with [`of`] / [`current`].

use std::collections::{HashMap, HashSet};
use std::fs;
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, Weak};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use mmk_formats::course_id::{smm2_code_to_data_id, smm2_data_id_to_code};
use mmk_formats::smm2::{COURSE_SIZE, Course};
use mmk_modes::endless::Difficulty;
use serde_json::{Value, json};

use crate::Store;
use crate::superworlds::base64_decode;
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
/// Seconds from one request's start to the next's, at least (the owner's pace of 2026-12-08: at
/// most one call per 2 s per device, far below the Hub's anonymous 500 calls per 5 minutes).
pub const MIN_INTERVAL_S: u64 = 2;
/// One request's limit (a new `/filter` query took up to 22 s, 2026-12-08).
pub const TIMEOUT_S: u64 = 60;
pub const USER_AGENT: &str = "SMM2Recomp (course pack; +https://github.com/smm2recomp/smm2recomp)";
/// Asked of every row (the viewer's `where`; it can't compare two columns, so likes >= boos is
/// checked here: [`keep`]). `/rows` pages are checked for it here ([`rated`]).
pub const QUALITY: &str = "\"attempts\">=20 AND \"plays\">=20";
/// Tags never kept: Auto Mario (5), Music (9), Art (10).
pub const SKIP_TAGS: [u64; 3] = [5, 9, 10];
/// Makers looked up per `mm2_user` request (an OR of their `pid`s).
pub const PIDS_PER_LOOKUP: usize = 40;
/// Bytes on disk per course, estimated before a pack has measured its own: measured on a real pack
/// of 203 courses on 2026-12-08, 5,095 bytes each (4,726 of zlib course, the median 3,029, plus
/// 367 of index: the rated courses kept are bigger than the dataset's average; course-supply.md I3
/// guessed 2,900).
pub const BYTES_PER_COURSE_EST: u64 = 5100;
/// Rows in the dataset (`/rows` `num_rows_total`, 2026-12-08; the revision is pinned).
pub const ROWS_TOTAL: u64 = 26_609_725;
/// The plan's unit: its pages are planned for this many courses at a time (a bigger size adds
/// units, a smaller one drops them from the end).
pub const UNIT: u32 = 1000;
/// `/rows` pages per unit (about 35 rows of a page of 100 pass every check, all years mixed).
pub const ROWS_PER_UNIT: u32 = 8;
/// `/filter` pages per band per unit (about 70 of 100 pass; skipped once the band has its share).
pub const FILTER_PER_UNIT: u32 = 3;
/// The 100 Mario difficulty each band's courses are dealt on (fail rates, [`difficulty_of`]):
/// 66-100 Easy, 34-66 and 26-34 Normal, 12-26 and 5-12 Expert, 3-5 and 0-3 Super Expert.
pub const BAND_DIFFICULTY: [Difficulty; 7] = [
    Difficulty::Easy,
    Difficulty::Normal,
    Difficulty::Normal,
    Difficulty::Expert,
    Difficulty::Expert,
    Difficulty::SuperExpert,
    Difficulty::SuperExpert,
];
/// Castles (100 Mario's last course of a run, `"theme"=2`) wanted beyond one per run of the band's
/// difficulty, percent (a run whose clears are short, or a batch that holds no run's end, still
/// takes one; castles are plentiful in the dataset: 27,904 in the 0-3 band alone).
pub const CASTLE_MARGIN_PCT: u32 = 50;
/// `PlannedPage::band` of a `/rows` page (every band).
pub const ROWS_BAND: u8 = u8::MAX;

/// A clear-rate band (percent): the edges of both rulesets' bands together (SMM2's Endless 34 /
/// 12 / 3, SMM1's fail-rate bands 66 / 26 / 5 / 4), so one pack serves both.
#[derive(Clone, Copy, Debug)]
pub struct Band {
    pub name: &'static str,
    pub clause: &'static str,
    /// The band's lowest clear rate (percent).
    pub min: f64,
}

pub const BANDS: [Band; 7] = [
    Band {
        name: "66-100",
        clause: "\"clear_rate\">=66",
        min: 66.0,
    },
    Band {
        name: "34-66",
        clause: "\"clear_rate\">=34 AND \"clear_rate\"<66",
        min: 34.0,
    },
    Band {
        name: "26-34",
        clause: "\"clear_rate\">=26 AND \"clear_rate\"<34",
        min: 26.0,
    },
    Band {
        name: "12-26",
        clause: "\"clear_rate\">=12 AND \"clear_rate\"<26",
        min: 12.0,
    },
    Band {
        name: "5-12",
        clause: "\"clear_rate\">=5 AND \"clear_rate\"<12",
        min: 5.0,
    },
    Band {
        name: "3-5",
        clause: "\"clear_rate\">=3 AND \"clear_rate\"<5",
        min: 3.0,
    },
    Band {
        name: "0-3",
        clause: "\"clear_rate\"<3",
        min: 0.0,
    },
];
/// One page of castle courses (`"theme"=2`: 100 Mario's last course) per this many courses of a
/// band, at least (the plan has one per band per unit; it is skipped while the band has its
/// castles, `castle_target`).
pub const CASTLE_EVERY: u32 = 1000;

/// The band of a clear rate (percent).
pub fn band_of(rate: f64) -> u8 {
    BANDS.iter().position(|b| rate >= b.min).unwrap_or(6) as u8
}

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
    filter_url_at(VIEWER, band, castle, offset, PAGE)
}

fn filter_url_at(base: &str, band: usize, castle: bool, offset: u64, length: u64) -> String {
    let mut w = format!("{} AND {}", QUALITY, BANDS[band].clause);
    if castle {
        w.push_str(" AND \"theme\"=2");
    }
    format!(
        "{base}/filter?dataset={}&config=default&split=train&where={}&offset={offset}&length={length}",
        enc(DATASET),
        enc(&w)
    )
}

/// The `/filter` request for one band's total (`num_rows_total`, a page of one row).
pub fn total_url(band: usize, castle: bool) -> String {
    filter_url_at(VIEWER, band, castle, 0, 1)
}

/// The `/rows` request at `offset` (the whole dataset, no filter: [`rated`] and [`keep`] do it all).
pub fn rows_url(offset: u64) -> String {
    rows_url_at(VIEWER, offset)
}

fn rows_url_at(base: &str, offset: u64) -> String {
    format!(
        "{base}/rows?dataset={}&config=default&split=train&offset={offset}&length={PAGE}",
        enc(DATASET)
    )
}

/// The `mm2_user` request for some makers (`pid`s as the dataset gives them, decimal strings).
pub fn users_url(pids: &[&str]) -> String {
    users_url_at(VIEWER, pids)
}

fn users_url_at(base: &str, pids: &[&str]) -> String {
    let w = pids
        .iter()
        .map(|p| format!("\"pid\"='{}'", p.replace('\'', "''")))
        .collect::<Vec<_>>()
        .join(" OR ");
    format!(
        "{base}/filter?dataset={}&config=default&split=train&where={}&offset=0&length={PAGE}",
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
            "use": use_name(self.pack_use),
            "error": self.error, "license": LICENSE, "attribution": ATTRIBUTION,
        })
    }
}

fn use_name(u: PackUse) -> &'static str {
    match u {
        PackUse::Fallback => "fallback",
        PackUse::Never => "never",
    }
}

/// `course_pack_use=`'s values (`"fallback"`, `"never"`).
pub fn use_from_name(s: &str) -> Option<PackUse> {
    match s {
        "fallback" => Some(PackUse::Fallback),
        "never" => Some(PackUse::Never),
        _ => None,
    }
}

/// What a page asks for.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PageKind {
    /// `/rows` at `offset` (every band, every year).
    Rows,
    /// `/filter`: quality courses of `band`.
    Filter,
    /// `/filter`: quality castle courses of `band`.
    Castle,
}

/// One page of the plan.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PlannedPage {
    /// [`ROWS_BAND`] for a `/rows` page.
    pub band: u8,
    pub castle: bool,
    pub offset: u64,
    /// Its piece is there (`pieces/<piece>`), or it was skipped (`piece` empty).
    pub done: bool,
    pub piece: String,
    /// Rows the page had, rows kept.
    pub seen: u32,
    pub kept: u32,
    /// The plan's unit it belongs to (its band's share is counted up to this unit's end).
    pub unit: u32,
}

impl PlannedPage {
    pub fn kind(&self) -> PageKind {
        if self.band == ROWS_BAND {
            PageKind::Rows
        } else if self.castle {
            PageKind::Castle
        } else {
            PageKind::Filter
        }
    }

    /// The piece file's name (unique in a plan: offsets are distinct within a band's pages).
    fn piece_name(&self) -> String {
        match self.kind() {
            PageKind::Rows => format!("r-{}.mmkp", self.offset),
            PageKind::Filter => format!("f{}-{}.mmkp", self.band, self.offset),
            PageKind::Castle => format!("c{}-{}.mmkp", self.band, self.offset),
        }
    }

    fn to_json(&self) -> Value {
        json!({"band": self.band, "castle": self.castle, "offset": self.offset, "done": self.done,
               "piece": self.piece, "seen": self.seen, "kept": self.kept, "unit": self.unit})
    }

    fn from_json(v: &Value) -> Option<PlannedPage> {
        Some(PlannedPage {
            band: v["band"].as_u64()? as u8,
            castle: v["castle"].as_bool().unwrap_or(false),
            offset: v["offset"].as_u64()?,
            done: v["done"].as_bool().unwrap_or(false),
            piece: v["piece"].as_str().unwrap_or_default().to_string(),
            seen: v["seen"].as_u64().unwrap_or(0) as u32,
            kept: v["kept"].as_u64().unwrap_or(0) as u32,
            unit: v["unit"].as_u64().unwrap_or(0) as u32,
        })
    }
}

/// What to fetch for a pack of `want` courses (`pack.json`).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Plan {
    pub seed: u64,
    pub want: u32,
    /// `num_rows_total` per band (`/filter`), then per band of its castles, then the dataset's
    /// rows ([`ROWS_TOTAL`]); asked for once. A plan made from fewer guesses the rest.
    pub totals: Vec<u64>,
    pub pages: Vec<PlannedPage>,
}

/// SplitMix64: the plan's and the pick's numbers.
fn mix(mut z: u64) -> u64 {
    z = z.wrapping_add(0x9E37_79B9_7F4A_7C15);
    z = (z ^ (z >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
    z = (z ^ (z >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
    z ^ (z >> 31)
}

fn gcd(mut a: u64, mut b: u64) -> u64 {
    while b != 0 {
        (a, b) = (b, a % b);
    }
    a
}

/// The `j`-th of `n` pages in a seeded order (an affine permutation of 0..n: no page twice);
/// None past the last.
fn permuted(j: u64, n: u64, seed: u64, salt: u64) -> Option<u64> {
    if j >= n {
        return None;
    }
    let h = mix(seed ^ mix(salt));
    let mut a = (h % n).max(1);
    while gcd(a, n) != 1 {
        a = a % n + 1;
    }
    let c = mix(h) % n;
    Some(((a as u128 * j as u128 + c as u128) % n as u128) as u64)
}

/// A band's courses (or castles) in the dataset's viewer index, from the totals (a missing castle
/// total: an eighth of the band's).
fn total_of(totals: &[u64], band: usize, castle: bool) -> u64 {
    if castle {
        totals
            .get(7 + band)
            .copied()
            .unwrap_or_else(|| totals.get(band).copied().unwrap_or(0) / 8)
    } else {
        totals.get(band).copied().unwrap_or(0)
    }
}

/// The plan for `want` courses: per unit of [`UNIT`], [`ROWS_PER_UNIT`] `/rows` pages, then
/// [`FILTER_PER_UNIT`] `/filter` pages of each band, then a castle page of each band; each kind's
/// offsets a seeded permutation of its pages (`seed`: chosen once per device, kept in
/// `pack.json`). A larger `want` keeps every page of the smaller plan and adds to it (so a bigger
/// size downloads only the difference, and a smaller one drops pages from the end).
pub fn plan(want: u32, seed: u64, totals: &[u64]) -> Plan {
    let units = want.div_ceil(UNIT);
    let rows_total = totals.get(14).copied().unwrap_or(ROWS_TOTAL);
    let mut pages = Vec::new();
    let page = |band: u8, castle: bool, offset: u64, unit: u32| PlannedPage {
        band,
        castle,
        offset: offset * PAGE,
        done: false,
        piece: String::new(),
        seen: 0,
        kept: 0,
        unit,
    };
    for k in 0..units {
        for r in 0..ROWS_PER_UNIT {
            let j = (k * ROWS_PER_UNIT + r) as u64;
            if let Some(o) = permuted(j, rows_total / PAGE, seed, 99) {
                pages.push(page(ROWS_BAND, false, o, k));
            }
        }
        for i in 0..FILTER_PER_UNIT {
            for b in 0..7 {
                let j = (k * FILTER_PER_UNIT + i) as u64;
                let n = total_of(totals, b, false).div_ceil(PAGE);
                if let Some(o) = permuted(j, n, seed, b as u64) {
                    pages.push(page(b as u8, false, o, k));
                }
            }
        }
        for b in 0..7 {
            let n = total_of(totals, b, true).div_ceil(PAGE);
            if let Some(o) = permuted(k as u64, n, seed, 16 + b as u64) {
                pages.push(page(b as u8, true, o, k));
            }
        }
    }
    Plan {
        seed,
        want,
        totals: totals.to_vec(),
        pages,
    }
}

/// A band's share of `n` courses (the first bands take the remainder).
fn share(n: u32, band: usize) -> u32 {
    n / 7 + u32::from((band as u32) < n % 7)
}

/// A band's courses wanted by the end of unit `unit` of a pack of `want`.
fn band_target(want: u32, unit: u32, band: usize) -> u32 {
    share(want.min((unit + 1).saturating_mul(UNIT)), band)
}

/// 100 Mario's run length on a band's difficulty (Easy 8, Normal and Expert 16, Super Expert 6).
fn run_of(band: usize) -> u32 {
    mmk_modes::hundred::Difficulty::ALL[BAND_DIFFICULTY[band].index()].run_length() as u32
}

/// A band's castles wanted by then: one per run of its courses, plus [`CASTLE_MARGIN_PCT`].
fn castle_target(want: u32, unit: u32, band: usize) -> u32 {
    (band_target(want, unit, band) * (100 + CASTLE_MARGIN_PCT)).div_ceil(100 * run_of(band))
}

/// Words never kept in a course's name or description (a safety net: Nintendo's own filter ran
/// on upload; the dataset's card warns that some got through). Matched as whole words, lower case.
const WORDS: [&str; 24] = [
    "fuck", "fucking", "fucker", "shit", "bitch", "cunt", "nigger", "nigga", "faggot", "fag",
    "retard", "retarded", "whore", "slut", "rape", "rapist", "porn", "penis", "vagina", "dick",
    "cock", "pussy", "nazi", "hitler",
];

fn clean(text: &str) -> bool {
    let lower = text.to_lowercase();
    !lower
        .split(|c: char| !c.is_alphanumeric())
        .any(|w| WORDS.contains(&w))
}

fn num(v: &Value) -> u64 {
    v.as_u64()
        .or_else(|| v.as_f64().map(|f| f.max(0.0) as u64))
        .or_else(|| v.as_str().and_then(|s| s.parse().ok()))
        .unwrap_or(0)
}

/// Inflate a zlib stream of at most `max` bytes (None: not zlib, or longer).
fn inflate(z: &[u8], max: usize) -> Option<Vec<u8>> {
    let mut out = Vec::with_capacity(max.min(COURSE_SIZE));
    flate2::read::ZlibDecoder::new(z)
        .take(max as u64 + 1)
        .read_to_end(&mut out)
        .ok()?;
    (out.len() <= max).then_some(out)
}

/// A row's course: its zlib stream and the plain body, if it inflates to exactly 0x5BFC0 bytes.
fn course_of(row: &Value) -> Option<(Vec<u8>, Vec<u8>)> {
    let z = base64_decode(row["level_data"].as_str()?)?;
    let body = inflate(&z, COURSE_SIZE)?;
    (body.len() == COURSE_SIZE).then_some((z, body))
}

/// A row has the attempts and plays to be rated ([`QUALITY`], asked of `/filter`; checked here
/// for `/rows`).
pub fn rated(row: &Value) -> bool {
    num(&row["attempts"]) >= 20 && num(&row["plays"]) >= 20
}

/// A row of the dataset (as the viewer gives it) is kept: likes >= boos, no tag in
/// [`SKIP_TAGS`], no word of the word list in its name or description, `level_data` inflates to
/// exactly 0x5BFC0 bytes (the course parses: checked when the piece is written).
pub fn keep(row: &Value) -> bool {
    num(&row["likes"]) >= num(&row["boos"])
        && ![&row["tag1"], &row["tag2"]]
            .iter()
            .any(|t| t.as_u64().is_some_and(|t| SKIP_TAGS.contains(&t)))
        && clean(row["name"].as_str().unwrap_or_default())
        && clean(row["description"].as_str().unwrap_or_default())
        && course_of(row).is_some()
}

/// A row that passed every check, ready for a piece.
struct Got {
    rec: Value,
    z: Vec<u8>,
    data_id: u32,
    band: u8,
    castle: bool,
    pid: String,
}

/// A row -> a course of the pack (rated, [`keep`], and it parses), its record in TGRCode's shape.
fn take(row: &Value) -> Option<Got> {
    if !rated(row)
        || num(&row["likes"]) < num(&row["boos"])
        || [&row["tag1"], &row["tag2"]]
            .iter()
            .any(|t| t.as_u64().is_some_and(|t| SKIP_TAGS.contains(&t)))
        || !clean(row["name"].as_str().unwrap_or_default())
        || !clean(row["description"].as_str().unwrap_or_default())
    {
        return None;
    }
    let (z, body) = course_of(row)?;
    Course::parse(&body).ok()?;
    let data_id = u32::try_from(row["data_id"].as_u64()?).ok()?;
    let (clears, attempts) = (num(&row["clears"]), num(&row["attempts"]));
    let rate = clears as f64 * 100.0 / attempts.max(1) as f64;
    let theme = num(&row["theme"]);
    let rec = json!({
        "course_id": smm2_data_id_to_code(data_id, false).replace('-', ""),
        "data_id": data_id,
        "name": row["name"].as_str().unwrap_or_default(),
        "description": row["description"].as_str().unwrap_or_default(),
        "uploader": {"name": "", "code": ""},
        "game_style": num(&row["gamestyle"]),
        "theme": theme,
        "uploaded": num(&row["uploaded"]),
        "plays": num(&row["plays"]),
        "clears": clears,
        "attempts": attempts,
        "likes": num(&row["likes"]),
        "boos": num(&row["boos"]),
        "difficulty": num(&row["difficulty"]),
        "tags": [num(&row["tag1"]), num(&row["tag2"])],
        "world_record": num(&row["world_record"]),
        "crc": crc32fast::hash(&body),
    });
    Some(Got {
        rec,
        z,
        data_id,
        band: band_of(rate),
        castle: theme == 2,
        pid: match &row["uploader_pid"] {
            Value::String(s) => s.clone(),
            Value::Number(n) => n.to_string(),
            _ => String::new(),
        },
    })
}

#[derive(Debug, PartialEq, Eq)]
pub enum PackError {
    /// Not a piece, or a damaged one: refused whole.
    Corrupt(String),
    Io(String),
    NotImplemented,
}

impl std::fmt::Display for PackError {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        match self {
            PackError::Corrupt(e) => write!(f, "damaged: {e}"),
            PackError::Io(e) => write!(f, "{e}"),
            PackError::NotImplemented => write!(f, "not implemented"),
        }
    }
}

fn io(e: std::io::Error) -> PackError {
    PackError::Io(e.to_string())
}

const HEADER: usize = 16;

/// A piece file from records in TGRCode's shape (`course_id`, `data_id`, `name`, `description`,
/// `uploader{name, code}`, `game_style`, `theme`, `uploaded`, `plays`, `clears`, `attempts`,
/// `likes`, `boos`, `difficulty`, `tags`) and each one's course as the dataset has it (zlib).
/// Each record gets `off` (from the end of the index), `len` and `crc` (the CRC-32 of the plain
/// body: the record's own, else worked out here; 0 if the course doesn't inflate).
pub fn write_piece(courses: &[(Value, Vec<u8>)]) -> Vec<u8> {
    let mut off = 0u64;
    let index: Vec<Value> = courses
        .iter()
        .map(|(rec, z)| {
            let mut r = rec.clone();
            let crc = rec["crc"].as_u64().unwrap_or_else(|| {
                inflate(z, COURSE_SIZE).map_or(0, |b| crc32fast::hash(&b) as u64)
            });
            r["off"] = json!(off);
            r["len"] = json!(z.len());
            r["crc"] = json!(crc);
            off += z.len() as u64;
            r
        })
        .collect();
    let index = serde_json::to_vec(&index).unwrap();
    let mut out = Vec::with_capacity(HEADER + index.len() + off as usize);
    out.extend_from_slice(&MAGIC);
    out.extend_from_slice(&VERSION.to_le_bytes());
    out.extend_from_slice(&(courses.len() as u32).to_le_bytes());
    out.extend_from_slice(&(index.len() as u32).to_le_bytes());
    out.extend_from_slice(&index);
    for (_, z) in courses {
        out.extend_from_slice(z);
    }
    out
}

fn u32_at(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(b[at..at + 4].try_into().unwrap())
}

/// A piece's records, each with where its course is in `bytes` (checked: the header, the index,
/// every offset and length, and that the courses fill the file exactly; the CRC-32 when the
/// course is read).
pub fn read_piece(bytes: &[u8]) -> Result<Vec<(Value, std::ops::Range<usize>)>, PackError> {
    let bad = |why: &str| Err(PackError::Corrupt(why.to_string()));
    if bytes.len() < HEADER || bytes[..4] != MAGIC {
        return bad("not a course pack piece");
    }
    if u32_at(bytes, 4) != VERSION {
        return bad("a piece of another version");
    }
    let count = u32_at(bytes, 8) as usize;
    let index_len = u32_at(bytes, 12) as usize;
    let Some(data) = HEADER.checked_add(index_len).filter(|&d| d <= bytes.len()) else {
        return bad("the index runs past the end");
    };
    let Ok(Value::Array(index)) = serde_json::from_slice::<Value>(&bytes[HEADER..data]) else {
        return bad("the index is not a list");
    };
    if index.len() != count {
        return bad("the index has the wrong count");
    }
    let mut out = Vec::with_capacity(count);
    let mut end = data;
    for rec in index {
        let (Some(off), Some(len)) = (rec["off"].as_u64(), rec["len"].as_u64()) else {
            return bad("a record without its offset");
        };
        let start = data as u64 + off;
        if start != end as u64
            || start + len > bytes.len() as u64
            || rec["data_id"].as_u64().is_none()
        {
            return bad("a course outside the piece");
        }
        end = (start + len) as usize;
        out.push((rec, start as usize..end));
    }
    if end != bytes.len() {
        return bad("the piece's length is wrong");
    }
    Ok(out)
}

/// Fetching over HTTP for the downloader (a trait so the tests can stand in for Hugging Face):
/// the status, the body and a Retry-After (seconds: the `Retry-After` header, else the `t=` of
/// Hugging Face's `RateLimit` header).
pub trait Http: Send {
    fn get(&mut self, url: &str) -> Result<(u16, Vec<u8>, Option<u64>), String>;
}

/// The real thing: HTTPS with rustls (webpki roots: Hugging Face's chain is not in the runtime's
/// own `roots.c`), no token, no cookies kept.
pub struct HfHttp {
    agent: ureq::Agent,
}

impl HfHttp {
    pub fn new() -> Self {
        let agent = ureq::Agent::config_builder()
            .http_status_as_error(false)
            .timeout_global(Some(Duration::from_secs(TIMEOUT_S)))
            .user_agent(USER_AGENT)
            .build()
            .into();
        HfHttp { agent }
    }
}

impl Default for HfHttp {
    fn default() -> Self {
        Self::new()
    }
}

/// The wait a 429 asks for: `Retry-After: <s>`, else `RateLimit: "api";r=0;t=<s>`.
pub fn retry_after(retry_after: Option<&str>, ratelimit: Option<&str>) -> Option<u64> {
    retry_after.and_then(|v| v.trim().parse().ok()).or_else(|| {
        ratelimit?
            .split(';')
            .find_map(|p| p.trim().strip_prefix("t=")?.trim().parse().ok())
    })
}

impl Http for HfHttp {
    fn get(&mut self, url: &str) -> Result<(u16, Vec<u8>, Option<u64>), String> {
        let mut resp = self.agent.get(url).call().map_err(|e| e.to_string())?;
        let status = resp.status().as_u16();
        let h = |n: &str| resp.headers().get(n).and_then(|v| v.to_str().ok());
        let wait = retry_after(h("retry-after"), h("ratelimit"));
        let body = resp
            .body_mut()
            .with_config()
            .limit(32 << 20)
            .read_to_vec()
            .map_err(|e| e.to_string())?;
        Ok((status, body, wait))
    }
}

/// How the downloader paces itself (the tests shorten it).
#[derive(Clone, Debug)]
pub struct Tuning {
    /// From one request's start to the next's, at least.
    pub interval: Duration,
    /// After a 5xx or no connection: the waits before the 2nd, 3rd and 4th try; then the download
    /// pauses (state `paused`, an error sentence) and tries again after `pause_retry`.
    pub backoff: [Duration; 3],
    pub pause_retry: Duration,
    /// After a 429 without a Retry-After: the first wait, doubling up to `busy_max`.
    pub busy: Duration,
    pub busy_max: Duration,
}

impl Default for Tuning {
    fn default() -> Self {
        Tuning {
            interval: Duration::from_secs(MIN_INTERVAL_S),
            backoff: [10, 30, 60].map(Duration::from_secs),
            pause_retry: Duration::from_secs(300),
            busy: Duration::from_secs(30),
            busy_max: Duration::from_secs(300),
        }
    }
}

/// Makes the downloader's HTTP client.
pub type HttpMaker = Arc<dyn Fn() -> Box<dyn Http> + Send + Sync>;

/// A course of the pack, as the pick needs it (the record itself stays in its piece).
#[derive(Clone, Debug)]
struct Entry {
    data_id: u32,
    piece: u32,
    at: u32,
    clears: u32,
    attempts: u32,
    band: u8,
    castle: bool,
}

/// What `pack.json` keeps, and what the open pack knows.
#[derive(Default)]
struct St {
    /// `pack.json` is there.
    exists: bool,
    plan: Plan,
    pack_use: Option<PackUse>,
    /// `/filter` refused three pages in a row: its pages are fetched from `/rows` instead.
    filter_off: bool,
    /// The next fallback `/rows` page (for a `/filter` page while `filter_off`).
    fallback_next: u64,
    /// The download was started and not paused by the player (it goes on at the next start).
    run: bool,
    started: bool,
    /// Pieces were deleted from outside (the Files app): "Not there any more".
    missing: bool,
    /// A sentence for the player; `fatal`: the state is `error` (the disk), else `paused`.
    error: String,
    fatal: bool,
    /// The downloader waits after failures (shown as `paused`).
    waiting: bool,
    entries: Vec<Entry>,
    by_id: HashMap<u32, usize>,
    /// Piece names (an [`Entry`]'s `piece` is an index here) and their sizes.
    pieces: Vec<String>,
    piece_bytes: HashMap<String, u64>,
    played: HashSet<u32>,
    /// Records handed to the hub and not dealt yet (never offered twice in a process).
    offered: HashSet<u32>,
    /// Bumped when pages go away (a smaller size, a delete): a page fetched meanwhile is dropped.
    epoch: u64,
    rng: u64,
    /// The last piece's records read (the pick reads records from their pieces).
    cached: Option<(u32, Arc<Vec<Value>>)>,
    announced: bool,
}

impl St {
    fn counts(&self) -> ([u32; 7], [u32; 7]) {
        let (mut n, mut c) = ([0u32; 7], [0u32; 7]);
        for e in &self.entries {
            n[e.band as usize] += 1;
            if e.castle {
                c[e.band as usize] += 1;
            }
        }
        (n, c)
    }

    fn to_json(&self) -> Value {
        json!({
            "format": 1, "dataset": DATASET, "revision": REVISION, "license": LICENSE,
            "attribution": ATTRIBUTION, "seed": self.plan.seed, "want": self.plan.want,
            "use": use_name(self.pack_use.unwrap_or(PackUse::Fallback)),
            "totals": self.plan.totals, "filter_off": self.filter_off,
            "fallback_next": self.fallback_next, "run": self.run, "started": self.started,
            "pages": self.plan.pages.iter().map(PlannedPage::to_json).collect::<Vec<_>>(),
        })
    }

    fn drop_piece(&mut self, dir: &Path, name: &str) {
        let _ = fs::remove_file(dir.join("pieces").join(name));
        self.piece_bytes.remove(name);
        if let Some(i) = self.pieces.iter().position(|p| p == name) {
            let i = i as u32;
            self.entries.retain(|e| e.piece != i);
            self.by_id = self
                .entries
                .iter()
                .enumerate()
                .map(|(k, e)| (e.data_id, k))
                .collect();
            if self.cached.as_ref().is_some_and(|c| c.0 == i) {
                self.cached = None;
            }
        }
    }

    /// Add a piece's courses (a data ID the pack has already is left out of the pick).
    fn add_piece(&mut self, name: &str, recs: &[(Value, std::ops::Range<usize>)], bytes: u64) {
        let i = match self.pieces.iter().position(|p| p == name) {
            Some(i) => i,
            None => {
                self.pieces.push(name.to_string());
                self.pieces.len() - 1
            }
        } as u32;
        self.piece_bytes.insert(name.to_string(), bytes);
        for (at, (r, _)) in recs.iter().enumerate() {
            let id = num(&r["data_id"]) as u32;
            if self.by_id.contains_key(&id) {
                continue;
            }
            let (clears, attempts) = (num(&r["clears"]) as u32, num(&r["attempts"]) as u32);
            let rate = clears as f64 * 100.0 / attempts.max(1) as f64;
            self.by_id.insert(id, self.entries.len());
            self.entries.push(Entry {
                data_id: id,
                piece: i,
                at: at as u32,
                clears,
                attempts,
                band: band_of(rate),
                castle: num(&r["theme"]) == 2,
            });
        }
    }

    fn next_rand(&mut self) -> u64 {
        self.rng = mix(self.rng);
        self.rng
    }
}

struct Shared {
    dir: PathBuf,
    base: String,
    tuning: Tuning,
    http: HttpMaker,
    st: Mutex<St>,
    /// The downloader should run / a downloader thread is alive (both changed under `st`).
    want_run: AtomicBool,
    worker: AtomicBool,
    last_request: Mutex<Option<Instant>>,
}

impl Shared {
    fn save(&self, st: &St) -> Result<(), PackError> {
        if !st.exists {
            return Ok(());
        }
        fs::create_dir_all(&self.dir).map_err(io)?;
        let tmp = self.dir.join("pack.json.part");
        fs::write(&tmp, serde_json::to_vec_pretty(&st.to_json()).unwrap()).map_err(io)?;
        fs::rename(&tmp, self.dir.join("pack.json")).map_err(io)
    }

    /// Sleep `d` in short naps; false: the download was paused meanwhile.
    fn nap(&self, d: Duration) -> bool {
        let until = Instant::now() + d;
        while Instant::now() < until {
            if !self.want_run.load(Ordering::SeqCst) {
                return false;
            }
            std::thread::sleep((until - Instant::now()).min(Duration::from_millis(25)));
        }
        self.want_run.load(Ordering::SeqCst)
    }

    /// Wait for the pace; false: paused meanwhile.
    fn pace(&self) -> bool {
        let last = *self.last_request.lock().unwrap();
        if let Some(t) = last {
            let next = t + self.tuning.interval;
            let now = Instant::now();
            if next > now && !self.nap(next - now) {
                return false;
            }
        }
        *self.last_request.lock().unwrap() = Some(Instant::now());
        self.want_run.load(Ordering::SeqCst)
    }
}

/// One request's outcome.
enum Got200 {
    Ok(Value),
    /// 429: wait this long (None: the doubling wait).
    Busy(Option<u64>),
    /// Another 4xx: the request itself is refused (422: the viewer can't do it).
    Refused(u16),
    /// A 5xx or no answer, with a sentence.
    Failed(String),
}

fn ask(http: &mut dyn Http, url: &str) -> Got200 {
    match http.get(url) {
        Ok((200, body, _)) => match serde_json::from_slice(&body) {
            Ok(v) => Got200::Ok(v),
            Err(e) => Got200::Failed(format!("an answer that isn't JSON ({e})")),
        },
        Ok((429, _, wait)) => Got200::Busy(wait),
        Ok((s, _, _)) if (400..500).contains(&s) => Got200::Refused(s),
        Ok((s, _, _)) => Got200::Failed(format!("HTTP {s}")),
        Err(e) => Got200::Failed(e),
    }
}

/// What the downloader does next.
enum Job {
    /// Ask for a band's total (index into `totals`).
    Total(usize, String),
    /// Fetch page `idx` from `url`: `/filter` (`filter`), or `/rows` (a `/rows` page, or a
    /// `/rows` page standing in for a `/filter` one: `fallback`).
    Page {
        idx: usize,
        url: String,
        filter: bool,
        fallback: bool,
        epoch: u64,
    },
    Done,
}

/// The viewer's totals measured on 2026-12-08 (course-supply.md I3; castles only for the hardest
/// band), for a plan made while `/filter` refuses: the bands' castles guessed at an eighth.
const MEASURED: [u64; 7] = [94_145, 229_074, 87_251, 202_305, 174_254, 60_419, 141_247];

fn fill_totals(totals: &mut Vec<u64>) {
    while totals.len() < 14 {
        let i = totals.len();
        totals.push(match i {
            0..7 => MEASURED[i],
            13 => 27_904,
            _ => MEASURED[i - 7] / 8,
        });
    }
}

/// The downloader: totals first, then the plan's pages in order, paced, until every page is done
/// or the download is paused.
fn worker(sh: Arc<Shared>, mut http: Box<dyn Http>) {
    let mut busy = sh.tuning.busy;
    let mut fails = 0usize;
    // (`/filter` answers refused in a row (422); 5xx or timeouts in a row: on the totals the
    // measured ones are used, on the pages the next one is tried from `/rows` instead, and if that
    // works `/filter` is left for good - a general outage only pauses)
    let mut refused = 0;
    let mut filter_5xx = 0;
    loop {
        let job = {
            let mut st = sh.st.lock().unwrap();
            if !sh.want_run.load(Ordering::SeqCst) {
                sh.worker.store(false, Ordering::SeqCst);
                return;
            }
            match next_job(&sh, &mut st, filter_5xx >= 3) {
                Ok(Job::Done) => {
                    st.run = false;
                    st.waiting = false;
                    st.error.clear();
                    let _ = sh.save(&st);
                    eprintln!(
                        "[course-pack] ready: {} courses, {} bytes",
                        st.entries.len(),
                        st.piece_bytes.values().sum::<u64>()
                    );
                    sh.want_run.store(false, Ordering::SeqCst);
                    sh.worker.store(false, Ordering::SeqCst);
                    return;
                }
                Ok(job) => job,
                Err(e) => {
                    st.error = format!("The course pack can't be written: {e}");
                    st.fatal = true;
                    sh.want_run.store(false, Ordering::SeqCst);
                    sh.worker.store(false, Ordering::SeqCst);
                    return;
                }
            }
        };
        if !sh.pace() {
            continue;
        }
        let (url, filter, fallback) = match &job {
            Job::Total(_, u) => (u.clone(), true, false),
            Job::Page {
                url,
                filter,
                fallback,
                ..
            } => (url.clone(), *filter, *fallback),
            Job::Done => unreachable!(),
        };
        match ask(http.as_mut(), &url) {
            Got200::Ok(v) => {
                busy = sh.tuning.busy;
                fails = 0;
                if filter {
                    refused = 0;
                    filter_5xx = 0;
                }
                let done = match job {
                    Job::Total(i, _) => got_total(&sh, i, &v),
                    Job::Page { idx, epoch, .. } => {
                        got_page(&sh, http.as_mut(), idx, fallback, epoch, &v)
                    }
                    Job::Done => Ok(()),
                };
                if fallback && filter_5xx >= 3 {
                    filter_5xx = 0;
                    switch_to_rows(&sh, "HTTP 5xx");
                }
                let mut st = sh.st.lock().unwrap();
                st.waiting = false;
                if let Err(e) = done {
                    st.error = format!("The course pack can't be written: {e}");
                    st.fatal = true;
                    sh.want_run.store(false, Ordering::SeqCst);
                } else {
                    st.error.clear();
                }
            }
            Got200::Busy(wait) => {
                let d = wait.map_or(busy, Duration::from_secs);
                busy = (busy * 2).min(sh.tuning.busy_max);
                eprintln!("[course-pack] Hugging Face is busy (429): waiting {d:?}");
                sh.nap(d);
            }
            Got200::Refused(status) => {
                eprintln!("[course-pack] {url}: HTTP {status}");
                if filter {
                    refused += 1;
                    if refused >= 3 {
                        refused = 0;
                        switch_to_rows(&sh, &format!("HTTP {status}"));
                    }
                } else if let Job::Page { idx, epoch, .. } = job {
                    // (a /rows page the viewer won't give: skipped)
                    let mut st = sh.st.lock().unwrap();
                    if st.epoch == epoch
                        && let Some(p) = st.plan.pages.get_mut(idx)
                    {
                        p.done = true;
                        let _ = sh.save(&st);
                    }
                }
            }
            Got200::Failed(why) => {
                eprintln!("[course-pack] {url}: {why}");
                if filter {
                    // (a 5xx or no answer in time, a total's or a page's: a cold /filter query can
                    // take longer than the timeout while /rows answers at once)
                    filter_5xx += 1;
                }
                if fails < sh.tuning.backoff.len() {
                    let d = sh.tuning.backoff[fails];
                    fails += 1;
                    sh.nap(d);
                } else {
                    fails = 0;
                    filter_5xx = 0;
                    {
                        let mut st = sh.st.lock().unwrap();
                        st.waiting = true;
                        st.error =
                            "Hugging Face isn't answering; the download goes on later.".into();
                    }
                    sh.nap(sh.tuning.pause_retry);
                }
            }
        }
    }
}

fn switch_to_rows(sh: &Shared, why: &str) {
    eprintln!(
        "[course-pack] the viewer's /filter refused three pages in a row ({why}): /rows from now on"
    );
    let mut st = sh.st.lock().unwrap();
    st.filter_off = true;
    if st.plan.totals.len() < 14 {
        // (no totals without /filter: the measured ones make the plan)
        fill_totals(&mut st.plan.totals);
        st.plan.totals.push(ROWS_TOTAL);
        st.plan = plan(st.plan.want, st.plan.seed, &st.plan.totals.clone());
    }
    let _ = sh.save(&st);
}

/// The next request (pages whose band has its share are marked done here, with no request);
/// `probe`: a `/filter` page is tried from `/rows` (after 5xx answers).
fn next_job(sh: &Shared, st: &mut St, probe: bool) -> Result<Job, PackError> {
    if st.plan.totals.len() < 14 && probe {
        // (`/filter` failing on the totals: the measured ones make the plan, so its `/rows` pages
        // go ahead; `/filter` itself stays on, its pages tried from `/rows` while it fails)
        eprintln!("[course-pack] the viewer's /filter gives no totals: the measured ones are used");
        fill_totals(&mut st.plan.totals);
        st.plan.totals.push(ROWS_TOTAL);
        st.plan = plan(st.plan.want, st.plan.seed, &st.plan.totals.clone());
        sh.save(st)?;
    }
    if st.plan.totals.len() < 14 {
        let i = st.plan.totals.len();
        let url = filter_url_at(&sh.base, i % 7, i >= 7, 0, 1);
        return Ok(Job::Total(i, url));
    }
    if st.plan.pages.is_empty() {
        st.plan = plan(st.plan.want, st.plan.seed, &st.plan.totals);
        sh.save(st)?;
    }
    let want = st.plan.want;
    let (n, c) = st.counts();
    let mut changed = false;
    let mut job = Job::Done;
    for idx in 0..st.plan.pages.len() {
        let p = &st.plan.pages[idx];
        if p.done {
            continue;
        }
        let b = p.band as usize;
        let skip = match p.kind() {
            PageKind::Rows => (0..7).all(|b| n[b] >= band_target(want, p.unit, b)),
            PageKind::Filter => n[b] >= band_target(want, p.unit, b),
            PageKind::Castle => st.filter_off || c[b] >= castle_target(want, p.unit, b),
        };
        if skip {
            st.plan.pages[idx].done = true;
            changed = true;
            continue;
        }
        let (url, filter, fallback) = match p.kind() {
            PageKind::Rows => (rows_url_at(&sh.base, p.offset), false, false),
            // (a castle page too while `/filter` fails: a `/rows` page has castles of its own)
            PageKind::Filter | PageKind::Castle if st.filter_off || probe => {
                let rows_total = st.plan.totals.get(14).copied().unwrap_or(ROWS_TOTAL);
                let o =
                    permuted(st.fallback_next, rows_total / PAGE, st.plan.seed, 77).unwrap_or(0);
                (rows_url_at(&sh.base, o * PAGE), false, true)
            }
            _ => (
                filter_url_at(&sh.base, b, p.castle, p.offset, PAGE),
                true,
                false,
            ),
        };
        job = Job::Page {
            idx,
            url,
            filter,
            fallback,
            epoch: st.epoch,
        };
        break;
    }
    if changed {
        sh.save(st)?;
    }
    Ok(job)
}

fn got_total(sh: &Shared, i: usize, v: &Value) -> Result<(), PackError> {
    let mut st = sh.st.lock().unwrap();
    if st.exists && st.plan.totals.len() == i {
        st.plan
            .totals
            .push(v["num_rows_total"].as_u64().unwrap_or(0));
        if st.plan.totals.len() == 14 {
            st.plan.totals.push(ROWS_TOTAL);
            st.plan = plan(st.plan.want, st.plan.seed, &st.plan.totals.clone());
        }
        sh.save(&st)?;
    }
    Ok(())
}

/// The pack in its folder: its status, size, download and deletion. One per hub.
pub struct Pack {
    pub dir: PathBuf,
    shared: Arc<Shared>,
}

/// What [`Pack::delete`] did.
#[derive(Debug, Default, PartialEq, Eq)]
pub struct Deleted {
    /// Pack courses no longer on the device; kept: pack courses a run's queue holds (their
    /// copies in the hub's store stay).
    pub removed: u32,
    pub kept: u32,
    /// Codes (`XXX-XXX-XXX`) of pack courses already dealt and not kept: the store's copies of
    /// them may go.
    pub dropped: Vec<String>,
}

impl Pack {
    pub fn open(dir: &Path) -> Pack {
        Pack::open_with(
            dir,
            VIEWER,
            Tuning::default(),
            Arc::new(|| Box::new(HfHttp::new())),
        )
    }

    /// As [`Pack::open`], with another viewer address (`base`, the tests' stand-in), pace and HTTP.
    pub fn open_with(dir: &Path, base: &str, tuning: Tuning, http: HttpMaker) -> Pack {
        let mut st = load(dir);
        st.rng = mix(SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_or(1, |d| d.as_nanos() as u64));
        let shared = Arc::new(Shared {
            dir: dir.to_path_buf(),
            base: base.trim_end_matches('/').to_string(),
            tuning,
            http,
            st: Mutex::new(st),
            want_run: AtomicBool::new(false),
            worker: AtomicBool::new(false),
            last_request: Mutex::new(None),
        });
        Pack {
            dir: dir.to_path_buf(),
            shared,
        }
    }

    pub fn status(&self) -> PackStatus {
        let st = self.shared.st.lock().unwrap();
        let running = self.shared.worker.load(Ordering::SeqCst);
        let have = st.entries.len() as u32;
        let bytes: u64 = st.piece_bytes.values().sum();
        let want = if st.exists { st.plan.want } else { 0 };
        let all_done = !st.plan.pages.is_empty() && st.plan.pages.iter().all(|p| p.done);
        let state = if want == 0 {
            PackState::None
        } else if st.missing {
            PackState::Missing
        } else if st.fatal {
            PackState::Error
        } else if running && !st.waiting {
            PackState::Downloading
        } else if all_done {
            PackState::Ready
        } else if st.started || have > 0 {
            PackState::Paused
        } else {
            PackState::Planned
        };
        PackStatus {
            state,
            have,
            want,
            played: st.played.len() as u32,
            bytes,
            total_est: if have > 0 {
                bytes / have as u64 * want as u64
            } else {
                BYTES_PER_COURSE_EST * want as u64
            },
            pack_use: st.pack_use.unwrap_or(PackUse::Fallback),
            error: st.error.clone(),
        }
    }

    /// The size (0: none: the pieces deleted) and the use, kept in `pack.json`. A smaller size
    /// drops the plan's last pages and their pieces; a larger one adds pages (the download fetches
    /// them: [`Pack::download`]).
    pub fn configure(&self, courses: u32, pack_use: PackUse) -> Result<(), PackError> {
        if courses == 0 {
            self.delete(&|_| false)?;
            self.shared.st.lock().unwrap().pack_use = Some(pack_use);
            return Ok(());
        }
        let sh = &self.shared;
        let mut st = sh.st.lock().unwrap();
        if !st.exists {
            st.plan = Plan {
                seed: new_seed(),
                ..Plan::default()
            };
            st.exists = true;
        }
        st.pack_use = Some(pack_use);
        let old = st.plan.want;
        st.plan.want = courses;
        if st.plan.totals.len() >= 14 && !st.plan.pages.is_empty() {
            let new = plan(courses, st.plan.seed, &st.plan.totals);
            let keep = new.pages.len().min(st.plan.pages.len());
            let gone: Vec<PlannedPage> = st.plan.pages.drain(keep..).collect();
            for p in &gone {
                if !p.piece.is_empty() {
                    st.drop_piece(&sh.dir, &p.piece);
                }
            }
            if !gone.is_empty() {
                st.epoch += 1;
            }
            st.plan.pages.extend_from_slice(&new.pages[keep..]);
        }
        if courses != old {
            st.error.clear();
            st.fatal = false;
        }
        if courses > old {
            // (a page skipped because its band had its share - no piece - is looked at again: a size
            // grown inside one unit, e.g. 300 to 1000 through /api/pack, raises the share of a unit
            // already done; one whose band still has its share is skipped again with no request)
            for p in st.plan.pages.iter_mut() {
                if p.done && p.piece.is_empty() {
                    p.done = false;
                }
            }
        }
        sh.save(&st)
    }

    /// Start or go on with the download on its own thread (`start`), or pause it.
    pub fn download(&self, start: bool, http: Box<dyn Http>) -> Result<(), PackError> {
        let sh = &self.shared;
        let mut st = sh.st.lock().unwrap();
        if !start {
            sh.want_run.store(false, Ordering::SeqCst);
            st.run = false;
            return sh.save(&st);
        }
        if !st.exists || st.plan.want == 0 {
            return Err(PackError::Io("no course pack size chosen".into()));
        }
        if st.missing {
            // (the pieces went: fetched again)
            st.missing = false;
            for p in st.plan.pages.iter_mut() {
                p.done = false;
                p.piece.clear();
            }
        }
        st.run = true;
        st.started = true;
        st.fatal = false;
        sh.save(&st)?;
        sh.want_run.store(true, Ordering::SeqCst);
        if !sh.worker.swap(true, Ordering::SeqCst) {
            let s = sh.clone();
            if let Err(e) = std::thread::Builder::new()
                .name("course-pack".into())
                .spawn(move || worker(s, http))
            {
                sh.worker.store(false, Ordering::SeqCst);
                return Err(io(e));
            }
        }
        Ok(())
    }

    /// [`Pack::download`] with the pack's own HTTP (Hugging Face's, or the tests' stand-in).
    pub fn resume(&self) -> Result<(), PackError> {
        self.download(true, (self.shared.http)())
    }

    pub fn pause(&self) -> Result<(), PackError> {
        self.download(false, (self.shared.http)())
    }

    /// The download was going when the app last stopped (it goes on: [`start`]).
    pub fn should_resume(&self) -> bool {
        let st = self.shared.st.lock().unwrap();
        st.exists && st.run && st.plan.want > 0 && !st.missing
    }

    /// The use (`course_pack_use=`, the C side's setting), kept in `pack.json` if there is one.
    pub fn set_use(&self, pack_use: PackUse) {
        let mut st = self.shared.st.lock().unwrap();
        if st.pack_use != Some(pack_use) {
            st.pack_use = Some(pack_use);
            let _ = self.shared.save(&st);
        }
    }

    /// The downloader thread stopped (false: still running after `timeout`).
    pub fn wait_idle(&self, timeout: Duration) -> bool {
        let until = Instant::now() + timeout;
        while self.shared.worker.load(Ordering::SeqCst) {
            if Instant::now() > until {
                return false;
            }
            std::thread::sleep(Duration::from_millis(10));
        }
        true
    }

    /// Delete it all; `keep(code)`: a cached copy of a pack course that stays (in a run's queue).
    /// The folder itself stays (iOS keeps its backup exclusion on it).
    pub fn delete(&self, keep: &dyn Fn(&str) -> bool) -> Result<Deleted, PackError> {
        let sh = &self.shared;
        sh.want_run.store(false, Ordering::SeqCst);
        let mut st = sh.st.lock().unwrap();
        let mut all: HashSet<u32> = st.entries.iter().map(|e| e.data_id).collect();
        all.extend(st.played.iter().copied());
        let mut out = Deleted::default();
        for &id in &st.played {
            let code = smm2_data_id_to_code(id, false);
            if keep(&code) {
                out.kept += 1;
            } else {
                out.dropped.push(code);
            }
        }
        out.removed = all.len() as u32 - out.kept;
        let _ = fs::remove_dir_all(sh.dir.join("pieces"));
        for name in ["pack.json", "pack.json.part", "played.u32"] {
            let _ = fs::remove_file(sh.dir.join(name));
        }
        let epoch = st.epoch + 1;
        let (rng, pack_use) = (st.rng, st.pack_use);
        *st = St {
            epoch,
            rng,
            pack_use,
            ..St::default()
        };
        Ok(out)
    }

    /// The pack as the hub's source.
    pub fn archive(&self) -> Archive {
        Archive {
            dir: self.dir.clone(),
            shared: self.shared.clone(),
            hundred: true,
        }
    }

    /// Courses not dealt yet per difficulty (Easy, Normal, Expert, Super Expert) under 100 Mario's
    /// bands (`hundred`; Normal: its own fail rates 35-74 only) or SMM2's (`GET /api/hub` `stock`).
    pub fn stock(&self, hundred: bool) -> [u32; 4] {
        stock_of(&self.shared, hundred)
    }
}

/// [`Pack::stock`] of the pack `sh` reads.
fn stock_of(sh: &Shared, hundred: bool) -> [u32; 4] {
    {
        let st = sh.st.lock().unwrap();
        let mut out = [0u32; 4];
        if st.missing {
            return out;
        }
        for e in st
            .entries
            .iter()
            .filter(|e| !st.played.contains(&e.data_id))
        {
            if let Some(d) = difficulty_of(e.clears, e.attempts, hundred) {
                out[d.index()] += 1;
            }
        }
        out
    }
}

fn new_seed() -> u64 {
    let mut b = [0u8; 8];
    if getrandom::fill(&mut b).is_err() {
        return mix(SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_or(7, |d| d.as_nanos() as u64));
    }
    u64::from_le_bytes(b)
}

/// The difficulty a course of the pack is dealt on: 100 Mario's fail-rate bands (`hundred`;
/// Normal's own part, 35-74, so Easy's scarce courses aren't spent there) or SMM2's clear-rate
/// bands.
fn difficulty_of(clears: u32, attempts: u32, hundred: bool) -> Option<Difficulty> {
    if attempts < 20 {
        return None;
    }
    if hundred {
        // (as the store's Meta::difficulty: the fail rate, whole percent)
        let fail = 100 - (clears as u64 * 100 / attempts as u64).min(100);
        Some(match fail {
            0..=34 => Difficulty::Easy,
            35..=74 => Difficulty::Normal,
            75..=95 => Difficulty::Expert,
            _ => Difficulty::SuperExpert,
        })
    } else {
        let bp = clears as u64 * 10_000 / attempts as u64;
        Some(if bp >= 3400 {
            Difficulty::Easy
        } else if bp >= 1200 {
            Difficulty::Normal
        } else if bp >= 300 {
            Difficulty::Expert
        } else {
            Difficulty::SuperExpert
        })
    }
}

/// `pack.json`, its pieces (each checked; a damaged one is refused whole and its page fetched
/// again), stray `.part` files and pieces no page names (deleted), `played.u32`.
fn load(dir: &Path) -> St {
    let mut st = St::default();
    let pieces = dir.join("pieces");
    if let Ok(rd) = fs::read_dir(&pieces) {
        for e in rd.flatten() {
            if e.file_name().to_string_lossy().ends_with(".part") {
                let _ = fs::remove_file(e.path());
            }
        }
    }
    let _ = fs::remove_file(dir.join("pack.json.part"));
    if let Ok(b) = fs::read(dir.join("played.u32")) {
        st.played = b
            .as_chunks::<4>()
            .0
            .iter()
            .map(|c| u32::from_le_bytes(*c))
            .collect();
    }
    let Some(v) = fs::read(dir.join("pack.json"))
        .ok()
        .and_then(|b| serde_json::from_slice::<Value>(&b).ok())
    else {
        return st;
    };
    st.exists = true;
    st.plan = Plan {
        seed: v["seed"].as_u64().unwrap_or_else(new_seed),
        want: v["want"].as_u64().unwrap_or(0) as u32,
        totals: v["totals"]
            .as_array()
            .map(|a| a.iter().filter_map(Value::as_u64).collect())
            .unwrap_or_default(),
        pages: v["pages"]
            .as_array()
            .map(|a| a.iter().filter_map(PlannedPage::from_json).collect())
            .unwrap_or_default(),
    };
    st.pack_use = v["use"].as_str().and_then(use_from_name);
    st.filter_off = v["filter_off"].as_bool().unwrap_or(false);
    st.fallback_next = v["fallback_next"].as_u64().unwrap_or(0);
    st.run = v["run"].as_bool().unwrap_or(false);
    st.started = v["started"].as_bool().unwrap_or(false);
    let named: HashSet<String> = st
        .plan
        .pages
        .iter()
        .filter(|p| p.done && !p.piece.is_empty())
        .map(|p| p.piece.clone())
        .collect();
    if let Ok(rd) = fs::read_dir(&pieces) {
        for e in rd.flatten() {
            if !named.contains(&*e.file_name().to_string_lossy()) {
                let _ = fs::remove_file(e.path());
            }
        }
    }
    let (mut had, mut found) = (0, 0);
    let mut bad = Vec::new();
    for (i, p) in st.plan.pages.clone().iter().enumerate() {
        if !p.done || p.piece.is_empty() {
            continue;
        }
        had += 1;
        match fs::read(pieces.join(&p.piece)) {
            Ok(b) => {
                found += 1;
                match read_piece(&b) {
                    Ok(recs) => st.add_piece(&p.piece, &recs, b.len() as u64),
                    Err(e) => {
                        eprintln!("[course-pack] {}: {e}; fetched again", p.piece);
                        bad.push(i);
                    }
                }
            }
            Err(_) => bad.push(i),
        }
    }
    if had > 0 && found == 0 {
        // (pack.json without its pieces: deleted from the Files app)
        st.missing = true;
    } else {
        for i in bad {
            let name = std::mem::take(&mut st.plan.pages[i].piece);
            let _ = fs::remove_file(pieces.join(name));
            st.plan.pages[i].done = false;
        }
    }
    st
}

/// A page's answer -> its piece: the rows that pass, up to the bands' shares (castles past it on
/// a castle page), their makers' names, the piece written and the page marked done.
fn got_page(
    sh: &Shared,
    http: &mut dyn Http,
    idx: usize,
    fallback: bool,
    epoch: u64,
    v: &Value,
) -> Result<(), PackError> {
    let rows: Vec<&Value> = v["rows"]
        .as_array()
        .map(|a| {
            a.iter()
                .filter(|r| {
                    !r["truncated_cells"]
                        .as_array()
                        .is_some_and(|t| t.iter().any(|c| c == "level_data"))
                })
                .map(|r| &r["row"])
                .collect()
        })
        .unwrap_or_default();
    let seen = v["rows"].as_array().map_or(0, Vec::len) as u32;
    let mut got: Vec<Got> = rows.iter().filter_map(|r| take(r)).collect();
    {
        let st = sh.st.lock().unwrap();
        let Some(p) = st.plan.pages.get(idx).filter(|_| st.epoch == epoch) else {
            return Ok(());
        };
        let (want, unit, castle_page) = (st.plan.want, p.unit, p.kind() == PageKind::Castle);
        let (mut n, mut c) = st.counts();
        let mut ids = HashSet::new();
        got.retain(|g| {
            let b = g.band as usize;
            let room = n[b] < band_target(want, unit, b)
                || (castle_page && g.castle && c[b] < castle_target(want, unit, b));
            let fresh = !st.by_id.contains_key(&g.data_id) && ids.insert(g.data_id);
            if room && fresh {
                n[b] += 1;
                c[b] += u32::from(g.castle);
            }
            room && fresh
        });
    }
    if !makers(sh, http, &mut got) {
        // (paused while the makers were looked up: the page is fetched again)
        return Ok(());
    }
    let kept = got.len() as u32;
    let courses: Vec<(Value, Vec<u8>)> = got.into_iter().map(|g| (g.rec, g.z)).collect();
    let mut st = sh.st.lock().unwrap();
    if st.epoch != epoch || st.plan.pages.get(idx).is_none_or(|p| p.done) {
        return Ok(());
    }
    let mut name = st.plan.pages[idx].piece_name();
    if fallback {
        name = format!("x{}", name);
    }
    if kept > 0 {
        let bytes = write_piece(&courses);
        let dir = sh.dir.join("pieces");
        fs::create_dir_all(&dir).map_err(io)?;
        let part = dir.join(format!("{name}.part"));
        let mut f = fs::File::create(&part).map_err(io)?;
        f.write_all(&bytes).map_err(io)?;
        f.sync_all().map_err(io)?;
        drop(f);
        fs::rename(&part, dir.join(&name)).map_err(io)?;
        let recs = read_piece(&bytes)?;
        st.add_piece(&name, &recs, bytes.len() as u64);
    }
    if fallback {
        st.fallback_next += 1;
    }
    let p = &mut st.plan.pages[idx];
    p.done = true;
    p.piece = if kept > 0 { name } else { String::new() };
    p.seen = seen;
    p.kept = kept;
    eprintln!(
        "[course-pack] page {} ({} rows, {kept} kept): {} of {} courses",
        idx + 1,
        seen,
        st.entries.len(),
        st.plan.want
    );
    sh.save(&st)
}

/// The makers' names and codes (`mm2_user`, by `uploader_pid`), paced like every request; after
/// three failures the rest of the piece goes without them. False: paused meanwhile.
fn makers(sh: &Shared, http: &mut dyn Http, got: &mut [Got]) -> bool {
    let mut pids: Vec<&str> = got
        .iter()
        .map(|g| g.pid.as_str())
        .filter(|p| !p.is_empty())
        .collect();
    pids.sort_unstable();
    pids.dedup();
    let mut names: HashMap<String, (String, String)> = HashMap::new();
    let mut fails = 0;
    let mut chunks = pids.chunks(PIDS_PER_LOOKUP);
    let mut chunk = chunks.next();
    while let Some(c) = chunk {
        if fails >= 3 {
            break;
        }
        if !sh.pace() {
            return false;
        }
        match ask(http, &users_url_at(&sh.base, c)) {
            Got200::Ok(v) => {
                for r in v["rows"].as_array().into_iter().flatten() {
                    let r = &r["row"];
                    let pid = match &r["pid"] {
                        Value::String(s) => s.clone(),
                        Value::Number(n) => n.to_string(),
                        _ => continue,
                    };
                    let code = r["data_id"]
                        .as_u64()
                        .and_then(|i| u32::try_from(i).ok())
                        .map(|i| smm2_data_id_to_code(i, true).replace('-', ""))
                        .unwrap_or_default();
                    names.insert(pid, (r["name"].as_str().unwrap_or_default().into(), code));
                }
                chunk = chunks.next();
            }
            Got200::Busy(wait) => {
                fails += 1;
                sh.nap(wait.map_or(sh.tuning.busy, Duration::from_secs));
            }
            _ => fails += 1,
        }
    }
    for g in got.iter_mut() {
        if let Some((name, code)) = names.get(&g.pid) {
            g.rec["uploader"] = json!({"name": name, "code": code});
        }
    }
    true
}

/// The pack as an upstream source of the hub: `endless(d, count)` gives records of courses of
/// difficulty `d` not dealt yet (100 Mario's fail-rate bands with `hundred`, else SMM2's: the
/// records carry their clears and attempts, so the hub's pick places them itself), at least one
/// castle among them when the pack has one; `course(code)` the plain body (checked against its
/// CRC-32; the course counts as dealt from then on, `played.u32`).
pub struct Archive {
    pub dir: PathBuf,
    shared: Arc<Shared>,
    /// 100 Mario's bands (true: the pack's use in 0.7.20) or SMM2's.
    pub hundred: bool,
}

/// Castles a pick that isn't a run's end may take: under 100 Mario, those past one for each run
/// the other courses left can make (`plain` of them, runs of `d`'s length), so the last run of a
/// difficulty still ends on a fresh castle; under SMM2's bands, all of them.
fn spare_castles(castles: usize, plain: usize, d: Difficulty, hundred: bool) -> usize {
    if !hundred {
        return castles;
    }
    let run = mmk_modes::hundred::Difficulty::ALL[d.index()].run_length();
    castles.saturating_sub(plain.div_ceil(run))
}

impl Archive {
    /// The pack in `dir` (its own reader; a hub with a [`Pack`] uses [`Pack::archive`]).
    pub fn open(dir: &Path) -> Archive {
        Pack::open(dir).archive()
    }

    fn records(&self, d: Difficulty, count: usize) -> Vec<Value> {
        let sh = &self.shared;
        let mut st = sh.st.lock().unwrap();
        if st.pack_use == Some(PackUse::Never) || st.missing || count == 0 {
            return Vec::new();
        }
        let fits = |st: &St, normal_easy: bool| -> Vec<usize> {
            st.entries
                .iter()
                .enumerate()
                .filter(|(_, e)| {
                    !st.played.contains(&e.data_id) && !st.offered.contains(&e.data_id)
                })
                .filter(|(_, e)| {
                    let got = difficulty_of(e.clears, e.attempts, self.hundred);
                    got == Some(d) || (normal_easy && got == Some(Difficulty::Easy))
                })
                .map(|(i, _)| i)
                .collect()
        };
        let mut pool = fits(&st, false);
        if pool.len() < count && self.hundred && d == Difficulty::Normal {
            // (100 Mario's Normal band takes Easy courses too, once its own run short)
            pool = fits(&st, true);
        }
        let (mut castles, mut plain): (Vec<usize>, Vec<usize>) =
            pool.into_iter().partition(|&i| st.entries[i].castle);
        let mut chosen = Vec::new();
        if count >= 2 && !castles.is_empty() {
            chosen.push(castles.swap_remove(0));
        }
        // (100 Mario: the other picks take a castle only while the castles left outnumber the runs
        // the courses left can make, so the last run of a difficulty still ends on a fresh one)
        while chosen.len() < count && !(castles.is_empty() && plain.is_empty()) {
            let spare = spare_castles(castles.len(), plain.len(), d, self.hundred);
            let k = (st.next_rand() % (plain.len() + spare) as u64) as usize;
            chosen.push(if k < plain.len() {
                plain.swap_remove(k)
            } else {
                castles.swap_remove(k - plain.len())
            });
        }
        let mut out = Vec::with_capacity(chosen.len());
        for i in chosen {
            let e = st.entries[i].clone();
            let Some(recs) = piece_records(sh, &mut st, e.piece) else {
                continue;
            };
            if let Some(r) = recs.get(e.at as usize) {
                let mut r = r.clone();
                if let Some(o) = r.as_object_mut() {
                    o.remove("off");
                    o.remove("len");
                    o.insert("source".into(), json!("archive"));
                }
                st.offered.insert(e.data_id);
                out.push(r);
            }
        }
        out
    }

    fn body(&self, code: &str) -> Result<Vec<u8>, String> {
        let sh = &self.shared;
        let (id, _) = smm2_code_to_data_id(code).map_err(|e| e.to_string())?;
        let mut st = sh.st.lock().unwrap();
        let e = st
            .by_id
            .get(&id)
            .map(|&i| st.entries[i].clone())
            .ok_or_else(|| format!("{code}: not in the course pack"))?;
        let name = st.pieces[e.piece as usize].clone();
        let bytes = fs::read(sh.dir.join("pieces").join(&name)).map_err(|e| e.to_string())?;
        let checked = read_piece(&bytes)
            .map_err(|e| e.to_string())
            .and_then(|recs| {
                let (r, range) = recs.get(e.at as usize).ok_or("a record gone")?;
                let body = inflate(&bytes[range.clone()], COURSE_SIZE)
                    .filter(|b| b.len() == COURSE_SIZE)
                    .ok_or("a course that doesn't inflate")?;
                let crc = num(&r["crc"]) as u32;
                if crc != 0 && crc32fast::hash(&body) != crc {
                    return Err("a course whose CRC-32 is wrong".to_string());
                }
                Ok(body)
            });
        let body = match checked {
            Ok(b) => b,
            Err(why) => {
                // (refused whole: its page is fetched again by the next download)
                eprintln!("[course-pack] {name}: {why}; refused, fetched again");
                st.drop_piece(&sh.dir, &name);
                for p in st.plan.pages.iter_mut().filter(|p| p.piece == name) {
                    p.done = false;
                    p.piece.clear();
                }
                let _ = sh.save(&st);
                return Err(format!("{code}: the course pack's piece was damaged"));
            }
        };
        if st.played.insert(id) {
            let f = fs::OpenOptions::new()
                .create(true)
                .append(true)
                .open(sh.dir.join("played.u32"));
            if let Ok(mut f) = f {
                let _ = f.write_all(&id.to_le_bytes());
            }
        }
        st.offered.remove(&id);
        if !st.announced {
            st.announced = true;
            eprintln!("[course-pack] serving courses from the course pack: {ATTRIBUTION}");
        }
        Ok(body)
    }
}

fn piece_records(sh: &Shared, st: &mut St, piece: u32) -> Option<Arc<Vec<Value>>> {
    if let Some((p, recs)) = &st.cached
        && *p == piece
    {
        return Some(recs.clone());
    }
    // (the header and the index only: the courses are read when one is dealt, and checked then)
    let mut f = fs::File::open(sh.dir.join("pieces").join(&st.pieces[piece as usize])).ok()?;
    let mut head = [0u8; HEADER];
    f.read_exact(&mut head).ok()?;
    if head[..4] != MAGIC || u32_at(&head, 4) != VERSION {
        return None;
    }
    let mut index = vec![0u8; u32_at(&head, 12) as usize];
    f.read_exact(&mut index).ok()?;
    let Ok(Value::Array(recs)) = serde_json::from_slice::<Value>(&index) else {
        return None;
    };
    let recs = Arc::new(recs);
    st.cached = Some((piece, recs.clone()));
    Some(recs)
}

impl Source for Archive {
    fn endless(&mut self, d: Difficulty, count: usize) -> Result<Vec<Value>, SourceError> {
        Ok(self.records(d, count))
    }

    fn course(&mut self, code: &str) -> Result<Vec<u8>, SourceError> {
        self.body(code).map_err(SourceError::Failed)
    }

    // (the hub's `GET /api/hub` `stock.<d>.pack` and its C status: the courses not dealt yet)
    fn stock(&mut self, d: Difficulty) -> Option<usize> {
        if self.shared.st.lock().unwrap().pack_use == Some(PackUse::Never) {
            return Some(0);
        }
        Some(stock_of(&self.shared, self.hundred)[d.index()] as usize)
    }
}

/// The packs of the hubs in this process, by their store (one hub per process in the app; the
/// tests open several).
static PACKS: Mutex<Vec<(Weak<Store>, Arc<Pack>)>> = Mutex::new(Vec::new());

/// `store`'s hub has `pack` (its routes and the C API find it).
pub fn attach(store: &Arc<Store>, pack: Arc<Pack>) {
    let mut g = PACKS.lock().unwrap();
    g.retain(|(s, _)| s.strong_count() > 0 && !std::ptr::eq(s.as_ptr(), Arc::as_ptr(store)));
    g.push((Arc::downgrade(store), pack));
}

/// The pack of `store`'s hub.
pub fn of(store: &Store) -> Option<Arc<Pack>> {
    let g = PACKS.lock().unwrap();
    g.iter()
        .find(|(s, _)| s.strong_count() > 0 && std::ptr::eq(s.as_ptr(), store))
        .map(|(_, p)| p.clone())
}

/// The pack of the process's hub (the last one started), with its store.
pub fn current() -> Option<(Arc<Store>, Arc<Pack>)> {
    let g = PACKS.lock().unwrap();
    g.iter()
        .rev()
        .find_map(|(s, p)| Some((s.upgrade()?, p.clone())))
}

/// The hub's pack: opened in `dir`, its use set, attached to `store`, and its download going on if
/// it was going when the app last stopped. The hub adds [`Pack::archive`] to its sources.
pub fn start(store: &Arc<Store>, dir: &Path, pack_use: PackUse) -> Arc<Pack> {
    let pack = Arc::new(Pack::open(dir));
    pack.set_use(pack_use);
    attach(store, pack.clone());
    if pack.should_resume() {
        eprintln!("[course-pack] the download goes on");
        let _ = pack.resume();
    }
    pack
}

/// Codes in the queue of a run that is going on (a pack delete keeps them: CRITIQUE B11).
pub fn queued(store: &Store) -> HashSet<String> {
    let g = store.inner.lock().unwrap();
    g.endless_runs
        .values()
        .flat_map(|s| s.runs.iter().chain(&s.hundred).flatten())
        .filter(|r| r.status.active)
        .flat_map(|r| r.queue.iter().cloned())
        .collect()
}

/// Delete `pack` with `store`'s runs in mind: the store's copies of pack courses already dealt go,
/// except those in a run's queue.
pub fn delete_with_store(store: &Store, pack: &Pack) -> Result<Deleted, PackError> {
    let q = queued(store);
    let d = pack.delete(&|code| q.contains(code))?;
    for code in &d.dropped {
        if store.get(code).is_some_and(|m| m.upstream) {
            let _ = store.delete(code, None, true);
        }
    }
    Ok(d)
}

/// A new size (0: delete) and use, from the routes or the C API: a larger size starts the download.
pub fn resize(
    store: &Store,
    pack: &Pack,
    courses: u32,
    pack_use: Option<PackUse>,
) -> Result<(), PackError> {
    let before = pack.status();
    let pack_use = pack_use.unwrap_or(before.pack_use);
    if courses == 0 {
        delete_with_store(store, pack)?;
        pack.set_use(pack_use);
        return Ok(());
    }
    pack.configure(courses, pack_use)?;
    if courses > before.want || before.state == PackState::Missing {
        pack.resume()?;
    }
    Ok(())
}

type Response = (u16, &'static str, Vec<u8>);

/// `/api/pack` and its actions (`hub::pack_route`: the path and the account are checked).
pub fn route(store: &Store, method: &str, parts: &[&str], body: &[u8]) -> Response {
    let json =
        |status: u16, v: Value| (status, "application/json", serde_json::to_vec(&v).unwrap());
    let err = |status: u16, msg: &str| json(status, json!({ "error": msg }));
    let Some(pack) = of(store) else {
        return match method {
            "GET" => json(
                200,
                PackStatus {
                    state: PackState::None,
                    have: 0,
                    want: 0,
                    played: 0,
                    bytes: 0,
                    total_est: 0,
                    pack_use: PackUse::Fallback,
                    error: String::new(),
                }
                .to_json(),
            ),
            _ => err(409, "this server has no course pack folder"),
        };
    };
    let done = match (method, parts) {
        ("GET", ["api", "pack"]) => return json(200, pack.status().to_json()),
        ("POST", ["api", "pack"]) => {
            let Ok(v) = serde_json::from_slice::<Value>(body) else {
                return err(
                    400,
                    "a JSON body: {\"courses\": n, \"use\": \"fallback\"|\"never\"}",
                );
            };
            let pack_use = match v.get("use").and_then(Value::as_str) {
                None => None,
                Some(u) => match use_from_name(u) {
                    Some(u) => Some(u),
                    None => return err(400, "use: fallback or never"),
                },
            };
            let Some(courses) = v["courses"].as_u64().and_then(|n| u32::try_from(n).ok()) else {
                return err(400, "courses: a number (0: none)");
            };
            resize(store, &pack, courses, pack_use)
        }
        ("POST", ["api", "pack", "cancel"]) => pack.pause(),
        ("POST", ["api", "pack", "resume"]) => pack.resume(),
        ("DELETE", ["api", "pack"]) => {
            return match delete_with_store(store, &pack) {
                Ok(d) => json(200, json!({"removed": d.removed, "kept": d.kept})),
                Err(e) => err(500, &e.to_string()),
            };
        }
        _ => return err(404, "no such route"),
    };
    match done {
        Ok(()) => json(202, pack.status().to_json()),
        Err(e) => err(409, &e.to_string()),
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
        // every year: /rows pages spread over the whole dataset, none twice
        let rows: Vec<u64> = bigger
            .pages
            .iter()
            .filter(|p| p.band == ROWS_BAND)
            .map(|p| p.offset)
            .collect();
        assert_eq!(rows.len(), 25 * ROWS_PER_UNIT as usize);
        assert_eq!(rows.iter().collect::<HashSet<_>>().len(), rows.len());
        let late = rows.iter().filter(|&&o| o > ROWS_TOTAL / 2).count();
        assert!(late > rows.len() / 4 && late < rows.len() * 3 / 4, "{late}");
        // a band's pages never twice either
        for b in 0..7u8 {
            let offs: Vec<u64> = bigger
                .pages
                .iter()
                .filter(|p| p.band == b && !p.castle)
                .map(|p| p.offset)
                .collect();
            assert_eq!(offs.iter().collect::<HashSet<_>>().len(), offs.len());
            assert!(offs.iter().all(|&o| o < totals[b as usize]));
        }
    }

    #[test]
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
        let mut v = ok.clone();
        v["name"] = json!("my SHIT level");
        assert!(!keep(&v));
        let mut v = ok.clone();
        v["description"] = json!("Shitake mushrooms (a word inside a word is fine)");
        assert!(keep(&v));
    }

    #[test]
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
        let mut longer = bytes.clone();
        longer.push(0);
        assert!(matches!(read_piece(&longer), Err(PackError::Corrupt(_))));
        let mut count = bytes.clone();
        count[8] = 2;
        assert!(matches!(read_piece(&count), Err(PackError::Corrupt(_))));
    }

    #[test]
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

    #[test]
    fn rate_limit_headers() {
        assert_eq!(retry_after(Some(" 12 "), None), Some(12));
        assert_eq!(
            retry_after(None, Some("\"api\";r=0;t=41")),
            Some(41),
            "Hugging Face's RateLimit header"
        );
        assert_eq!(retry_after(Some("soon"), None), None);
        assert_eq!(retry_after(None, None), None);
    }

    #[test]
    fn bands_and_difficulties() {
        assert_eq!(band_of(100.0), 0);
        assert_eq!(band_of(66.0), 0);
        assert_eq!(band_of(65.9), 1);
        assert_eq!(band_of(4.0), 5);
        assert_eq!(band_of(2.99), 6);
        // 100 Mario: fail rates 0-34 / 35-74 / 75-95 / 96-100
        assert_eq!(difficulty_of(70, 100, true), Some(Difficulty::Easy));
        assert_eq!(difficulty_of(40, 100, true), Some(Difficulty::Normal));
        assert_eq!(difficulty_of(5, 100, true), Some(Difficulty::Expert));
        assert_eq!(difficulty_of(4, 100, true), Some(Difficulty::SuperExpert));
        // SMM2: clear rates 34 / 12 / 3
        assert_eq!(difficulty_of(34, 100, false), Some(Difficulty::Easy));
        assert_eq!(difficulty_of(12, 100, false), Some(Difficulty::Normal));
        assert_eq!(difficulty_of(3, 100, false), Some(Difficulty::Expert));
        assert_eq!(difficulty_of(2, 100, false), Some(Difficulty::SuperExpert));
        assert_eq!(difficulty_of(2, 19, false), None);
        // shares: every course of a size goes to a band
        assert_eq!((0..7).map(|b| share(1000, b)).sum::<u32>(), 1000);
        assert_eq!(band_target(1500, 0, 0), 143);
        assert_eq!(band_target(1500, 1, 0), 215);
        // castles: one per run of the band's 100 Mario difficulty, plus half (Easy runs are 8 long,
        // Normal's and Expert's 16, Super Expert's 6)
        assert_eq!(castle_target(1000, 0, 0), 27);
        assert_eq!(castle_target(1000, 0, 1), 14);
        assert_eq!(castle_target(1000, 0, 4), 14);
        assert_eq!(castle_target(1000, 0, 5), 36);
        assert_eq!(castle_target(1000, 0, 6), 36);
        // a 10,000-course pack: Super Expert's two bands hold a castle for every run and more
        let se: u32 = (5..7).map(|b| castle_target(10_000, 9, b)).sum();
        let se_runs = (5..7)
            .map(|b| band_target(10_000, 9, b))
            .sum::<u32>()
            .div_ceil(6);
        assert!(se >= se_runs * 3 / 2, "{se} castles for {se_runs} runs");
    }

    #[test]
    fn castles_are_kept_for_the_runs_ends() {
        // Super Expert (runs of 6): 60 courses left make 10 runs, so 10 of 12 castles are kept
        assert_eq!(spare_castles(12, 60, Difficulty::SuperExpert, true), 2);
        assert_eq!(spare_castles(10, 60, Difficulty::SuperExpert, true), 0);
        // Easy (runs of 8): 7 courses left are one more run
        assert_eq!(spare_castles(3, 7, Difficulty::Easy, true), 2);
        // only castles left: all of them
        assert_eq!(spare_castles(4, 0, Difficulty::Normal, true), 4);
        // SMM2's bands (no castle end): any
        assert_eq!(spare_castles(3, 60, Difficulty::SuperExpert, false), 3);
    }

    #[test]
    fn permutations_never_repeat() {
        for n in [1u64, 2, 7, 100, 1000, 266_097] {
            let seen: HashSet<u64> = (0..n.min(5000))
                .map(|j| permuted(j, n, 42, 3).unwrap())
                .collect();
            assert_eq!(seen.len() as u64, n.min(5000));
            assert!(seen.iter().all(|&x| x < n));
            assert_eq!(permuted(n, n, 42, 3), None);
        }
    }

    // ---- against a stand-in for Hugging Face's viewer ----

    mod mock {
        use super::*;
        use std::sync::atomic::AtomicUsize;

        /// The dataset the stand-in serves: `ROWS` rows, every 5th a castle, clear rates spread
        /// over every band, some disliked / Auto / unrated.
        pub const ROWS: u64 = 40_000;

        fn body_b64() -> &'static str {
            static B: std::sync::OnceLock<String> = std::sync::OnceLock::new();
            B.get_or_init(|| {
                let body = Course::blank("M1").to_bytes().unwrap();
                let mut z =
                    flate2::write::ZlibEncoder::new(Vec::new(), flate2::Compression::default());
                z.write_all(&body).unwrap();
                let z = z.finish().unwrap();
                b64(&z)
            })
        }

        pub fn b64(b: &[u8]) -> String {
            const T: &[u8; 64] =
                b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            let mut s = String::new();
            for c in b.chunks(3) {
                let n = (c[0] as u32) << 16
                    | (*c.get(1).unwrap_or(&0) as u32) << 8
                    | *c.get(2).unwrap_or(&0) as u32;
                for i in 0..4 {
                    if i <= c.len() {
                        s.push(T[(n >> (18 - 6 * i)) as usize & 63] as char);
                    } else {
                        s.push('=');
                    }
                }
            }
            s
        }

        pub fn row(i: u64) -> Value {
            let h = mix(i);
            // (clear rates: a spread with every band, the scarce ones too)
            let rate = [80, 50, 30, 20, 8, 4, 1][(h % 7) as usize] as u64;
            let attempts = 20 + h % 300;
            let clears = attempts * rate / 100;
            let auto = i.is_multiple_of(23);
            json!({
                "data_id": 3_000_004 + i, "name": format!("Course {i}"), "description": "",
                "uploaded": 1_561_673_016u64 + i * 60, "gamestyle": i % 5, "theme": if i.is_multiple_of(5) { 2 } else { i % 4 * 3 % 10 },
                "difficulty": 1, "tag1": if auto { 5 } else { 1 }, "tag2": 4, "world_record": 30000,
                "clears": clears, "attempts": attempts, "clear_rate": clears as f64 * 100.0 / attempts as f64,
                "plays": if i.is_multiple_of(11) { 3 } else { 40 }, "likes": if i.is_multiple_of(13) { 0 } else { 9 },
                "boos": 2, "uploader_pid": format!("{}", 1000 + i % 500), "level_data": body_b64(),
            })
        }

        fn decode(s: &str) -> String {
            let b = s.as_bytes();
            let mut out = Vec::new();
            let mut i = 0;
            while i < b.len() {
                if b[i] == b'%' && i + 2 < b.len() {
                    out.push(
                        u8::from_str_radix(std::str::from_utf8(&b[i + 1..i + 3]).unwrap(), 16)
                            .unwrap(),
                    );
                    i += 3;
                } else {
                    out.push(b[i]);
                    i += 1;
                }
            }
            String::from_utf8(out).unwrap()
        }

        /// The stand-in's behaviour.
        #[derive(Default)]
        pub struct Script {
            /// Requests answered so far (all kinds), and their URLs with the time.
            pub n: AtomicUsize,
            pub log: Mutex<Vec<(Instant, String, Option<String>)>>,
            /// Answer the requests numbered here (1-based) with this status (and Retry-After).
            pub fail: Mutex<HashMap<usize, (u16, Option<u64>)>>,
            /// Every /filter request answers this status (0: no).
            pub filter_status: std::sync::atomic::AtomicU16,
            /// Every request answers 503 while set.
            pub down: AtomicBool,
            /// Wait this long before answering request number `.0`.
            pub slow: Mutex<Option<(usize, Duration)>>,
        }

        pub struct Mock {
            pub base: String,
            pub script: Arc<Script>,
        }

        pub fn start() -> Mock {
            let server = Arc::new(tiny_http::Server::http("127.0.0.1:0").unwrap());
            let base = format!("http://{}", server.server_addr().to_ip().unwrap());
            let script = Arc::new(Script::default());
            for _ in 0..4 {
                let (server, script) = (server.clone(), script.clone());
                std::thread::spawn(move || {
                    for req in server.incoming_requests() {
                        let url = req.url().to_string();
                        let auth = req
                            .headers()
                            .iter()
                            .find(|h| h.field.equiv("authorization") || h.field.equiv("cookie"))
                            .map(|h| h.value.to_string());
                        let k = script.n.fetch_add(1, Ordering::SeqCst) + 1;
                        script
                            .log
                            .lock()
                            .unwrap()
                            .push((Instant::now(), url.clone(), auth));
                        if let Some((at, d)) = *script.slow.lock().unwrap()
                            && at == k
                        {
                            std::thread::sleep(d);
                        }
                        let (status, body, wait) = answer(&script, k, &url);
                        let mut resp =
                            tiny_http::Response::from_data(body).with_status_code(status);
                        if let Some(w) = wait {
                            resp.add_header(
                                tiny_http::Header::from_bytes("Retry-After", w.to_string())
                                    .unwrap(),
                            );
                        }
                        let _ = req.respond(resp);
                    }
                });
            }
            Mock { base, script }
        }

        fn answer(script: &Script, k: usize, url: &str) -> (u16, Vec<u8>, Option<u64>) {
            if script.down.load(Ordering::SeqCst) {
                return (503, b"{}".to_vec(), None);
            }
            if let Some(&(s, w)) = script.fail.lock().unwrap().get(&k) {
                return (s, b"{\"error\":\"scripted\"}".to_vec(), w);
            }
            let q: HashMap<String, String> = url
                .split_once('?')
                .map(|(_, q)| q)
                .unwrap_or("")
                .split('&')
                .filter_map(|kv| kv.split_once('='))
                .map(|(k, v)| (k.to_string(), decode(v)))
                .collect();
            let offset: u64 = q["offset"].parse().unwrap();
            let length: u64 = q["length"].parse().unwrap();
            if length > 100 {
                return (422, b"{}".to_vec(), None);
            }
            let path = url.split('?').next().unwrap();
            let page = |rows: Vec<Value>, total: u64, partial: bool| {
                let rows: Vec<Value> = rows
                    .into_iter()
                    .enumerate()
                    .map(|(i, r)| json!({"row_idx": offset + i as u64, "row": r, "truncated_cells": []}))
                    .collect();
                (
                    200,
                    serde_json::to_vec(&json!({"rows": rows, "num_rows_total": total,
                    "num_rows_per_page": 100, "partial": partial}))
                    .unwrap(),
                    None,
                )
            };
            if q["dataset"] == USERS {
                let w = &q["where"];
                let rows = w
                    .split(" OR ")
                    .filter_map(|p| p.strip_prefix("\"pid\"='")?.strip_suffix('\''))
                    .map(|pid| {
                        json!({"pid": pid, "name": format!("Maker {pid}"),
                                      "data_id": 0x1000 + pid.parse::<u64>().unwrap()})
                    })
                    .collect();
                return page(rows, 1, false);
            }
            if path.ends_with("/rows") {
                // (every offset of the real dataset: rows past the stand-in's own are made too)
                let rows = (offset..(offset + length).min(ROWS_TOTAL))
                    .map(row)
                    .collect();
                return page(rows, ROWS_TOTAL, false);
            }
            let fs = script.filter_status.load(Ordering::SeqCst);
            if fs != 0 {
                return (fs, b"{}".to_vec(), None);
            }
            // /filter: QUALITY AND the band [AND castle], over the first half (the index is partial)
            let w = &q["where"];
            let lo = w.split("\"clear_rate\">=").nth(1).map_or(0.0, |s| {
                s.split(' ').next().unwrap().parse::<f64>().unwrap()
            });
            let hi = w.split("\"clear_rate\"<").nth(1).map_or(101.0, |s| {
                s.split(' ').next().unwrap().parse::<f64>().unwrap()
            });
            let castle = w.contains("\"theme\"=2");
            let all: Vec<Value> = (0..ROWS / 2)
                .map(row)
                .filter(|r| {
                    let rate = r["clear_rate"].as_f64().unwrap();
                    rated(r) && rate >= lo && rate < hi && (!castle || r["theme"] == 2)
                })
                .collect();
            let total = all.len() as u64;
            let rows = all
                .into_iter()
                .skip(offset as usize)
                .take(length as usize)
                .collect();
            page(rows, total, true)
        }

        /// HTTP to the stand-in (the real client's code path, plain HTTP).
        pub fn http() -> HttpMaker {
            Arc::new(|| Box::new(HfHttp::new()))
        }

        pub fn fast() -> Tuning {
            Tuning {
                interval: Duration::from_millis(15),
                backoff: [5, 10, 20].map(Duration::from_millis),
                pause_retry: Duration::from_millis(300),
                busy: Duration::from_millis(50),
                busy_max: Duration::from_millis(200),
            }
        }

        pub fn urls(script: &Script) -> Vec<String> {
            script
                .log
                .lock()
                .unwrap()
                .iter()
                .map(|l| l.1.clone())
                .collect()
        }
    }

    fn tmp(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("mmk-pack-{name}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        d
    }

    fn open(dir: &Path, m: &mock::Mock) -> Pack {
        Pack::open_with(dir, &m.base, mock::fast(), mock::http())
    }

    /// Download to the end (or `secs`).
    fn finish(p: &Pack, secs: u64) {
        p.resume().unwrap();
        assert!(p.wait_idle(Duration::from_secs(secs)), "{:?}", p.status());
    }

    fn page_urls(script: &mock::Script) -> Vec<String> {
        mock::urls(script)
            .into_iter()
            .filter(|u| {
                !u.contains("mm2_user") && !u.contains("length=1&") && !u.ends_with("length=1")
            })
            .collect()
    }

    #[test]
    fn downloads_a_pack_with_every_band_and_castles_paced_without_a_token() {
        let m = mock::start();
        let dir = tmp("full");
        // (the pace is measured where the requests start: the stand-in's own clock sees them late
        // when its threads are slow to be scheduled)
        struct Timed(HfHttp, Arc<Mutex<Vec<Instant>>>);
        impl Http for Timed {
            fn get(&mut self, url: &str) -> Result<(u16, Vec<u8>, Option<u64>), String> {
                self.1.lock().unwrap().push(Instant::now());
                self.0.get(url)
            }
        }
        let starts = Arc::new(Mutex::new(Vec::new()));
        let s2 = starts.clone();
        let p = Pack::open_with(
            &dir,
            &m.base,
            mock::fast(),
            Arc::new(move || Box::new(Timed(HfHttp::new(), s2.clone()))),
        );
        p.configure(1000, PackUse::Fallback).unwrap();
        finish(&p, 60);
        let s = p.status();
        assert_eq!(s.state, PackState::Ready, "{s:?}");
        // (castle pages may keep castles past a full band: at most the bands' castle shares more)
        let castles: u32 = (0..7).map(|b| castle_target(1000, 0, b)).sum();
        assert!(s.have >= 950 && s.have <= 1000 + castles, "{s:?}");
        let st = p.shared.st.lock().unwrap();
        let (n, c) = st.counts();
        for b in 0..7 {
            assert!(n[b] >= 135, "band {b}: {n:?}");
            assert!(
                c[b] >= castle_target(1000, 0, b),
                "castles of band {b}: {c:?}"
            );
        }
        // every year: /rows pages came first and gave courses
        let from_rows: u32 = st
            .plan
            .pages
            .iter()
            .filter(|p| p.band == ROWS_BAND)
            .map(|p| p.kept)
            .sum();
        assert!(from_rows > 150, "{from_rows}");
        // checks: no Auto, unrated, disliked rows, no data ID twice, a maker name on each
        let ids: HashSet<u32> = st.entries.iter().map(|e| e.data_id).collect();
        assert_eq!(ids.len(), st.entries.len());
        for e in &st.entries {
            let i = (e.data_id - 3_000_004) as u64;
            assert!(
                !i.is_multiple_of(23) && !i.is_multiple_of(11) && !i.is_multiple_of(13),
                "{i}"
            );
        }
        drop(st);
        let log = m.script.log.lock().unwrap();
        assert!(log.iter().all(|l| l.2.is_none()), "no token, no cookie");
        drop(log);
        for w in starts.lock().unwrap().windows(2) {
            // (the clock is read a moment after the pace's own: a microsecond's slack)
            assert!(
                w[1] - w[0] + Duration::from_millis(1) >= mock::fast().interval,
                "paced"
            );
        }
        let mut a = p.archive();
        let recs = a.endless(Difficulty::Easy, 10).unwrap();
        assert_eq!(recs.len(), 10);
        assert!(
            recs.iter().any(|r| r["theme"] == 2),
            "a castle in every batch"
        );
        assert!(recs.iter().all(|r| {
            r["uploader"]["name"]
                .as_str()
                .unwrap()
                .starts_with("Maker ")
        }));
        assert!(recs.iter().all(|r| r["source"] == "archive"));
        eprintln!(
            "mock pack: {} courses, {} bytes ({} per course), {} requests",
            s.have,
            s.bytes,
            s.bytes / s.have as u64,
            m.script.n.load(Ordering::SeqCst)
        );
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn the_archive_deals_each_course_once_by_band_and_checks_it() {
        let m = mock::start();
        let dir = tmp("archive");
        let p = open(&dir, &m);
        p.configure(700, PackUse::Fallback).unwrap();
        finish(&p, 60);
        let before = p.stock(true);
        let mut a = p.archive();
        let mut seen = HashSet::new();
        for d in Difficulty::ALL {
            let recs = a.endless(d, 5).unwrap();
            assert!(!recs.is_empty(), "{d:?}");
            for r in recs {
                let (cl, at) = (num(&r["clears"]) as u32, num(&r["attempts"]) as u32);
                assert_eq!(difficulty_of(cl, at, true), Some(d), "{r}");
                let code = r["course_id"].as_str().unwrap().to_string();
                assert!(seen.insert(code.clone()));
                let meta = crate::upstream::listed_of(&r, None).unwrap().meta;
                assert_eq!(meta.code.replace('-', ""), code, "the store's code form");
                let body = a.course(&code).unwrap();
                assert_eq!(body.len(), COURSE_SIZE);
                Course::parse(&body).unwrap();
            }
        }
        // dealt: counted, kept across a restart, never offered again
        let after = p.stock(true);
        assert_eq!(before.iter().sum::<u32>() - after.iter().sum::<u32>(), 20);
        assert_eq!(p.status().played, 20);
        drop(a);
        let p2 = open(&dir, &m);
        assert_eq!(p2.status().played, 20);
        let mut a2 = p2.archive();
        for d in Difficulty::ALL {
            for r in a2.endless(d, 50).unwrap() {
                assert!(!seen.contains(r["course_id"].as_str().unwrap()));
            }
        }
        // "Never": nothing from the pack
        p2.set_use(PackUse::Never);
        assert!(
            p2.archive()
                .endless(Difficulty::Easy, 5)
                .unwrap()
                .is_empty()
        );
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_damaged_piece_is_refused_whole_and_fetched_again() {
        let m = mock::start();
        let dir = tmp("damage");
        let p = open(&dir, &m);
        p.configure(300, PackUse::Fallback).unwrap();
        finish(&p, 60);
        let have = p.status().have;
        let pieces: Vec<PathBuf> = fs::read_dir(dir.join("pieces"))
            .unwrap()
            .map(|e| e.unwrap().path())
            .collect();
        // a header damaged: refused when the pack opens
        let mut b = fs::read(&pieces[0]).unwrap();
        b[13] ^= 0x40;
        fs::write(&pieces[0], &b).unwrap();
        drop(p);
        let p = open(&dir, &m);
        assert!(p.status().have < have);
        assert_eq!(p.status().state, PackState::Paused);
        let n = m.script.n.load(Ordering::SeqCst);
        finish(&p, 60);
        assert_eq!(p.status().state, PackState::Ready);
        // (full again; castles kept past a full band the first time may not all come back, as
        // the bands filled meanwhile)
        assert!(
            p.status().have >= have.min(300) - 5,
            "{have} {:?}",
            p.status()
        );
        // (only that page again, and its makers: up to 100 of them, 40 a request)
        let again = m.script.n.load(Ordering::SeqCst) - n;
        assert!((2..=4).contains(&again), "{again}");
        // a course's bytes damaged: its CRC-32 refuses the piece when it is dealt
        let name = {
            let st = p.shared.st.lock().unwrap();
            st.pieces[st.entries[0].piece as usize].clone()
        };
        let path = dir.join("pieces").join(&name);
        let mut b = fs::read(&path).unwrap();
        let recs = read_piece(&b).unwrap();
        let (r, range) = &recs[0];
        let code = r["course_id"].as_str().unwrap().to_string();
        // (a stored block's byte flipped: the stream still inflates, the body differs)
        let z = inflate(&b[range.clone()], COURSE_SIZE).unwrap();
        let mut body = z.clone();
        body[0x100] ^= 1;
        let mut enc = flate2::write::ZlibEncoder::new(Vec::new(), flate2::Compression::default());
        enc.write_all(&body).unwrap();
        let bad_z = enc.finish().unwrap();
        let mut recs2: Vec<(Value, Vec<u8>)> = recs
            .iter()
            .map(|(r, rg)| (r.clone(), b[rg.clone()].to_vec()))
            .collect();
        recs2[0].1 = bad_z;
        b = write_piece(&recs2);
        fs::write(&path, &b).unwrap();
        let mut a = p.archive();
        assert!(a.course(&code).is_err());
        assert!(!path.exists(), "refused whole");
        assert_eq!(p.status().state, PackState::Paused);
        finish(&p, 60);
        assert_eq!(p.status().state, PackState::Ready);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn grows_inside_one_unit_by_the_pages_it_skipped() {
        // (integration: a 300-course pack grown to 1000 - the same unit - got no more courses)
        let m = mock::start();
        let dir = tmp("inunit");
        let p = open(&dir, &m);
        p.configure(300, PackUse::Fallback).unwrap();
        finish(&p, 60);
        let have1 = p.status().have;
        assert!((300..700).contains(&have1), "{have1}");
        p.configure(1000, PackUse::Fallback).unwrap();
        finish(&p, 60);
        let all = page_urls(&m.script);
        assert_eq!(
            all.iter().collect::<HashSet<_>>().len(),
            all.len(),
            "no page twice"
        );
        let have2 = p.status().have;
        assert!(have2 >= 950, "{have1} then {have2}");
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn grows_by_the_difference_shrinks_from_the_end_and_deletes_but_keeps_queued_courses() {
        let m = mock::start();
        let dir = tmp("size");
        let p = open(&dir, &m);
        p.configure(1000, PackUse::Fallback).unwrap();
        finish(&p, 60);
        let first: HashSet<String> = page_urls(&m.script).into_iter().collect();
        let have1 = p.status().have;
        p.configure(2000, PackUse::Fallback).unwrap();
        finish(&p, 60);
        let all = page_urls(&m.script);
        assert_eq!(
            all.iter().collect::<HashSet<_>>().len(),
            all.len(),
            "no page twice"
        );
        assert!(all.len() > first.len());
        let have2 = p.status().have;
        assert!(have2 >= 1900, "{have2}");
        let bytes2 = p.status().bytes;
        p.configure(1000, PackUse::Fallback).unwrap();
        let s = p.status();
        assert_eq!(s.state, PackState::Ready);
        assert_eq!(s.have, have1, "the first unit's pieces stay");
        assert!(s.bytes < bytes2);
        // a run's queue holds a pack course already dealt; another dealt one isn't queued
        let store = Arc::new(Store::open(dir.join("server")).unwrap());
        attach(&store, Arc::new(open(&dir, &m)));
        let p = of(&store).unwrap();
        let mut a = p.archive();
        let recs = a.endless(Difficulty::Easy, 2).unwrap();
        let mut codes = Vec::new();
        for r in &recs {
            let meta = crate::upstream::listed_of(r, None).unwrap().meta;
            let body = a.course(r["course_id"].as_str().unwrap()).unwrap();
            store.import(&body, meta.clone()).unwrap();
            codes.push(meta.code);
        }
        {
            let mut g = store.inner.lock().unwrap();
            let mut save = mmk_modes::endless::EndlessSave::default();
            let mut run = mmk_modes::endless::RunRecord::new(100, 0, 1);
            run.queue.push(codes[0].clone());
            save.hundred[0] = Some(run);
            g.endless_runs.insert("M".into(), save);
        }
        let q = HashMap::new();
        let r = crate::hub::route(&store, "DELETE", &["api", "pack"], &q, Some("M"), b"").unwrap();
        assert_eq!(r.0, 200);
        let v: Value = serde_json::from_slice(&r.2).unwrap();
        assert_eq!(v["kept"], 1);
        assert_eq!(v["removed"].as_u64().unwrap(), have1 as u64 - 1);
        assert!(store.get(&codes[0]).is_some(), "the queued course stays");
        assert!(store.data(&codes[0]).is_ok());
        assert!(store.get(&codes[1]).is_none(), "the other one goes");
        assert_eq!(p.status().state, PackState::None);
        assert!(!dir.join("pieces").exists() && !dir.join("pack.json").exists());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn busy_waits_for_retry_after_and_failures_pause_then_go_on() {
        let m = mock::start();
        let dir = tmp("busy");
        let p = open(&dir, &m);
        p.configure(200, PackUse::Fallback).unwrap();
        // the 16th request (the first page after the 15 totals... 14 totals: the 2nd page) is a 429
        m.script.fail.lock().unwrap().insert(16, (429, Some(1)));
        finish(&p, 60);
        assert_eq!(p.status().state, PackState::Ready);
        let log = m.script.log.lock().unwrap();
        let gap = log[16].0 - log[15].0;
        assert!(gap >= Duration::from_millis(990), "{gap:?}");
        assert_eq!(log[16].1, log[15].1, "the same page again");
        drop(log);
        // 5xx: three tries more, then paused with a sentence; it goes on by itself
        let dir2 = tmp("down");
        let p = open(&dir2, &m);
        p.configure(200, PackUse::Fallback).unwrap();
        m.script.down.store(true, Ordering::SeqCst);
        p.resume().unwrap();
        let until = Instant::now() + Duration::from_secs(10);
        while p.status().state != PackState::Paused && Instant::now() < until {
            std::thread::sleep(Duration::from_millis(5));
        }
        let s = p.status();
        assert_eq!(s.state, PackState::Paused);
        assert!(s.error.contains("isn't answering"), "{s:?}");
        m.script.down.store(false, Ordering::SeqCst);
        assert!(p.wait_idle(Duration::from_secs(60)));
        assert_eq!(p.status().state, PackState::Ready);
        assert!(p.status().error.is_empty());
        let _ = fs::remove_dir_all(&dir);
        let _ = fs::remove_dir_all(&dir2);
    }

    #[test]
    fn filter_refused_three_times_falls_back_to_rows() {
        let m = mock::start();
        let dir = tmp("fallback");
        let p = open(&dir, &m);
        // totals are known (a pack from before); every /filter page answers 422 from now on
        {
            let mut st = p.shared.st.lock().unwrap();
            st.exists = true;
            st.plan = Plan {
                seed: 5,
                want: 1000,
                totals: vec![3000; 14],
                pages: Vec::new(),
            };
            st.plan.totals.push(mock::ROWS);
        }
        p.configure(1000, PackUse::Fallback).unwrap();
        m.script.filter_status.store(422, Ordering::SeqCst);
        finish(&p, 60);
        let st = p.shared.st.lock().unwrap();
        assert!(st.filter_off);
        assert!(st.plan.pages.iter().all(|p| p.done));
        assert!(
            st.pieces.iter().any(|n| n.starts_with('x')),
            "{:?}",
            st.pieces
        );
        assert!(st.entries.len() >= 950, "{}", st.entries.len());
        drop(st);
        let pack_json: Value =
            serde_json::from_slice(&fs::read(dir.join("pack.json")).unwrap()).unwrap();
        assert_eq!(pack_json["filter_off"], true);
        let _ = fs::remove_dir_all(&dir);
    }

    /// The stand-in through HTTP that never hears back from `/filter` (the timeout, at once).
    struct FilterTimesOut(HfHttp);

    impl Http for FilterTimesOut {
        fn get(&mut self, url: &str) -> Result<(u16, Vec<u8>, Option<u64>), String> {
            if url.contains("/filter?") && !url.contains("mm2_user") {
                return Err("timeout: global".into());
            }
            self.0.get(url)
        }
    }

    #[test]
    fn filter_failing_on_the_totals_uses_the_measured_ones_and_rows() {
        // a 5xx on every /filter request, the totals' too (the viewer's index down, /rows up)
        let m = mock::start();
        let dir = tmp("totals5xx");
        let p = open(&dir, &m);
        p.configure(200, PackUse::Fallback).unwrap();
        m.script.filter_status.store(500, Ordering::SeqCst);
        finish(&p, 60);
        let s = p.status();
        assert_eq!(s.state, PackState::Ready, "{s:?}");
        let st = p.shared.st.lock().unwrap();
        assert_eq!(st.plan.totals[..7], MEASURED[..], "the measured totals");
        assert!(st.entries.len() >= 150, "{}", st.entries.len());
        drop(st);
        let totals_asked = mock::urls(&m.script)
            .iter()
            .filter(|u| u.contains("/filter?") && u.ends_with("length=1"))
            .count();
        assert_eq!(
            totals_asked, 3,
            "three totals tried, then the measured ones"
        );
        let _ = fs::remove_dir_all(&dir);
        // no answer in time from /filter (a cold index query): the same
        let m = mock::start();
        let dir = tmp("totalstimeout");
        let p = Pack::open_with(
            &dir,
            &m.base,
            mock::fast(),
            Arc::new(|| Box::new(FilterTimesOut(HfHttp::new()))),
        );
        p.configure(200, PackUse::Fallback).unwrap();
        finish(&p, 60);
        let s = p.status();
        assert_eq!(s.state, PackState::Ready, "{s:?}");
        assert!(p.shared.st.lock().unwrap().entries.len() >= 150);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn pause_and_resume_and_the_routes() {
        let m = mock::start();
        let dir = tmp("routes");
        let store = Arc::new(Store::open(dir.join("server")).unwrap());
        let q = HashMap::new();
        let call = |method: &str, parts: &[&str], body: &[u8]| {
            let r = crate::hub::route(&store, method, parts, &q, Some("M"), body).unwrap();
            (r.0, serde_json::from_slice::<Value>(&r.2).unwrap())
        };
        // no pack folder: none
        assert_eq!(call("GET", &["api", "pack"], b"").1["state"], "none");
        assert_eq!(call("POST", &["api", "pack"], b"{\"courses\":1000}").0, 409);
        attach(&store, Arc::new(open(&dir.join("coursepack"), &m)));
        assert_eq!(
            crate::hub::route(&store, "GET", &["api", "pack"], &q, None, b"")
                .unwrap()
                .0,
            401
        );
        let (s, v) = call("GET", &["api", "pack"], b"");
        assert_eq!((s, v["state"].as_str()), (200, Some("none")));
        assert_eq!(v["license"], LICENSE);
        assert!(
            v["attribution"]
                .as_str()
                .unwrap()
                .contains("TheGreatRambler")
        );
        assert_eq!(
            call("POST", &["api", "pack"], b"{\"courses\":\"many\"}").0,
            400
        );
        assert_eq!(
            call(
                "POST",
                &["api", "pack"],
                b"{\"courses\":10,\"use\":\"always\"}"
            )
            .0,
            400
        );
        // a slow answer, so the pause lands mid-download
        *m.script.slow.lock().unwrap() = Some((18, Duration::from_millis(400)));
        let (s, v) = call(
            "POST",
            &["api", "pack"],
            b"{\"courses\":700,\"use\":\"never\"}",
        );
        assert_eq!(s, 202);
        assert_eq!(v["want"], 700);
        assert_eq!(v["use"], "never");
        while m.script.n.load(Ordering::SeqCst) < 18 {
            std::thread::sleep(Duration::from_millis(5));
        }
        assert_eq!(call("POST", &["api", "pack", "cancel"], b"").0, 202);
        let p = of(&store).unwrap();
        assert!(p.wait_idle(Duration::from_secs(10)));
        let (_, v) = call("GET", &["api", "pack"], b"");
        assert_eq!(v["state"], "paused");
        let n = m.script.n.load(Ordering::SeqCst);
        std::thread::sleep(Duration::from_millis(100));
        assert_eq!(
            m.script.n.load(Ordering::SeqCst),
            n,
            "nothing asked while paused"
        );
        assert!(
            !p.should_resume(),
            "paused by the player: not resumed at the next start"
        );
        assert_eq!(call("POST", &["api", "pack", "resume"], b"").0, 202);
        assert!(p.wait_idle(Duration::from_secs(60)));
        let (_, v) = call("GET", &["api", "pack"], b"");
        assert_eq!(v["state"], "ready");
        assert!(v["bytes"].as_u64().unwrap() > 0);
        // 0: deleted
        let (s, v) = call("POST", &["api", "pack"], b"{\"courses\":0}");
        assert_eq!((s, v["state"].as_str()), (202, Some("none")));
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn missing_pieces_show_as_missing_and_come_back() {
        let m = mock::start();
        let dir = tmp("missing");
        let p = open(&dir, &m);
        p.configure(200, PackUse::Fallback).unwrap();
        finish(&p, 60);
        drop(p);
        fs::remove_dir_all(dir.join("pieces")).unwrap();
        let p = open(&dir, &m);
        assert_eq!(p.status().state, PackState::Missing);
        assert!(p.archive().endless(Difficulty::Easy, 3).unwrap().is_empty());
        finish(&p, 60);
        assert_eq!(p.status().state, PackState::Ready);
        let _ = fs::remove_dir_all(&dir);
    }

    /// The child of [`killed_mid_download_then_resumed`]: downloads until it is killed.
    #[test]
    #[ignore = "run by killed_mid_download_then_resumed in a process of its own"]
    fn child_downloader() {
        let (Ok(dir), Ok(base)) = (
            std::env::var("MMK_PACK_CHILD_DIR"),
            std::env::var("MMK_PACK_CHILD_BASE"),
        ) else {
            return;
        };
        let p = Pack::open_with(Path::new(&dir), &base, mock::fast(), mock::http());
        p.configure(1000, PackUse::Fallback).unwrap();
        p.resume().unwrap();
        p.wait_idle(Duration::from_secs(120));
    }

    #[test]
    fn killed_mid_download_then_resumed() {
        let m = mock::start();
        let dir = tmp("kill");
        // the 25th request takes long: the process is killed while it waits
        *m.script.slow.lock().unwrap() = Some((25, Duration::from_secs(30)));
        let mut child = std::process::Command::new(std::env::current_exe().unwrap())
            .args([
                "--exact",
                "pack::tests::child_downloader",
                "--ignored",
                "--nocapture",
            ])
            .env("MMK_PACK_CHILD_DIR", &dir)
            .env("MMK_PACK_CHILD_BASE", &m.base)
            .stdout(std::process::Stdio::null())
            .stderr(std::process::Stdio::null())
            .spawn()
            .unwrap();
        let until = Instant::now() + Duration::from_secs(60);
        while m.script.n.load(Ordering::SeqCst) < 25 && Instant::now() < until {
            std::thread::sleep(Duration::from_millis(5));
        }
        child.kill().unwrap();
        child.wait().unwrap();
        // a piece killed half written
        fs::create_dir_all(dir.join("pieces")).unwrap();
        fs::write(dir.join("pieces").join("r-100.mmkp.part"), b"MMKP\x01").unwrap();
        *m.script.slow.lock().unwrap() = None;
        let before: Vec<String> = page_urls(&m.script);
        let done_before: Vec<PlannedPage> = {
            let v: Value =
                serde_json::from_slice(&fs::read(dir.join("pack.json")).unwrap()).unwrap();
            v["pages"]
                .as_array()
                .unwrap()
                .iter()
                .filter_map(PlannedPage::from_json)
                .filter(|p| p.done)
                .collect()
        };
        assert!(!done_before.is_empty());
        let p = open(&dir, &m);
        assert!(
            !dir.join("pieces").join("r-100.mmkp.part").exists(),
            "stray .part deleted"
        );
        assert!(p.should_resume(), "it was downloading: it goes on");
        assert_eq!(p.status().state, PackState::Paused);
        let have = p.status().have;
        finish(&p, 60);
        assert_eq!(p.status().state, PackState::Ready);
        assert!(p.status().have > have);
        // nothing done was fetched again; the page being fetched when killed was
        let after = page_urls(&m.script)[before.len()..].to_vec();
        for d in done_before.iter().filter(|d| !d.piece.is_empty()) {
            assert!(
                !after
                    .iter()
                    .any(|u| u.contains(&format!("offset={}&", d.offset))
                        && (d.band == ROWS_BAND) == u.contains("/rows?")),
                "{d:?} fetched again"
            );
        }
        assert_eq!(
            after.first(),
            before.last(),
            "the killed request again first"
        );
        let _ = fs::remove_dir_all(&dir);
    }

    /// The real thing, small: `MMK_PACK_REAL=<courses>` (at most 200) downloads from Hugging Face
    /// at the real pace into `MMK_PACK_REAL_DIR` (or a temporary folder) and reports.
    #[test]
    #[ignore = "network: MMK_PACK_REAL=200 cargo test -p mmk-server real_hugging_face -- --ignored --nocapture"]
    fn real_hugging_face() {
        let Some(n) = std::env::var("MMK_PACK_REAL")
            .ok()
            .and_then(|s| s.parse::<u32>().ok())
        else {
            return;
        };
        let n = n.min(200);
        let dir = std::env::var("MMK_PACK_REAL_DIR").map_or_else(|_| tmp("real"), PathBuf::from);
        let p = Pack::open(&dir);
        p.configure(n, PackUse::Fallback).unwrap();
        let t = Instant::now();
        p.resume().unwrap();
        assert!(p.wait_idle(Duration::from_secs(1800)));
        let s = p.status();
        let st = p.shared.st.lock().unwrap();
        let (bands, castles) = st.counts();
        let pages: Vec<_> = st.plan.pages.iter().filter(|p| p.seen > 0).collect();
        let named = st.entries.len();
        eprintln!(
            "REAL: {:?} in {:?}; {} courses, {} bytes on disk ({} per course); bands {bands:?}, castles {castles:?}; \
             pages fetched {} ({} /rows, kept {}), totals {:?}",
            s.state,
            t.elapsed(),
            s.have,
            s.bytes,
            s.bytes / s.have.max(1) as u64,
            pages.len(),
            pages.iter().filter(|p| p.band == ROWS_BAND).count(),
            pages.iter().map(|p| p.kept).sum::<u32>(),
            st.plan.totals
        );
        let _ = named;
        drop(st);
        let mut a = p.archive();
        let recs = a.endless(Difficulty::Normal, 3).unwrap();
        for r in &recs {
            eprintln!(
                "REAL sample: {} {} by {:?}, uploaded {}",
                r["course_id"], r["name"], r["uploader"], r["uploaded"]
            );
            assert_eq!(
                a.course(r["course_id"].as_str().unwrap()).unwrap().len(),
                COURSE_SIZE
            );
        }
        assert_eq!(s.state, PackState::Ready);
    }
}
