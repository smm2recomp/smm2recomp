//! OpenCourse World as the hub's feed (0.7.20; the contract is `recomp/docs/course-supply.md`,
//! WP4): its public REST API, read without logging in (OWNER_DECISIONS 5), paced and cached. No
//! token is ever sent (the source has none to send: no `Authorization`, `Nex` or `U` header, no
//! cookie), no NEX request is made, and the player's OCW Endless run (its seed, lives,
//! leaderboard) is never touched.
//!
//! - The catalogue: `GET <base>/api/latest/courses?size=100&offset=<n>` (public; newest first by
//!   row id, so pages shift as courses are uploaded: a course seen again replaces its record with
//!   the newer statistics, gaps are fine; a course's `id` is its code, the data ID decoded from
//!   it; `style` and `theme` are names). It is walked a page at a time, only when a difficulty
//!   asks for courses the catalogue doesn't have (at most [`PAGES_PER_SEARCH`] pages a search),
//!   from where the last walk stopped, and again from the newest after [`REWALK_S`] once it has
//!   reached the end. Kept ([`record_of`]): `endless` and not `deleted`, a data ID of at least
//!   1,000,000,000 (OCW's uploads: no dump ID), an upload time. The catalogue is kept in the
//!   folder the hub gives ([`Ocw::with_catalogue`]; the hub's `cache/`, which iOS doesn't back up:
//!   it can all be asked for again): `ocw-catalogue.json` (where the walk is) and
//!   `ocw-catalogue.jsonl` (one record a line, appended per page, the last line of a data ID
//!   winning; written again whole when most lines are stale), so a restart walks on rather than
//!   from the start.
//! - Banding: clears and `tries` (OCW's attempts), with the pick's own rule
//!   ([`Difficulty::from_stats`]); fewer than 20 tries: unrated, given only once the catalogue
//!   has been walked to its end and the difficulty has nothing rated left. OCW gives every upload
//!   Nintendo's class 0, so its class is not used. A search gives the difficulty's courses in a
//!   random order, each at most once per process (the hub skips the ones it holds).
//! - Files: `GET <files>/level_data/<data_id>` (public; the game's 0x5C000 file, decrypted with
//!   the key table found in the game as TGRCode's are). A course OCW no longer has (404) leaves
//!   the catalogue.
//! - Pacing: one request at a time (no second client: [`Source::another`] is None, so everything
//!   goes through the hub's one fetcher thread), at least [`INTERVAL_S`] from one request's start
//!   to the next's whatever the hub's own interval is; a 429 / 503 answers busy with its
//!   Retry-After, and nothing is asked before that has passed. Listings and files have separate
//!   time limits ([`LIST_TIMEOUT_S`], [`FILE_TIMEOUT_S`]): OCW's healthy files took 5-6.3 s (#61);
//!   what counts as slow for the feed's state is the hub's (`mmk_modes::supply::SLOW_LIST_MS`,
//!   `SLOW_FILE_MS`), and a slow answer is logged here against the same numbers.
//! - `/api` is HTTPS only on OCW's production server (CRITIQUE B14: `routerHttp` has it only with
//!   `EnableApiDevUser`): the catalogue is always asked for over `https://<domain>`, whatever
//!   scheme the feed names; files follow the feed's scheme (`/level_data` is on both ports). With
//!   an `ip` in ocw-config.json (feed `ocw:https://<domain>@<ip>`) every connection goes to that
//!   address (and its port, when it names one, in place of the URL's, as `netcfg.c` does for the
//!   game's own connection) while the domain stays the Host and the name TLS checks.

use std::collections::{HashMap, HashSet};
use std::io::Write;
use std::net::{IpAddr, SocketAddr};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use mmk_formats::course_id::smm2_code_to_data_id;
use mmk_modes::endless::Difficulty;
use mmk_modes::supply::{SLOW_FILE_MS, SLOW_LIST_MS};
use serde_json::{Value, json};
use ureq::unversioned::resolver::{ResolvedSocketAddrs, Resolver};
use ureq::unversioned::transport::{DefaultConnector, NextTimeout};

use crate::upstream::{Source, SourceError};

/// OCW's uploads have data IDs from here (`course_data_id START 1000000000` in its schema).
pub const UPLOAD_ID_START: u32 = 1_000_000_000;
/// Seconds from one request's start to the next's, at least.
pub const INTERVAL_S: u64 = 3;
/// Courses per catalogue page (OCW's most: `size` is capped at 100).
pub const PAGE: usize = 100;
/// Catalogue pages a search walks at most before it gives what the catalogue has.
pub const PAGES_PER_SEARCH: usize = 5;
/// Once walked to the end, the catalogue is walked again from the newest after this long.
pub const REWALK_S: u64 = 12 * 3600;
/// A catalogue page's time limit (a page of 100 is about 100-200 KB).
pub const LIST_TIMEOUT_S: u64 = 30;
/// A course file's time limit (OCW decompresses and encrypts each one as it is asked for).
pub const FILE_TIMEOUT_S: u64 = 60;
/// The catalogue's files in the folder given ([`Ocw::with_catalogue`]).
pub const CATALOGUE: &str = "ocw-catalogue.json";
pub const CATALOGUE_LINES: &str = "ocw-catalogue.jsonl";
/// Sent with every request (no account, nothing of the player's).
pub const USER_AGENT: &str = "SMM2Recomp (100 Mario; +https://github.com/smm2recomp/smm2recomp)";

/// OCW's style names (`orm/course.go` `CourseStyle`) in TGRCode's `game_style` order.
const STYLES: [&str; 5] = ["SMB1", "SMB3", "SMW", "NSMBU", "SM3DW"];
/// OCW's theme names (`CourseTheme`) in the game's order (2: Castle).
const THEMES: [&str; 10] = [
    "Ground",
    "Underground",
    "Castle",
    "Airship",
    "Underwater",
    "Ghost House",
    "Snow",
    "Desert",
    "Sky",
    "Forest",
];

/// OCW's public API as a course source.
pub struct Ocw {
    /// `https://<domain>`: the catalogue's (the API is HTTPS only).
    pub base: String,
    /// An address to connect to instead of the domain's (ocw-config.json `ip`).
    pub ip: Option<String>,
    /// Where `/level_data` is asked for: the feed's own scheme and domain.
    files: String,
    agent: ureq::Agent,
    interval: Duration,
    /// The last request's start; nothing before this (a busy answer's Retry-After).
    last: Option<Instant>,
    not_before: Option<Instant>,
    catalogue: Catalogue,
    /// Data IDs a search gave already (this process).
    given: HashSet<u32>,
    rng: u64,
}

impl Ocw {
    /// The source for the feed `ocw:<base>[@<ip>]`, with a catalogue kept in memory only (see
    /// [`Ocw::with_catalogue`]).
    pub fn new(base: &str, ip: Option<&str>) -> Self {
        let base = base.trim_end_matches('/');
        let host = base
            .strip_prefix("https://")
            .or_else(|| base.strip_prefix("http://"))
            .unwrap_or(base);
        let files = if base.starts_with("http://") || base.starts_with("https://") {
            base.to_string()
        } else {
            format!("https://{host}")
        };
        Self::with_bases(&format!("https://{host}"), &files, ip)
    }

    /// The source with the API and the files at bases of its own (a test's stand-in, or a
    /// self-hosted OCW with `EnableApiDevUser`, whose `/api` answers on plain HTTP too).
    pub fn with_bases(api: &str, files: &str, ip: Option<&str>) -> Self {
        let pinned = ip.and_then(|s| {
            let p = Pinned::parse(s);
            if p.is_none() {
                eprintln!("[ocw] ip {s:?} is not an address: the domain is looked up as usual");
            }
            p
        });
        let config = ureq::Agent::config_builder()
            .http_status_as_error(false)
            .max_redirects(0)
            .user_agent(USER_AGENT)
            .build();
        let agent = match pinned {
            Some(p) => ureq::Agent::with_parts(config, DefaultConnector::new(), p),
            None => config.into(),
        };
        let mut seed = [0u8; 8];
        let _ = getrandom::fill(&mut seed);
        let base = api.trim_end_matches('/').to_string();
        Self {
            catalogue: Catalogue::new(None, &base),
            base,
            ip: ip.map(str::to_string),
            files: files.trim_end_matches('/').to_string(),
            agent,
            interval: Duration::from_secs(INTERVAL_S),
            last: None,
            not_before: None,
            given: HashSet::new(),
            rng: u64::from_le_bytes(seed) | 1,
        }
    }

    /// Keep the catalogue in `dir` (made if missing): read back what an earlier start walked
    /// (unless it was another server's), and written as it grows.
    pub fn with_catalogue(mut self, dir: &Path) -> Self {
        self.catalogue = Catalogue::open(dir, &self.base);
        self
    }

    /// Between two requests' starts, at least (tests; [`INTERVAL_S`] otherwise).
    pub fn with_interval(mut self, interval: Duration) -> Self {
        self.interval = interval;
        self
    }

    /// Courses the catalogue holds.
    pub fn catalogue_len(&self) -> usize {
        self.catalogue.courses.len()
    }

    /// One request: after this source's last one by its interval (and any Retry-After); a 429 /
    /// 503 is busy, any other status but 200 a failure.
    fn get(&mut self, url: &str, timeout: Duration, limit: u64) -> Result<Vec<u8>, SourceError> {
        let now = Instant::now();
        let mut at = self.last.map_or(now, |t| t + self.interval);
        if let Some(nb) = self.not_before {
            at = at.max(nb);
        }
        if at > now {
            std::thread::sleep(at - now);
        }
        let t0 = Instant::now();
        self.last = Some(t0);
        self.not_before = None;
        let failed = |e: String| SourceError::Failed(format!("{url}: {e}"));
        let mut resp = self
            .agent
            .get(url)
            .config()
            .timeout_global(Some(timeout))
            .build()
            .call()
            .map_err(|e| failed(e.to_string()))?;
        match resp.status().as_u16() {
            200 => {}
            429 | 503 => {
                let after = resp
                    .headers()
                    .get("retry-after")
                    .and_then(|v| v.to_str().ok())
                    .and_then(|v| v.trim().parse::<u64>().ok())
                    .map(Duration::from_secs);
                if let Some(a) = after {
                    self.not_before = Some(Instant::now() + a);
                }
                return Err(SourceError::Busy(after));
            }
            st => return Err(failed(format!("HTTP {st}"))),
        }
        let body = resp
            .body_mut()
            .with_config()
            .limit(limit)
            .read_to_vec()
            .map_err(|e| failed(e.to_string()))?;
        let ms = t0.elapsed().as_millis() as u64;
        let slow = if url.contains("/level_data/") {
            SLOW_FILE_MS
        } else {
            SLOW_LIST_MS
        };
        if ms > slow {
            eprintln!("[ocw] {url}: {ms} ms (slow)");
        }
        Ok(body)
    }

    /// Whether the catalogue has pages to walk now: not walked to the end yet, or walked long
    /// enough ago to look for new uploads.
    fn walk_due(&self) -> bool {
        !self.catalogue.walked || now_s().saturating_sub(self.catalogue.walk_started) >= REWALK_S
    }

    /// The next page of the walk, into the catalogue.
    fn walk_page(&mut self) -> Result<(), SourceError> {
        let c = &mut self.catalogue;
        if c.walked || c.next_offset == 0 {
            c.walked = false;
            c.next_offset = 0;
            c.walk_started = now_s();
        }
        let url = format!(
            "{}/api/latest/courses?size={PAGE}&offset={}",
            self.base, self.catalogue.next_offset
        );
        let body = self.get(&url, Duration::from_secs(LIST_TIMEOUT_S), 8 << 20)?;
        let page: Vec<Value> = serde_json::from_slice(&body)
            .map_err(|e| SourceError::Failed(format!("{url}: {e}")))?;
        let (new, kept) = self.catalogue.add_page(&page);
        let c = &mut self.catalogue;
        if page.len() < PAGE {
            c.walked = true;
        } else {
            c.next_offset += PAGE as u64;
        }
        c.save_state();
        eprintln!(
            "[ocw] catalogue page at {}: {} courses, {kept} kept, {new} new ({} held{})",
            c.next_offset,
            page.len(),
            c.courses.len(),
            if c.walked { ", walked to the end" } else { "" }
        );
        Ok(())
    }

    /// Up to `count` courses of the catalogue for `d` not given yet, in a random order
    /// (`unrated`: courses with too few tries to band).
    fn pick(&mut self, d: Option<Difficulty>, count: usize) -> Vec<u32> {
        let mut ids: Vec<u32> = self
            .catalogue
            .courses
            .iter()
            .filter(|(id, r)| !self.given.contains(id) && band_of(r) == d)
            .map(|(&id, _)| id)
            .collect();
        ids.sort_unstable(); // (the map's order is not the same from run to run)
        for i in (1..ids.len()).rev() {
            let j = (self.next_rand() % (i as u64 + 1)) as usize;
            ids.swap(i, j);
        }
        ids.truncate(count);
        ids
    }

    fn next_rand(&mut self) -> u64 {
        // (xorshift64*)
        self.rng ^= self.rng >> 12;
        self.rng ^= self.rng << 25;
        self.rng ^= self.rng >> 27;
        self.rng.wrapping_mul(0x2545_F491_4F6C_DD1D)
    }
}

/// The difficulty band of a catalogue record (None: unrated).
fn band_of(r: &Value) -> Option<Difficulty> {
    Difficulty::from_stats(
        r["clears"].as_u64().unwrap_or(0),
        r["attempts"].as_u64().unwrap_or(0),
    )
}

/// An OCW course object (`/api/latest/courses`, `orm/course.go`) as the record the hub imports
/// (TGRCode's shape: `course_id`, `data_id`, `name`, `description`, `uploader{name, code}`,
/// `game_style`, `theme`, `uploaded`, `plays`, `clears`, `attempts` (OCW's `tries`), `likes`,
/// `boos`); None: not one to deal (deleted, not for Endless, not an OCW upload, no upload time).
pub fn record_of(course: &Value) -> Option<Value> {
    if course["deleted"].as_bool().unwrap_or(false) || !course["endless"].as_bool()? {
        return None;
    }
    let (data_id, maker) = smm2_code_to_data_id(course["id"].as_str()?).ok()?;
    if maker || data_id < UPLOAD_ID_START {
        return None;
    }
    // (a stats-only row OCW made for a course it was told about has no upload time: Go's zero
    // time, year 1)
    let uploaded = unix_of(course["created"].as_str()?).filter(|&t| t > 0)?;
    let code: String = course["id"]
        .as_str()?
        .chars()
        .filter(|&c| c != '-')
        .map(|c| c.to_ascii_uppercase())
        .collect();
    let n = |k: &str| course[k].as_u64().unwrap_or(0);
    let mut r = json!({
        "course_id": code,
        "data_id": data_id,
        "name": course["title"].as_str().unwrap_or_default(),
        "description": course["description"].as_str().unwrap_or_default(),
        "uploader": {
            "name": course["owner"]["username"].as_str().unwrap_or_default(),
            "code": course["owner_id"].as_str().unwrap_or_default().replace('-', ""),
        },
        "uploaded": uploaded,
        "plays": n("plays"),
        "clears": n("clears"),
        "attempts": n("tries"),
        "likes": n("likes"),
        "boos": n("boos"),
    });
    // (an unknown name is left out: the course file has its own style, and the theme then reads
    // as 0, not a castle)
    let pos = |names: &[&str], k: &str| {
        let s = course[k].as_str()?;
        names.iter().position(|&n| n == s)
    };
    if let Some(i) = pos(&STYLES, "style") {
        r["game_style"] = json!(i);
    }
    if let Some(i) = pos(&THEMES, "theme") {
        r["theme"] = json!(i);
    }
    Some(r)
}

/// Seconds since 1970 of an RFC 3339 time as Go writes it (`2025-11-02T10:00:00Z`,
/// `2025-11-02T10:00:00.123456+02:00`); None: not one.
fn unix_of(s: &str) -> Option<i64> {
    let b = s.as_bytes();
    if b.len() < 20 || b[4] != b'-' || b[7] != b'-' || b[10] != b'T' {
        return None;
    }
    let num = |r: std::ops::Range<usize>| -> Option<i64> { s.get(r)?.parse().ok() };
    let (y, mo, d) = (num(0..4)?, num(5..7)?, num(8..10)?);
    let (h, mi, sec) = (num(11..13)?, num(14..16)?, num(17..19)?);
    if !(1..=12).contains(&mo) || !(1..=31).contains(&d) || h > 23 || mi > 59 || sec > 60 {
        return None;
    }
    let mut rest = &s[19..];
    if let Some(frac) = rest.strip_prefix('.') {
        rest = frac.trim_start_matches(|c: char| c.is_ascii_digit());
    }
    let offset = match rest {
        "Z" | "z" => 0,
        _ if rest.len() == 6 && (rest.starts_with('+') || rest.starts_with('-')) => {
            let sign = if rest.starts_with('-') { -1 } else { 1 };
            let oh: i64 = rest.get(1..3)?.parse().ok()?;
            let om: i64 = rest.get(4..6)?.parse().ok()?;
            sign * (oh * 3600 + om * 60)
        }
        _ => return None,
    };
    // (days from civil: H. Hinnant's algorithm)
    let y = if mo <= 2 { y - 1 } else { y };
    let era = y.div_euclid(400);
    let yoe = y - era * 400;
    let mp = (mo + 9) % 12;
    let doy = (153 * mp + 2) / 5 + d - 1;
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    let days = era * 146_097 + doe - 719_468;
    Some(days * 86_400 + h * 3600 + mi * 60 + sec - offset)
}

fn now_s() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0, |d| d.as_secs())
}

/// The catalogue of OCW's courses seen so far (records by data ID) and where its walk is.
struct Catalogue {
    /// None: in memory only.
    dir: Option<PathBuf>,
    /// The API base it was walked on (another server's catalogue is not used).
    base: String,
    courses: HashMap<u32, Value>,
    /// The next page's offset; the walk reached the end; when the walk began (Unix seconds).
    next_offset: u64,
    walked: bool,
    walk_started: u64,
    /// Lines in `ocw-catalogue.jsonl` (stale ones included).
    lines: usize,
}

impl Catalogue {
    fn new(dir: Option<PathBuf>, base: &str) -> Self {
        Self {
            dir,
            base: base.to_string(),
            courses: HashMap::new(),
            next_offset: 0,
            walked: false,
            walk_started: 0,
            lines: 0,
        }
    }

    /// The catalogue kept in `dir`; an empty one when there is none, it is another server's, or
    /// it can't be read.
    fn open(dir: &Path, base: &str) -> Self {
        let _ = std::fs::create_dir_all(dir);
        let mut c = Self::new(Some(dir.to_path_buf()), base);
        let state: Value = std::fs::read(dir.join(CATALOGUE))
            .ok()
            .and_then(|b| serde_json::from_slice(&b).ok())
            .unwrap_or(Value::Null);
        if state["format"] != 1 || state["base"].as_str() != Some(base) {
            if !state.is_null() {
                eprintln!("[ocw] the catalogue kept was another server's: started again");
            }
            let _ = std::fs::remove_file(dir.join(CATALOGUE_LINES));
            return c;
        }
        c.next_offset = state["next_offset"].as_u64().unwrap_or(0);
        c.walked = state["walked"].as_bool().unwrap_or(false);
        c.walk_started = state["walk_started"].as_u64().unwrap_or(0);
        if let Ok(text) = std::fs::read_to_string(dir.join(CATALOGUE_LINES)) {
            for line in text.lines() {
                c.lines += 1;
                // (a line cut short by a crash is skipped)
                let Ok(v) = serde_json::from_str::<Value>(line) else {
                    continue;
                };
                let Some(id) = v["data_id"].as_u64().map(|i| i as u32) else {
                    continue;
                };
                if v["gone"] == true {
                    c.courses.remove(&id);
                } else {
                    c.courses.insert(id, v);
                }
            }
        }
        eprintln!(
            "[ocw] catalogue: {} courses kept, walk at {}{}",
            c.courses.len(),
            c.next_offset,
            if c.walked { " (walked to the end)" } else { "" }
        );
        c
    }

    /// A page's courses into the catalogue (kept ones; one seen before takes the newer
    /// statistics) -> (new, kept).
    fn add_page(&mut self, page: &[Value]) -> (usize, usize) {
        let mut new = 0;
        let mut lines = Vec::new();
        for r in page.iter().filter_map(record_of) {
            let id = r["data_id"].as_u64().unwrap_or(0) as u32;
            if self.courses.get(&id) == Some(&r) {
                continue;
            }
            lines.push(r.to_string());
            if self.courses.insert(id, r).is_none() {
                new += 1;
            }
        }
        let kept = page.iter().filter(|c| record_of(c).is_some()).count();
        self.append(&lines);
        (new, kept)
    }

    /// A course OCW no longer has.
    fn remove(&mut self, id: u32) {
        if self.courses.remove(&id).is_some() {
            self.append(&[json!({"data_id": id, "gone": true}).to_string()]);
        }
    }

    fn append(&mut self, lines: &[String]) {
        let Some(dir) = &self.dir else { return };
        if lines.is_empty() {
            return;
        }
        // (written whole again once most lines are stale: a course seen on many walks)
        if self.lines + lines.len() > 2 * self.courses.len() + 1000 {
            self.rewrite();
            return;
        }
        let r = std::fs::OpenOptions::new()
            .create(true)
            .append(true)
            .open(dir.join(CATALOGUE_LINES))
            .and_then(|mut f| f.write_all((lines.join("\n") + "\n").as_bytes()));
        match r {
            Ok(()) => self.lines += lines.len(),
            Err(e) => eprintln!("[ocw] catalogue: {e}"),
        }
    }

    fn rewrite(&mut self) {
        let Some(dir) = &self.dir else { return };
        let mut ids: Vec<&u32> = self.courses.keys().collect();
        ids.sort_unstable();
        let mut text = String::new();
        for id in &ids {
            text += &self.courses[id].to_string();
            text.push('\n');
        }
        let part = dir.join(format!("{CATALOGUE_LINES}.part"));
        match std::fs::write(&part, text)
            .and_then(|()| std::fs::rename(&part, dir.join(CATALOGUE_LINES)))
        {
            Ok(()) => self.lines = ids.len(),
            Err(e) => eprintln!("[ocw] catalogue: {e}"),
        }
    }

    fn save_state(&self) {
        let Some(dir) = &self.dir else { return };
        let state = json!({
            "format": 1, "base": self.base, "next_offset": self.next_offset,
            "walked": self.walked, "walk_started": self.walk_started,
        });
        let part = dir.join(format!("{CATALOGUE}.part"));
        if let Err(e) = std::fs::write(&part, state.to_string())
            .and_then(|()| std::fs::rename(&part, dir.join(CATALOGUE)))
        {
            eprintln!("[ocw] catalogue: {e}");
        }
    }
}

/// ocw-config.json's `ip`: every connection goes there (its port, if it names one, in place of
/// the URL's), the URL's host staying the name sent and checked.
#[derive(Debug)]
struct Pinned {
    ip: IpAddr,
    port: Option<u16>,
}

impl Pinned {
    fn parse(s: &str) -> Option<Self> {
        let s = s.trim();
        if let Ok(a) = s.parse::<SocketAddr>() {
            return Some(Self {
                ip: a.ip(),
                port: Some(a.port()),
            });
        }
        s.trim_start_matches('[')
            .trim_end_matches(']')
            .parse::<IpAddr>()
            .ok()
            .map(|ip| Self { ip, port: None })
    }
}

impl Resolver for Pinned {
    fn resolve(
        &self,
        uri: &ureq::http::Uri,
        _config: &ureq::config::Config,
        _timeout: NextTimeout,
    ) -> Result<ResolvedSocketAddrs, ureq::Error> {
        let port =
            self.port
                .or_else(|| uri.port_u16())
                .unwrap_or(if uri.scheme_str() == Some("http") {
                    80
                } else {
                    443
                });
        let mut v = self.empty();
        v.push(SocketAddr::new(self.ip, port));
        Ok(v)
    }
}

impl Source for Ocw {
    fn endless(&mut self, d: Difficulty, count: usize) -> Result<Vec<Value>, SourceError> {
        // the catalogue's courses of the band; while it has too few, a few more pages of the walk
        let mut failed = None;
        let mut pages = 0;
        while self.pick(Some(d), count).len() < count && pages < PAGES_PER_SEARCH && self.walk_due()
        {
            pages += 1;
            if let Err(e) = self.walk_page() {
                failed = Some(e);
                break;
            }
        }
        let mut ids = self.pick(Some(d), count);
        if ids.len() < count && self.catalogue.walked {
            // (nothing rated of the band left anywhere in OCW's list: unrated ones, which the
            // hub deals last)
            let more = self.pick(None, count - ids.len());
            ids.extend(more);
        }
        if ids.is_empty()
            && let Some(e) = failed
        {
            return Err(e);
        }
        self.given.extend(ids.iter().copied());
        Ok(ids
            .iter()
            .filter_map(|id| self.catalogue.courses.get(id).cloned())
            .collect())
    }

    fn course(&mut self, code: &str) -> Result<Vec<u8>, SourceError> {
        let (id, maker) = smm2_code_to_data_id(code)
            .map_err(|_| SourceError::Failed(format!("{code}: not a course code")))?;
        if maker || id < UPLOAD_ID_START {
            return Err(SourceError::Failed(format!(
                "{code}: not an OpenCourse World upload"
            )));
        }
        let url = format!("{}/level_data/{id}", self.files);
        match self.get(&url, Duration::from_secs(FILE_TIMEOUT_S), 1 << 20) {
            Err(SourceError::Failed(e)) if e.ends_with("HTTP 404") => {
                self.catalogue.remove(id);
                Err(SourceError::Failed(e))
            }
            r => r,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use mmk_formats::course_id::smm2_data_id_to_code;
    use std::sync::{Arc, Mutex};

    fn course(data_id: u32, endless: bool, deleted: bool) -> Value {
        rated(data_id, endless, deleted, 30, 120)
    }

    /// A course as OCW's `/api/latest/courses` writes it (ocw-server `orm/course.go`: "id" is the
    /// course code - the data ID is decoded from it - style and theme are names, the owner is
    /// preloaded), with its clears and tries.
    fn rated(data_id: u32, endless: bool, deleted: bool, clears: u64, tries: u64) -> Value {
        json!({
            "id": smm2_data_id_to_code(data_id, false), "owner_id": "XXX-XXX-XXX",
            "owner": {"id": "XXX-XXX-XXX", "username": "maker1", "login_provider": "discord",
                "country": "AU", "image_url": "", "maker_points": 0, "maker_likes": 0,
                "mii": null, "stats": null},
            "player_results": [],
            "title": "Castle run", "description": "d", "created": "2025-11-02T10:00:00Z",
            "style": "SMB1", "theme": "Castle", "tag1": 0, "tag2": 0, "upload_time": 35000,
            "clear_condition": 0, "clear_condition_magnitude": 0, "deleted": deleted,
            "plays": 40, "tries": tries, "deaths": 90, "clears": clears, "likes": 4, "boos": 1,
            "like_ratio": 0.8, "boo_ratio": 0.2, "clear_rate": 25.0, "endless": endless, "comment_count": 0
        })
    }

    #[test]
    fn ocw_courses_become_records() {
        let r = record_of(&course(1_000_000_614, true, false)).unwrap();
        assert_eq!(r["data_id"], 1_000_000_614);
        assert_eq!(
            r["course_id"],
            smm2_data_id_to_code(1_000_000_614, false).replace('-', "")
        );
        assert_eq!(r["attempts"], 120);
        assert_eq!(r["clears"], 30);
        assert_eq!(r["uploader"]["name"], "maker1");
        assert_eq!(r["uploader"]["code"], "XXXXXXXXX");
        assert_eq!(r["game_style"], 0);
        assert_eq!(r["theme"], 2);
        assert_eq!(r["uploaded"], 1_762_077_600);
        assert!(
            record_of(&course(1_000_000_614, false, false)).is_none(),
            "not for Endless"
        );
        assert!(
            record_of(&course(1_000_000_614, true, true)).is_none(),
            "deleted"
        );
        assert!(
            record_of(&course(3_000_004, true, false)).is_none(),
            "not an OCW upload"
        );
        let mut stats_only = course(1_000_000_615, true, false);
        stats_only["created"] = json!("0001-01-01T00:00:00Z");
        assert!(record_of(&stats_only).is_none(), "no upload time");
        let mut maker = course(1_000_000_616, true, false);
        maker["id"] = json!(smm2_data_id_to_code(1_000_000_616, true));
        assert!(record_of(&maker).is_none(), "a maker code");
        let mut odd = course(1_000_000_617, true, false);
        odd["style"] = json!("Unknown");
        odd["theme"] = json!("Ghost House");
        let r = record_of(&odd).unwrap();
        assert!(r.get("game_style").is_none());
        assert_eq!(r["theme"], 5);
        // the record is one the hub's fetcher reads
        let l = crate::upstream::listed_of(&r, None).unwrap();
        assert_eq!(l.meta.data_id, 1_000_000_617);
        assert_eq!(l.meta.code, smm2_data_id_to_code(1_000_000_617, false));
        assert_eq!(l.meta.theme, 5);
    }

    #[test]
    fn go_times_read() {
        assert_eq!(unix_of("1970-01-01T00:00:00Z"), Some(0));
        assert_eq!(unix_of("2025-11-02T10:00:00Z"), Some(1_762_077_600));
        assert_eq!(
            unix_of("2025-11-02T12:00:00.123456789+02:00"),
            Some(1_762_077_600)
        );
        assert_eq!(unix_of("2024-02-29T00:00:00-01:30"), Some(1_709_170_200));
        assert!(unix_of("0001-01-01T00:00:00Z").unwrap() < 0);
        assert_eq!(unix_of("2025-13-02T10:00:00Z"), None);
        assert_eq!(unix_of("yesterday"), None);
        assert_eq!(unix_of("2025-11-02T10:00:00"), None);
    }

    #[test]
    fn the_api_is_asked_over_https() {
        let o = Ocw::new("http://ocw.example/", None);
        assert_eq!(o.base, "https://ocw.example");
        assert_eq!(o.files, "http://ocw.example");
        let o = Ocw::new("https://ocw.example", Some("203.0.113.7:6000"));
        assert_eq!(o.base, "https://ocw.example");
        assert_eq!(o.files, "https://ocw.example");
        assert_eq!(o.ip.as_deref(), Some("203.0.113.7:6000"));
        let p = Pinned::parse("203.0.113.7:6000").unwrap();
        assert_eq!((p.ip, p.port), ("203.0.113.7".parse().unwrap(), Some(6000)));
        let p = Pinned::parse("::1").unwrap();
        assert_eq!((p.ip, p.port), ("::1".parse().unwrap(), None));
        assert!(Pinned::parse("ocw.example").is_none());
    }

    /// One request the stand-in saw.
    #[derive(Clone, Debug)]
    struct Seen {
        url: String,
        host: String,
        at: Instant,
        /// Header names, lower case.
        headers: Vec<String>,
    }

    /// A stand-in for OCW's server (`/api/latest/courses` as `api/datastore.go` answers it:
    /// newest first, `deleted = False` only, `size` at most 100; `/level_data/<data id>`).
    #[derive(Default)]
    struct Mock {
        /// Newest first (as `ORDER BY id DESC`).
        courses: Vec<Value>,
        files: HashMap<u32, Vec<u8>>,
        seen: Vec<Seen>,
        /// Uploaded at the head before each catalogue page is answered (pages shift).
        uploads: Vec<Value>,
        uploads_per_page: usize,
        /// Statuses answered (with a Retry-After of 1) before the next requests go through.
        busy: u32,
    }

    fn serve(mock: Arc<Mutex<Mock>>) -> u16 {
        let server = tiny_http::Server::http("127.0.0.1:0").unwrap();
        let port = server.server_addr().to_ip().unwrap().port();
        std::thread::spawn(move || {
            for req in server.incoming_requests() {
                let mut m = mock.lock().unwrap();
                m.seen.push(Seen {
                    url: req.url().to_string(),
                    host: req
                        .headers()
                        .iter()
                        .find(|h| h.field.equiv("host"))
                        .map(|h| h.value.to_string())
                        .unwrap_or_default(),
                    at: Instant::now(),
                    headers: req
                        .headers()
                        .iter()
                        .map(|h| h.field.as_str().as_str().to_ascii_lowercase())
                        .collect(),
                });
                if m.busy > 0 {
                    m.busy -= 1;
                    let h = tiny_http::Header::from_bytes("Retry-After", "1").unwrap();
                    let _ = req.respond(
                        tiny_http::Response::from_string("busy")
                            .with_status_code(429)
                            .with_header(h),
                    );
                    continue;
                }
                let url = req.url().to_string();
                let (path, query) = url.split_once('?').unwrap_or((&url, ""));
                let q: HashMap<&str, &str> =
                    query.split('&').filter_map(|p| p.split_once('=')).collect();
                if path == "/api/latest/courses" {
                    for _ in 0..m.uploads_per_page {
                        if m.uploads.is_empty() {
                            break;
                        }
                        let c = m.uploads.remove(0);
                        m.courses.insert(0, c);
                    }
                    let size = q
                        .get("size")
                        .and_then(|s| s.parse().ok())
                        .unwrap_or(10usize);
                    let offset: usize = q.get("offset").and_then(|s| s.parse().ok()).unwrap_or(0);
                    let page: Vec<&Value> = m
                        .courses
                        .iter()
                        .filter(|c| c["deleted"] == false)
                        .skip(offset)
                        .take(size.min(100))
                        .collect();
                    let body = serde_json::to_vec(&page).unwrap();
                    let _ = req.respond(tiny_http::Response::from_data(body));
                } else if let Some(id) = path.strip_prefix("/level_data/") {
                    match id.parse::<u32>().ok().and_then(|i| m.files.get(&i)) {
                        Some(f) => {
                            let _ = req.respond(tiny_http::Response::from_data(f.clone()));
                        }
                        None => {
                            let _ = req.respond(tiny_http::Response::empty(404));
                        }
                    }
                } else {
                    let _ = req.respond(tiny_http::Response::empty(404));
                }
            }
        });
        port
    }

    fn tmp(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("mmk-ocw-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        d
    }

    /// The source against the stand-in, quickly paced.
    fn ocw_at(port: u16) -> Ocw {
        let base = format!("http://127.0.0.1:{port}");
        Ocw::with_bases(&base, &base, None).with_interval(Duration::from_millis(20))
    }

    /// `n` courses from `first` (newest first), every fifth not for Endless, every seventh a dump
    /// ID, clear rates spread over the bands.
    fn catalogue(first: u32, n: u32) -> Vec<Value> {
        (0..n)
            .rev()
            .map(|i| {
                let id = first + i;
                let (clears, tries) = match i % 4 {
                    0 => (50, 100), // Easy (50 %)
                    1 => (20, 100), // Normal (20 %)
                    2 => (5, 100),  // Expert (5 %)
                    _ => (1, 100),  // Super Expert (1 %)
                };
                let mut c = rated(id, i % 5 != 4, false, clears, tries);
                if i % 7 == 6 {
                    c["id"] = json!(smm2_data_id_to_code(3_000_004 + i, false));
                }
                c
            })
            .collect()
    }

    #[test]
    fn catalogue_pages_shift_and_dedupe() {
        let mock = Arc::new(Mutex::new(Mock::default()));
        mock.lock().unwrap().courses = catalogue(UPLOAD_ID_START + 10, 250);
        // (30 new uploads arrive while it walks: 10 before each page)
        mock.lock().unwrap().uploads = catalogue(UPLOAD_ID_START + 1000, 30);
        mock.lock().unwrap().uploads_per_page = 10;
        let port = serve(mock.clone());
        let dir = tmp("walk");
        let mut o = ocw_at(port).with_catalogue(&dir);
        // Easy: the walk goes until it has 200 (it can't: walks to the end and stops)
        let got = o.endless(Difficulty::Easy, 200).unwrap();
        let expect: HashSet<u32> = (0..250u32)
            .filter(|i| i % 4 == 0 && i % 5 != 4 && i % 7 != 6)
            .map(|i| UPLOAD_ID_START + 10 + i)
            .chain(
                // (the first ten uploads came before the first page; the later ones are above
                // where the walk is, and wait for the next walk)
                (20..30u32)
                    .filter(|i| i % 4 == 0 && i % 5 != 4 && i % 7 != 6)
                    .map(|i| UPLOAD_ID_START + 1000 + i),
            )
            .collect();
        let ids: Vec<u32> = got
            .iter()
            .map(|r| r["data_id"].as_u64().unwrap() as u32)
            .collect();
        let unique: HashSet<u32> = ids.iter().copied().collect();
        assert_eq!(ids.len(), unique.len(), "no course twice");
        assert_eq!(unique, expect, "every Easy course, shifted pages or not");
        let all = 250 + 10;
        let kept = (0..250u32)
            .chain(20..30)
            .filter(|i| i % 5 != 4 && i % 7 != 6)
            .count();
        assert_eq!(
            o.catalogue_len(),
            kept,
            "of {all}: not for Endless and dump IDs dropped"
        );
        assert!(o.catalogue.walked);
        let seen = mock.lock().unwrap().seen.clone();
        assert_eq!(seen.len(), 3, "pages at 0, 100, 200; then the end");
        assert!(seen[0].url.contains("size=100&offset=0"));
        assert!(seen[2].url.contains("offset=200"));
        // every band is its own: Super Expert gives only 1 % courses
        for r in o.endless(Difficulty::SuperExpert, 1000).unwrap() {
            assert_eq!(r["clears"], 1);
        }
        assert_eq!(mock.lock().unwrap().seen.len(), 3, "the catalogue had them");
        // nothing given twice
        assert!(o.endless(Difficulty::Easy, 10).unwrap().is_empty());
        // the next walk (due long after the last) finds the uploads that came above it
        o.catalogue.walk_started = 0;
        let later: HashSet<u64> = o
            .endless(Difficulty::Easy, 10)
            .unwrap()
            .iter()
            .map(|r| r["data_id"].as_u64().unwrap() - UPLOAD_ID_START as u64)
            .collect();
        assert_eq!(later, HashSet::from([1000, 1008, 1012, 1016]));
        let kept = kept + 14; // (uploads 0-19 less not-for-Endless 4, 9, 14, 19 and dump 6, 13)
        // a restart reads the catalogue back: no request while it has the courses asked for
        let mut again = ocw_at(port).with_catalogue(&dir);
        assert_eq!(again.catalogue_len(), kept);
        assert_eq!(again.endless(Difficulty::Normal, 20).unwrap().len(), 20);
        assert_eq!(mock.lock().unwrap().seen.len(), 6);
        // another server's catalogue is not used
        let other =
            Ocw::with_bases("http://127.0.0.2:1", "http://127.0.0.2:1", None).with_catalogue(&dir);
        assert_eq!(other.catalogue_len(), 0);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn walks_on_from_where_it_stopped_and_takes_new_stats() {
        let mock = Arc::new(Mutex::new(Mock::default()));
        mock.lock().unwrap().courses = catalogue(UPLOAD_ID_START, 1000);
        let port = serve(mock.clone());
        let dir = tmp("resume");
        let mut o = ocw_at(port).with_catalogue(&dir);
        // a few rated courses: the first page has them
        assert_eq!(o.endless(Difficulty::Expert, 5).unwrap().len(), 5);
        assert_eq!(mock.lock().unwrap().seen.len(), 1);
        drop(o);
        // a course's stats change, and the restart walks on from the second page
        let id = UPLOAD_ID_START + 998; // (page one; 999 is not for Endless)
        {
            let mut m = mock.lock().unwrap();
            let c = m
                .courses
                .iter_mut()
                .find(|c| c["id"] == smm2_data_id_to_code(id, false))
                .unwrap();
            c["tries"] = json!(500);
        }
        let mut o = ocw_at(port).with_catalogue(&dir);
        assert_eq!(o.catalogue.next_offset, 100);
        // (more than the first page holds: the walk goes on, at most PAGES_PER_SEARCH pages)
        let got = o.endless(Difficulty::Expert, 1000).unwrap();
        let seen = mock.lock().unwrap().seen.clone();
        assert_eq!(seen.len(), 1 + PAGES_PER_SEARCH);
        assert!(seen[1].url.contains("offset=100"), "{}", seen[1].url);
        assert!(!got.is_empty());
        // a whole walk later, the course seen again has its new tries
        while !o.catalogue.walked {
            o.walk_page().unwrap();
        }
        o.catalogue.walk_started = 0; // (long ago: due again)
        o.walk_page().unwrap();
        assert_eq!(o.catalogue.courses[&id]["attempts"], 500);
        let lines = std::fs::read_to_string(dir.join(CATALOGUE_LINES)).unwrap();
        let back = ocw_at(port).with_catalogue(&dir);
        assert_eq!(
            back.catalogue.courses[&id]["attempts"], 500,
            "the last line wins"
        );
        assert_eq!(back.catalogue_len(), o.catalogue_len());
        assert!(lines.lines().count() <= 2 * o.catalogue_len() + 1000);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn unrated_only_once_walked_to_the_end() {
        let mock = Arc::new(Mutex::new(Mock::default()));
        let mut cs: Vec<Value> = (0..150)
            .map(|i| rated(UPLOAD_ID_START + 2000 - i, true, false, 1, 5))
            .collect();
        cs.extend((0..3).map(|i| rated(UPLOAD_ID_START + 100 + i, true, false, 50, 100)));
        mock.lock().unwrap().courses = cs;
        let port = serve(mock.clone());
        let mut o = ocw_at(port);
        let got = o.endless(Difficulty::Easy, 10).unwrap();
        assert_eq!(got.len(), 10);
        let rated_ones = got.iter().filter(|r| r["attempts"] == 100).count();
        assert_eq!(rated_ones, 3, "the band's first, then unrated");
        assert!(o.catalogue.walked);
    }

    #[test]
    fn files_by_data_id_with_no_token() {
        let mock = Arc::new(Mutex::new(Mock::default()));
        let id = UPLOAD_ID_START + 73_490;
        mock.lock().unwrap().courses = vec![course(id, true, false), course(id + 1, true, false)];
        mock.lock().unwrap().files.insert(id, vec![7; 0x5C000]);
        let port = serve(mock.clone());
        let mut o = ocw_at(port);
        assert_eq!(o.endless(Difficulty::Normal, 5).unwrap().len(), 2);
        let code = smm2_data_id_to_code(id, false).replace('-', "");
        assert_eq!(o.course(&code).unwrap().len(), 0x5C000);
        // a course OCW no longer has leaves the catalogue
        let gone = smm2_data_id_to_code(id + 1, false).replace('-', "");
        assert!(matches!(o.course(&gone), Err(SourceError::Failed(_))));
        assert_eq!(o.catalogue_len(), 1);
        // no request for what isn't an OCW upload
        let dump = smm2_data_id_to_code(3_000_004, false).replace('-', "");
        assert!(o.course(&dump).is_err());
        let seen = mock.lock().unwrap().seen.clone();
        assert_eq!(seen.len(), 3);
        assert_eq!(seen[1].url, format!("/level_data/{id}"));
        for s in &seen {
            for h in ["authorization", "nex", "u", "cookie"] {
                assert!(!s.headers.iter().any(|x| x == h), "{h} sent: {s:?}");
            }
            assert!(s.headers.iter().any(|x| x == "user-agent"));
        }
    }

    #[test]
    fn the_ip_is_connected_to_with_the_domains_name() {
        let mock = Arc::new(Mutex::new(Mock::default()));
        let id = UPLOAD_ID_START + 5;
        mock.lock().unwrap().courses = vec![course(id, true, false)];
        mock.lock().unwrap().files.insert(id, vec![1; 16]);
        let port = serve(mock.clone());
        // (`.invalid` names never resolve: the request can only have gone to the address given)
        let base = format!("http://ocw.invalid:{port}");
        let mut o = Ocw::with_bases(&base, &base, Some("127.0.0.1"))
            .with_interval(Duration::from_millis(1));
        assert_eq!(o.endless(Difficulty::Normal, 1).unwrap().len(), 1);
        // an ip with a port: that port, in place of the URL's
        let mut o = Ocw::with_bases(
            "http://ocw.invalid",
            "http://ocw.invalid",
            Some(&format!("127.0.0.1:{port}")),
        );
        let code = smm2_data_id_to_code(id, false).replace('-', "");
        assert_eq!(o.course(&code).unwrap().len(), 16);
        let seen = mock.lock().unwrap().seen.clone();
        assert_eq!(seen[0].host, format!("ocw.invalid:{port}"));
        assert_eq!(seen[1].host, "ocw.invalid");
        // and without one, the name is looked up (and fails)
        let mut o = Ocw::with_bases("http://ocw.invalid", "http://ocw.invalid", None);
        assert!(matches!(o.course(&code), Err(SourceError::Failed(_))));
    }

    #[test]
    fn paced_and_busy_waits() {
        let mock = Arc::new(Mutex::new(Mock::default()));
        mock.lock().unwrap().courses = catalogue(UPLOAD_ID_START, 400);
        let port = serve(mock.clone());
        let base = format!("http://127.0.0.1:{port}");
        let mut o = Ocw::with_bases(&base, &base, None).with_interval(Duration::from_millis(300));
        o.walk_page().unwrap();
        o.walk_page().unwrap();
        // a busy answer with a Retry-After of 1 s: the source says so, and asks nothing before
        mock.lock().unwrap().busy = 1;
        assert_eq!(
            o.walk_page(),
            Err(SourceError::Busy(Some(Duration::from_secs(1))))
        );
        o.walk_page().unwrap();
        let seen = mock.lock().unwrap().seen.clone();
        assert_eq!(seen.len(), 4);
        for w in seen.windows(2).take(2) {
            assert!(
                w[1].at - w[0].at >= Duration::from_millis(290),
                "{:?}",
                w[1].at - w[0].at
            );
        }
        assert!(seen[3].at - seen[2].at >= Duration::from_millis(990));
        assert!(
            seen[3].url.contains("offset=200"),
            "the busy page asked again"
        );
    }

    #[test]
    fn a_failing_server_with_nothing_held_fails() {
        // (nothing listens there: the hub's feed state sees the failure)
        let mut o = Ocw::with_bases("http://127.0.0.1:9", "http://127.0.0.1:9", None);
        assert!(matches!(
            o.endless(Difficulty::Easy, 5),
            Err(SourceError::Failed(_))
        ));
    }
}
