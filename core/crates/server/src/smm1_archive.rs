//! The SMM1 archive as a 100 Mario course source (opt in: `smm1_courses=archive` or `mix` in
//! smm2mods.ini; off by default). Courses come from the archived Super Mario Maker (Wii U) course
//! world - Archive Team's 2021 grab of Nintendo's servers, about 10.6 million courses - through
//! **HerobrineTV's community API** (`https://api.bobac-analytics.com/smm1`, the SMM1 Level
//! Downloader's; its endpoints: `docs/api/openapi.yaml` in HerobrineTV/SMM1-Level-Downloader).
//! **That API publishes no terms of use**: it is one hobbyist's server, so this feed asks it for
//! little, reads only, and the game falls back to SMM2 courses whenever it doesn't answer.
//!
//! - Read only. Nothing is ever uploaded and no clear, play, star or download is reported back
//!   (the API's `/countdownload` and `/firststart` are never called). Requests carry a generic
//!   User-Agent ([`USER_AGENT`]) and nothing about the player.
//! - Requests: a search per difficulty when the hub runs short of its courses (at most once per
//!   [`COOLDOWN_S`] per difficulty), `GET /randomLevels?count=<=20&minclearrate=&maxclearrate=
//!   &minclears=1&minattempts=20&hascoursefile=1` (one request, up to 20 courses with their main
//!   area's course file; an API without it: `GET /searchRandomLevels/<random entry>?...`, one
//!   course a request), then `GET /level/<id>?files=1` only for a course whose sub area has parts
//!   (its sub area's file; the API's `sub_objcount` is null for an empty one). At least [`INTERVAL_S`] from one request's start to the next (at most
//!   6 a minute, against the API's own limit of 100 a minute; in normal play a few a minute while
//!   the stock fills, then none). A 429, a 5xx, a timeout or no connection starts a pause that
//!   doubles each time in a row ([`FIRST_PAUSE_S`] up to [`MAX_PAUSE_S`]): nothing is sent during
//!   it. The hub's feed state for the archive (`GET /api/hub` `smm1.state`) turns "down" after
//!   three failures in a row; the player is told and 100 Mario deals SMM2 courses meanwhile.
//! - Difficulty: SMM1's own 100 Mario bands, by fail rate (the v208 client's request,
//!   [`mmk_modes::hundred::Difficulty::band`]): Easy 0-34 %, Normal 0-74 %, Expert 75-95 %,
//!   Super Expert 96-100 %, asked for as clear rates ([`clear_rates`]); courses need 20 attempts
//!   (the pick's rated minimum) and a clear. The pick then bands them by their archived clears
//!   and attempts as any course.
//! - Conversion: SMCraft's SMM1 -> SMM2 converter ([`crate::smm1_convert`]); what can't convert
//!   is skipped, with the reason logged and counted in `smm1/stats.json` in the server's folder
//!   (`GET /api/hub/smm1`).
//! - IDs: an SMM1 course is the store's source `smm1` with its archive level ID; the game sees it
//!   under data ID [`SMM1_BASE`] + the level ID (never an SMM2 one) and the player its SMM1 code
//!   (`XXXX-0000-XXXX-XXXX`, [`mmk_formats::course_id::smm1_data_id_to_code`]).
//! - Cache: converted courses are kept by the store like other sources' (`cache/<code>.z`, at
//!   most [`crate::hub::CACHE_CAP`]), so a course is fetched once.

use std::collections::{BTreeMap, BTreeSet, HashMap, VecDeque};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use mmk_formats::course_id::{smm1_data_id_to_code, smm2_data_id_to_code};
use mmk_modes::endless::{Difficulty, MIN_RATED_ATTEMPTS};
use mmk_modes::supply;
use serde_json::{Value, json};

use crate::Meta;
use crate::smm1_convert::{self, Skip};
use crate::upstream::SourceError;

/// The archive's API.
pub const DEFAULT_BASE: &str = "https://api.bobac-analytics.com/smm1";
/// A generic User-Agent: the program, never the player.
pub const USER_AGENT: &str = "mmk-server (SMM2 recomp, SMM1 course feed)";
/// Between the starts of two requests.
pub const INTERVAL_S: u64 = 10;
/// Between two searches for the same difficulty.
pub const COOLDOWN_S: u64 = 90;
/// The first pause after a failure or a 429, doubling per one in a row, at most this.
pub const FIRST_PAUSE_S: u64 = 15;
pub const MAX_PAUSE_S: u64 = 600;
/// The most courses one search asks for (the API's own cap).
pub const MAX_BATCH: usize = 20;
/// SMM1 courses' data IDs in the game: this plus the archive's level ID (SMM2's own IDs end far
/// below; [`crate::hub::ALIAS_BASE`] is above).
pub const SMM1_BASE: u32 = 0x8000_0000;
/// The stats file (in the server's folder).
pub const STATS_FILE: &str = "smm1/stats.json";
/// Skipped courses the stats keep (the latest).
const SKIPS_KEPT: usize = 200;
/// Time limit of one request.
const TIMEOUT_S: u64 = 30;

/// Where an SMM1 course's data ID is in the game's space.
pub fn game_data_id(level_id: u32) -> u32 {
    SMM1_BASE.saturating_add(level_id.min(0x3FFF_FFFF))
}

/// The clear-rate range (percent, inclusive) asked for: SMM1's fail-rate band of `d`, as clear
/// rates (fail = 100 - clear rate rounded down, as the pick computes it).
pub fn clear_rates(d: Difficulty) -> (f64, f64) {
    let (lo, hi) = mmk_modes::hundred::Difficulty::ALL[d.index()].band();
    // fail <= hi  <=>  floor(clear) >= 100 - hi;  fail >= lo  <=>  clear < 101 - lo
    let min = (100 - hi as u32) as f64;
    let max = if lo == 0 {
        100.0
    } else {
        (100 - lo as u32) as f64 + 0.99
    };
    (min, max)
}

/// What the feed has done: kept in `smm1/stats.json`, served by `GET /api/hub/smm1`.
#[derive(Clone, Debug, Default)]
pub struct Stats {
    /// Requests sent to the API, by endpoint (`randomLevels`, `searchRandomLevels`, `level`).
    pub requests: BTreeMap<String, u64>,
    pub converted: u64,
    /// Converted with something lost (an effect, a Mystery Mushroom played as a Super Mushroom,
    /// the start ground widened), by kind.
    pub lossy: BTreeMap<String, u64>,
    pub skipped: BTreeMap<String, u64>,
    /// The latest skips: (level ID, code, name, reason).
    pub recent_skips: VecDeque<(u32, String, String, String)>,
    pub last_error: Option<String>,
    /// Failures in a row, and the pause they started (seconds).
    pub fails_in_row: u32,
    pub pause_s: u64,
    /// Level IDs the game refused after conversion ([`Skip::GameRefused`]): never fetched again.
    pub game_refused: BTreeSet<u32>,
}

impl Stats {
    pub fn to_json(&self) -> Value {
        json!({
            "requests": self.requests,
            "requests_total": self.requests.values().sum::<u64>(),
            "converted": self.converted,
            "lossy": self.lossy,
            "skipped": self.skipped,
            "recent_skips": self.recent_skips.iter().map(|(id, code, name, why)| json!({
                "level_id": id, "code": code, "name": name, "reason": why,
            })).collect::<Vec<_>>(),
            "last_error": self.last_error,
            "fails_in_row": self.fails_in_row,
            "pause_s": self.pause_s,
            "game_refused": self.game_refused,
        })
    }

    pub fn from_json(v: &Value) -> Self {
        let map = |k: &str| -> BTreeMap<String, u64> {
            v[k].as_object()
                .map(|o| {
                    o.iter()
                        .filter_map(|(k, v)| Some((k.clone(), v.as_u64()?)))
                        .collect()
                })
                .unwrap_or_default()
        };
        Self {
            requests: map("requests"),
            converted: v["converted"].as_u64().unwrap_or(0),
            lossy: map("lossy"),
            skipped: map("skipped"),
            recent_skips: v["recent_skips"]
                .as_array()
                .map(|a| {
                    a.iter()
                        .map(|s| {
                            (
                                s["level_id"].as_u64().unwrap_or(0) as u32,
                                s["code"].as_str().unwrap_or_default().to_string(),
                                s["name"].as_str().unwrap_or_default().to_string(),
                                s["reason"].as_str().unwrap_or_default().to_string(),
                            )
                        })
                        .collect()
                })
                .unwrap_or_default(),
            last_error: None,
            fails_in_row: 0,
            pause_s: 0,
            game_refused: v["game_refused"]
                .as_array()
                .map(|a| a.iter().filter_map(|i| Some(i.as_u64()? as u32)).collect())
                .unwrap_or_default(),
        }
    }

    /// The game refused a converted course (an endless run's "broken" report): it is recorded
    /// and never fetched again.
    pub fn game_refused(&mut self, id: u32, name: &str) {
        if self.game_refused.insert(id) {
            eprintln!(
                "[smm1] {} {name:?}: {}",
                smm1_data_id_to_code(id),
                Skip::GameRefused
            );
            self.skip(id, name, &Skip::GameRefused);
        }
    }

    /// The stats into the server's folder (`smm1/stats.json`).
    pub fn save(&self, dir: &Path) {
        let path = dir.join(STATS_FILE);
        let _ = std::fs::create_dir_all(path.parent().unwrap());
        let body = serde_json::to_vec_pretty(&self.to_json()).unwrap();
        let tmp = path.with_extension("json.tmp");
        if std::fs::write(&tmp, body).is_ok() {
            let _ = std::fs::rename(tmp, path);
        }
    }

    fn skip(&mut self, id: u32, name: &str, why: &Skip) {
        *self.skipped.entry(why.key().to_string()).or_default() += 1;
        self.recent_skips.push_back((
            id,
            smm1_data_id_to_code(id),
            name.to_string(),
            why.to_string(),
        ));
        while self.recent_skips.len() > SKIPS_KEPT {
            self.recent_skips.pop_front();
        }
    }
}

/// A course a search found, its main area converted already; the sub area is fetched with it.
#[derive(Clone, Debug)]
pub struct Found {
    pub level_id: u32,
    /// Its record, ready for the store (source `smm1`, the code of its game data ID, the SMM1
    /// code to show).
    pub meta: Meta,
    main: Vec<u8>,
    sub_expected: bool,
}

/// Parts of a main area that can lead to its sub area (pipes, 9; vines, 64 - as parts or in a
/// block): none, and the sub area can't be reached, so it isn't fetched.
pub fn sub_links(main: &mmk_formats::smm1::Course) -> usize {
    main.objects
        .iter()
        .filter(|o| matches!(o.r#type, 9 | 64) || o.child_type == 64)
        .count()
}

/// The pacing and pause, apart from the HTTP so the tests can drive the clock.
#[derive(Clone, Debug)]
pub struct Pacer {
    pub interval: Duration,
    pub first_pause: Duration,
    pub max_pause: Duration,
    last: Option<Instant>,
    not_before: Option<Instant>,
    pause: Duration,
}

impl Pacer {
    pub fn new(interval: Duration, first_pause: Duration, max_pause: Duration) -> Self {
        Self {
            interval,
            first_pause,
            max_pause,
            last: None,
            not_before: None,
            pause: Duration::ZERO,
        }
    }

    /// How long to wait before the next request may go at `now`; Err: in a pause (what's left).
    pub fn wait(&self, now: Instant) -> Result<Duration, Duration> {
        if let Some(nb) = self.not_before
            && nb > now
        {
            return Err(nb - now);
        }
        Ok(self.last.map_or(Duration::ZERO, |t| {
            (t + self.interval).saturating_duration_since(now)
        }))
    }

    pub fn sent(&mut self, at: Instant) {
        self.last = Some(at);
    }

    /// An answer: a success ends the backoff; a failure starts a pause (doubling in a row; the
    /// server's Retry-After when longer, within the cap). Returns the pause.
    pub fn answered(&mut self, ok: bool, at: Instant, retry_after: Option<Duration>) -> Duration {
        if ok {
            self.pause = Duration::ZERO;
            self.not_before = None;
            return Duration::ZERO;
        }
        self.pause = (self.pause * 2).max(self.first_pause).min(self.max_pause);
        let p = retry_after.map_or(self.pause, |r| r.max(self.pause).min(self.max_pause));
        self.not_before = Some(at + p);
        p
    }
}

/// The archive's client.
pub struct Archive {
    base: String,
    agent: ureq::Agent,
    pub pacer: Pacer,
    /// The API answered 404 to `/randomLevels`: one course a request from then on.
    no_random_levels: bool,
    /// The API's course count (for a random entry), once asked.
    total: Option<u64>,
    stats: Arc<Mutex<Stats>>,
    /// The server's folder (stats file); None: not kept.
    dir: Option<PathBuf>,
    /// Level IDs a search turned down or that failed to convert (not looked at again).
    refused: HashMap<u32, ()>,
}

impl Archive {
    /// The archive's API at `base`, keeping its stats in `dir` (the server's folder).
    pub fn new(base: &str, dir: Option<&Path>) -> Self {
        let agent = ureq::Agent::config_builder()
            .http_status_as_error(false)
            .timeout_global(Some(Duration::from_secs(TIMEOUT_S)))
            .user_agent(USER_AGENT)
            .build()
            .into();
        let stats = dir
            .and_then(|d| std::fs::read(d.join(STATS_FILE)).ok())
            .and_then(|b| serde_json::from_slice::<Value>(&b).ok())
            .map(|v| Stats::from_json(&v))
            .unwrap_or_default();
        Self {
            base: base.trim_end_matches('/').to_string(),
            agent,
            pacer: Pacer::new(
                Duration::from_secs(INTERVAL_S),
                Duration::from_secs(FIRST_PAUSE_S),
                Duration::from_secs(MAX_PAUSE_S),
            ),
            no_random_levels: false,
            total: None,
            stats: Arc::new(Mutex::new(stats)),
            dir: dir.map(Path::to_path_buf),
            refused: HashMap::new(),
        }
    }

    /// The feed's stats (shared: `GET /api/hub/smm1`).
    pub fn stats(&self) -> Arc<Mutex<Stats>> {
        self.stats.clone()
    }

    fn save_stats(&self) {
        let Some(dir) = &self.dir else { return };
        self.stats.lock().unwrap().save(dir);
    }

    /// One GET, paced. `endpoint`: the stats' name for it. Ok(None): 404.
    fn get(&mut self, endpoint: &str, path_q: &str) -> Result<Option<Vec<u8>>, SourceError> {
        match self.pacer.wait(Instant::now()) {
            Err(left) => return Err(SourceError::Busy(Some(left))),
            Ok(w) if !w.is_zero() => std::thread::sleep(w),
            Ok(_) => {}
        }
        let url = format!("{}{path_q}", self.base);
        self.pacer.sent(Instant::now());
        *self
            .stats
            .lock()
            .unwrap()
            .requests
            .entry(endpoint.to_string())
            .or_default() += 1;
        let r = self.agent.get(&url).call();
        let (result, retry) = match r {
            Err(e) => (Err(SourceError::Failed(format!("{endpoint}: {e}"))), None),
            Ok(mut resp) => {
                let status = resp.status().as_u16();
                let retry = resp
                    .headers()
                    .get("retry-after")
                    .and_then(|v| v.to_str().ok())
                    .and_then(|v| v.trim().parse::<u64>().ok())
                    .map(Duration::from_secs);
                match status {
                    200 => (
                        resp.body_mut()
                            .with_config()
                            .limit(8 << 20)
                            .read_to_vec()
                            .map(Some)
                            .map_err(|e| SourceError::Failed(format!("{endpoint}: {e}"))),
                        None,
                    ),
                    404 => (Ok(None), None),
                    429 => (Err(SourceError::Busy(None)), retry),
                    s => (
                        Err(SourceError::Failed(format!("{endpoint}: HTTP {s}"))),
                        retry,
                    ),
                }
            }
        };
        let ok = result.is_ok();
        let pause = self.pacer.answered(ok, Instant::now(), retry);
        {
            let mut st = self.stats.lock().unwrap();
            match &result {
                Ok(_) => {
                    st.fails_in_row = 0;
                    st.pause_s = 0;
                }
                Err(e) => {
                    st.fails_in_row += 1;
                    st.pause_s = pause.as_secs();
                    st.last_error = Some(e.to_string());
                    eprintln!(
                        "[smm1] the archive's API: {e} (nothing asked for {} s)",
                        pause.as_secs()
                    );
                }
            }
        }
        result.map_err(|e| match e {
            SourceError::Busy(_) => SourceError::Busy(Some(pause)),
            e => e,
        })
    }

    /// Courses for `d` (up to `count`, at most [`MAX_BATCH`]), their main areas converted: the
    /// ones that can't convert are skipped and recorded. `held`: a level ID the store holds
    /// already (not converted again).
    pub fn search(
        &mut self,
        d: Difficulty,
        count: usize,
        held: &dyn Fn(u32) -> bool,
    ) -> Result<Vec<Found>, SourceError> {
        let (lo, hi) = clear_rates(d);
        let q = format!(
            "minclearrate={lo}&maxclearrate={hi}&minclears=1&minattempts={MIN_RATED_ATTEMPTS}&hascoursefile=1"
        );
        let count = count.clamp(1, MAX_BATCH);
        let mut levels: Vec<Value> = Vec::new();
        if !self.no_random_levels {
            match self.get("randomLevels", &format!("/randomLevels?count={count}&{q}"))? {
                Some(b) => levels = parse_levels(&b),
                None => {
                    eprintln!("[smm1] the API has no /randomLevels: one course a request");
                    self.no_random_levels = true;
                }
            }
        }
        if self.no_random_levels {
            let total = match self.total {
                Some(t) => t,
                None => {
                    let t = self
                        .get("totallevels", "/totallevels")?
                        .and_then(|b| serde_json::from_slice::<Value>(&b).ok())
                        .and_then(|v| v["TotalLevels"].as_u64())
                        .unwrap_or(10_000_000)
                        .max(2);
                    self.total = Some(t);
                    t
                }
            };
            let entry = 1 + random_u64() % (total - 1);
            if let Some(b) = self.get(
                "searchRandomLevels",
                &format!("/searchRandomLevels/{entry}?{q}"),
            )? {
                levels = parse_levels(&b);
            }
        }
        let mut out = Vec::new();
        for v in &levels {
            let Some(id) = v["levelid"]
                .as_u64()
                .or_else(|| v["levelid"].as_str().and_then(|s| s.parse().ok()))
                .filter(|&i| i > 0 && i < 0x4000_0000)
                .map(|i| i as u32)
            else {
                continue;
            };
            if held(id)
                || self.refused.contains_key(&id)
                || self.stats.lock().unwrap().game_refused.contains(&id)
            {
                continue;
            }
            let name = v["name"].as_str().unwrap_or_default().to_string();
            let main = match v["course_data_ash"].as_str().map(b64) {
                Some(Some(m)) => m,
                _ => {
                    self.refuse(id, &name, &Skip::Unreadable("no course file".into()));
                    continue;
                }
            };
            // (the main area alone first: most skips show there, before the sub area's request)
            let m = match smm1_convert::convert_archive(&main, None, false)
                .and_then(|_| smm1_convert::read_cdt(&main))
            {
                Ok(m) => m,
                Err(why) => {
                    self.refuse(id, &name, &why);
                    continue;
                }
            };
            // the sub area is fetched only when it has parts: the API's `sub_objcount` (null for an empty
            // one, seen live 2026-12-21: a null course's sub file had 0 parts); without the field, when
            // the main area has a pipe or a vine to it
            let sub_expected = match v.get("sub_objcount") {
                Some(Value::Number(n)) => n.as_u64().is_some_and(|n| n > 0),
                Some(Value::Null) => false,
                _ => sub_links(&m) > 0,
            };
            out.push(Found {
                level_id: id,
                meta: meta_of(id, v),
                main,
                sub_expected,
            });
        }
        self.save_stats();
        Ok(out)
    }

    fn refuse(&mut self, id: u32, name: &str, why: &Skip) {
        eprintln!(
            "[smm1] skipped {} {name:?}: {why}",
            smm1_data_id_to_code(id)
        );
        self.refused.insert(id, ());
        self.stats.lock().unwrap().skip(id, name, why);
    }

    /// A found course's SMM2 body: its sub area fetched when it has parts, then converted. Ok(None):
    /// skipped (recorded).
    pub fn fetch(&mut self, f: &Found) -> Result<Option<Vec<u8>>, SourceError> {
        let mut sub = None;
        if f.sub_expected {
            let b = self.get("level", &format!("/level/{}?files=1", f.level_id))?;
            let v = b
                .map(|b| parse_levels(&b))
                .and_then(|l| l.into_iter().next());
            sub = v
                .as_ref()
                .and_then(|v| v["course_data_sub_ash"].as_str())
                .and_then(b64);
            // (an archived course whose sub area is known empty needs none)
            if sub.is_none() && v.is_some_and(|v| v["sub_objcount"].as_u64() == Some(0)) {
                return self.finish(f, None, false);
            }
        }
        self.finish(f, sub, f.sub_expected)
    }

    fn finish(
        &mut self,
        f: &Found,
        sub: Option<Vec<u8>>,
        sub_expected: bool,
    ) -> Result<Option<Vec<u8>>, SourceError> {
        let r = smm1_convert::convert_archive(&f.main, sub.as_deref(), sub_expected);
        let out = match r {
            Ok((body, _, losses)) => {
                let mut st = self.stats.lock().unwrap();
                st.converted += 1;
                let mut note = |k: &str, n: bool| {
                    if n {
                        *st.lossy.entry(k.to_string()).or_default() += 1;
                    }
                };
                note("effects", !losses.effects.is_empty());
                note("mystery_mushrooms", losses.costumes > 0);
                note("start_widened", losses.start_widened);
                note("start_moved", losses.start_moved);
                note("ground_below", losses.ground_below > 0);
                Some(body)
            }
            Err(why) => {
                self.refuse(f.level_id, &f.meta.name, &why);
                None
            }
        };
        self.save_stats();
        Ok(out)
    }
}

/// An answer's levels: an array, one object, or `{"error": ...}` (none).
fn parse_levels(b: &[u8]) -> Vec<Value> {
    match serde_json::from_slice::<Value>(b) {
        Ok(Value::Array(a)) => a,
        Ok(v @ Value::Object(_)) if v.get("levelid").is_some() => vec![v],
        _ => Vec::new(),
    }
}

fn b64(s: &str) -> Option<Vec<u8>> {
    const T: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = Vec::with_capacity(s.len() * 3 / 4);
    let (mut acc, mut n) = (0u32, 0);
    for c in s.bytes() {
        if c == b'=' || c.is_ascii_whitespace() {
            continue;
        }
        let v = T.iter().position(|&t| t == c)? as u32;
        acc = (acc << 6) | v;
        n += 6;
        if n >= 8 {
            n -= 8;
            out.push((acc >> n) as u8);
        }
    }
    (!out.is_empty()).then_some(out)
}

fn random_u64() -> u64 {
    let mut b = [0u8; 8];
    let _ = getrandom::fill(&mut b);
    u64::from_le_bytes(b)
}

fn time_of(s: &str) -> u64 {
    // "2016-09-11T13:45:00..." -> seconds since 1970 (UTC; days from the civil date)
    let num = |r: std::ops::Range<usize>| s.get(r).and_then(|x| x.parse::<i64>().ok());
    let (Some(y), Some(m), Some(d)) = (num(0..4), num(5..7), num(8..10)) else {
        return 0;
    };
    let (hh, mm, ss) = (
        num(11..13).unwrap_or(0),
        num(14..16).unwrap_or(0),
        num(17..19).unwrap_or(0),
    );
    let y2 = if m <= 2 { y - 1 } else { y };
    let era = y2.div_euclid(400);
    let yoe = y2 - era * 400;
    let mp = (m + 9) % 12;
    let doy = (153 * mp + 2) / 5 + d - 1;
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    let days = era * 146097 + doe - 719468;
    (days * 86400 + hh * 3600 + mm * 60 + ss).max(0) as u64
}

/// The store's record of an archive level.
pub fn meta_of(id: u32, v: &Value) -> Meta {
    let s = |k: &str| v[k].as_str().unwrap_or_default().to_string();
    let n = |k: &str| {
        v[k].as_u64()
            .or_else(|| v[k].as_f64().map(|f| f.max(0.0) as u64))
            .or_else(|| v[k].as_str().and_then(|x| x.parse().ok()))
            .unwrap_or(0)
    };
    let game_id = game_data_id(id);
    let code = smm1_data_id_to_code(id);
    let clears = n("clears");
    let attempts = n("total_attempts").max(clears + n("failures")).max(clears);
    Meta {
        code: smm2_data_id_to_code(game_id, false),
        data_id: game_id,
        name: s("name").chars().take(32).collect(),
        description: format!("SMM1 course {code} (from the SMM1 archive)"),
        maker: s("creator"),
        style: s("gamestyle"),
        theme: n("theme").min(5) as u8,
        uploaded: time_of(&s("uploadTime")),
        plays: n("user_plays").max(attempts.min(1)),
        clears,
        attempts,
        likes: n("stars"),
        boos: 0,
        owner: 0,
        maker_id: String::new(),
        record_ms: n("world_record_ms"),
        record_holder: s("world_record_holder_nnid"),
        record_verified: false,
        first_clear: s("first_clear_nnid"),
        upstream: true,
        based_on: String::new(),
        based_on_maker: String::new(),
        source: supply::Source::Smm1,
        src_id: id,
        display_code: code,
        maker_pid: String::new(),
        hint: -1,
        used: 0,
        in_main: false,
    }
}

/// Seconds since 1970 (for the stats' "when").
pub fn now_s() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0, |d| d.as_secs())
}

/// A stand-in for the archive's API in tests (the Python one, `tools/smm1_archive_mock.py`, is
/// for runs of the game): `/randomLevels` answers with its levels in the asked band, `/level/<id>`
/// with a level's sub area; `down` makes it answer 503. It counts the requests.
#[cfg(test)]
pub mod stub {
    use super::*;
    use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};

    pub struct Stub {
        pub base: String,
        pub requests: Arc<AtomicUsize>,
        pub down: Arc<AtomicBool>,
        pub paths: Arc<Mutex<Vec<String>>>,
    }

    /// An SMM1 main area: start and goal grounds, a Goomba; `extra` parts too.
    pub fn cdt(style: &str, extra: &[(i8, i64, i64)]) -> Vec<u8> {
        let mut c =
            mmk_formats::smm1::Course::parse(&vec![0u8; mmk_formats::smm1::CDT_SIZE]).unwrap();
        c.header.game_style.set(style);
        c.header.width = 1280;
        c.header.timer = 300;
        for e in c.sound_effects.items.iter_mut() {
            *e = mmk_formats::smm1::course::SoundEffect::from_slice(
                &mmk_formats::smm1::course::EMPTY_SOUND,
                0,
            );
        }
        use mmk_formats::record::Record;
        let obj = |kind: i8, col: i64, row: i64, h: u32| {
            let mut o = mmk_formats::smm1::CourseObject::from_slice(&[0u8; 0x20], 0);
            o.x = (160 * col + 80) as u32;
            o.y = (160 * row + 80) as i16;
            o.width = 1;
            o.height = h as _;
            o.flags = 0x0600_0840;
            o.child_flags = 0x800;
            o.r#type = kind;
            o.child_type = -1;
            o.link_id = -1;
            o.effect_index = -1;
            o
        };
        c.objects.items.push(obj(37, 0, 0, 1));
        c.objects.items.push(obj(26, 70, 0, 1));
        c.objects.items.push(obj(0, 10, 1, 1));
        for &(k, x, y) in extra {
            c.objects.items.push(obj(k, x, y, 1));
        }
        c.to_bytes().unwrap()
    }

    fn b64e(b: &[u8]) -> String {
        const T: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        let mut out = String::new();
        for c in b.chunks(3) {
            let n = (c[0] as u32) << 16
                | (*c.get(1).unwrap_or(&0) as u32) << 8
                | *c.get(2).unwrap_or(&0) as u32;
            for i in 0..4 {
                if i <= c.len() {
                    out.push(T[(n >> (18 - 6 * i) & 63) as usize] as char);
                } else {
                    out.push('=');
                }
            }
        }
        out
    }

    /// Levels: (id, clears, attempts, main area file, sub area file or None).
    pub fn level(id: u32, clears: u64, attempts: u64, main: &[u8], sub: Option<&[u8]>) -> Value {
        json!({
            "levelid": id, "name": format!("Level {id}"), "creator": "someone",
            "clears": clears, "failures": attempts - clears, "total_attempts": attempts,
            "clearrate": clears as f64 / attempts as f64, "stars": 3,
            "uploadTime": "2016-05-01T10:00:00Z", "gamestyle": "M1", "theme": 0,
            "has_course_file": true, "sub_objcount": if sub.is_some() { json!(3) } else { Value::Null },
            "course_data_ash": b64e(&mmk_formats::ash0::compress_literal(main)),
            "sub_ash": sub.map(|s| b64e(&mmk_formats::ash0::compress_literal(s))),
        })
    }

    pub fn start(levels: Vec<Value>) -> Stub {
        let server = Arc::new(tiny_http::Server::http("127.0.0.1:0").unwrap());
        let base = format!("http://{}", server.server_addr());
        let requests = Arc::new(AtomicUsize::new(0));
        let down = Arc::new(AtomicBool::new(false));
        let paths = Arc::new(Mutex::new(Vec::new()));
        let (r, dn, ps) = (requests.clone(), down.clone(), paths.clone());
        std::thread::spawn(move || {
            for req in server.incoming_requests() {
                r.fetch_add(1, Ordering::SeqCst);
                let url = req.url().to_string();
                ps.lock().unwrap().push(url.clone());
                if dn.load(Ordering::SeqCst) {
                    let _ =
                        req.respond(tiny_http::Response::from_string("down").with_status_code(503));
                    continue;
                }
                let q = |k: &str| -> Option<f64> {
                    url.split(['?', '&'])
                        .find_map(|p| p.strip_prefix(&format!("{k}=")))
                        .and_then(|v| v.parse().ok())
                };
                let body = if url.starts_with("/randomLevels") {
                    let (lo, hi) = (
                        q("minclearrate").unwrap_or(0.0),
                        q("maxclearrate").unwrap_or(100.0),
                    );
                    let n = q("count").unwrap_or(20.0) as usize;
                    let out: Vec<Value> = levels
                        .iter()
                        .filter(|l| {
                            let rate = 100.0 * l["clears"].as_f64().unwrap()
                                / l["total_attempts"].as_f64().unwrap();
                            rate >= lo && rate <= hi
                        })
                        .take(n)
                        .map(|l| {
                            let mut l = l.clone();
                            l.as_object_mut().unwrap().remove("sub_ash");
                            l
                        })
                        .collect();
                    json!(out)
                } else if let Some(rest) = url.strip_prefix("/level/") {
                    let id: u64 = rest.split('?').next().unwrap().parse().unwrap_or(0);
                    match levels.iter().find(|l| l["levelid"].as_u64() == Some(id)) {
                        Some(l) => {
                            let mut l = l.clone();
                            let sub = l["sub_ash"].clone();
                            l["course_data_sub_ash"] = sub;
                            json!([l])
                        }
                        None => json!({"error": "not found"}),
                    }
                } else {
                    let _ =
                        req.respond(tiny_http::Response::from_string("{}").with_status_code(404));
                    continue;
                };
                let _ = req.respond(tiny_http::Response::from_string(body.to_string()));
            }
        });
        Stub {
            base,
            requests,
            down,
            paths,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bands_are_smm1s_as_clear_rates() {
        assert_eq!(clear_rates(Difficulty::Easy), (66.0, 100.0));
        assert_eq!(clear_rates(Difficulty::Normal), (26.0, 100.0));
        assert_eq!(clear_rates(Difficulty::Expert), (5.0, 25.99));
        assert_eq!(clear_rates(Difficulty::SuperExpert), (0.0, 4.99));
        // each range's courses fall in the pick's band for it
        use mmk_modes::endless::{Candidate, hundred_fit};
        for d in Difficulty::ALL {
            let (lo, hi) = clear_rates(d);
            for clear_pct in [lo, (lo + hi) / 2.0, hi] {
                let attempts = 10_000u64;
                let clears = (clear_pct * 100.0) as u64;
                let c = Candidate {
                    attempts,
                    clears,
                    ..Candidate::default()
                };
                assert_eq!(hundred_fit(&c, d), supply::Fit::Band, "{d:?} {clear_pct}");
            }
        }
    }

    #[test]
    fn backoff_doubles_to_its_cap_and_ends_on_success() {
        let t = Instant::now();
        let mut p = Pacer::new(
            Duration::from_secs(10),
            Duration::from_secs(15),
            Duration::from_secs(600),
        );
        assert_eq!(p.wait(t), Ok(Duration::ZERO));
        p.sent(t);
        assert_eq!(
            p.wait(t + Duration::from_secs(4)),
            Ok(Duration::from_secs(6))
        );
        let pauses: Vec<u64> = (0..7)
            .map(|_| p.answered(false, t, None).as_secs())
            .collect();
        assert_eq!(pauses, [15, 30, 60, 120, 240, 480, 600]);
        assert_eq!(
            p.wait(t + Duration::from_secs(100)),
            Err(Duration::from_secs(500))
        );
        // a longer Retry-After wins, within the cap
        assert_eq!(
            p.answered(false, t, Some(Duration::from_secs(3600)))
                .as_secs(),
            600
        );
        p.answered(true, t, None);
        assert_eq!(p.wait(t + Duration::from_secs(10)), Ok(Duration::ZERO));
        assert_eq!(p.answered(false, t, None).as_secs(), 15);
    }

    #[test]
    fn records_keep_smm1_ids_apart() {
        let v = json!({"levelid": 4_005_199, "name": "Test", "creator": "maker",
            "clears": 30, "failures": 70, "total_attempts": 100, "stars": 5,
            "uploadTime": "2016-09-11T13:45:00Z", "gamestyle": "M3", "theme": 2});
        let m = meta_of(4_005_199, &v);
        assert_eq!(m.data_id, SMM1_BASE + 4_005_199);
        assert_eq!(m.source, supply::Source::Smm1);
        assert_eq!(m.src_id, 4_005_199);
        assert_eq!(m.display_code, smm1_data_id_to_code(4_005_199));
        assert_eq!(m.display_code, "77A9-0000-003D-1D4F");
        assert_eq!(
            mmk_formats::course_id::smm2_code_to_data_id(&m.code)
                .unwrap()
                .0,
            m.data_id
        );
        assert_eq!((m.clears, m.attempts), (30, 100));
        assert_eq!(m.uploaded, 1_473_601_500);
    }

    /// Answers recorded from the real API (`MMK_SMM1_LIVE_DIR`: *.json; skipped without it; never
    /// part of the project): every level converts or is skipped with a reason.
    #[test]
    fn recorded_answers_convert() {
        let Some(dir) = std::env::var_os("MMK_SMM1_LIVE_DIR") else {
            eprintln!("MMK_SMM1_LIVE_DIR not set; skipping");
            return;
        };
        let mut files: Vec<_> = std::fs::read_dir(dir)
            .unwrap()
            .flatten()
            .map(|e| e.path())
            .collect();
        files.sort();
        for p in files
            .iter()
            .filter(|p| p.extension().is_some_and(|e| e == "json"))
        {
            let levels = parse_levels(&std::fs::read(p).unwrap());
            for v in &levels {
                let id = v["levelid"].as_u64().unwrap_or(0) as u32;
                let Some(main) = v["course_data_ash"].as_str().and_then(b64) else {
                    eprintln!("{id}: no main area");
                    continue;
                };
                let sub = v["course_data_sub_ash"].as_str().and_then(b64);
                let m = smm1_convert::read_cdt(&main);
                let links = m.as_ref().map_or(0, |c| sub_links(c));
                let sub_objects = sub
                    .as_deref()
                    .map(|b| smm1_convert::read_cdt(b).map(|c| c.objects.len()));
                let r = smm1_convert::convert_archive(&main, sub.as_deref(), false);
                eprintln!(
                    "{} {id} {:?} sub_objcount {:?} sub file {} ({sub_objects:?} parts) links {links}: {}",
                    p.file_name().unwrap().to_string_lossy(),
                    v["name"].as_str().unwrap_or_default(),
                    v["sub_objcount"],
                    sub.as_ref().map_or(0, Vec::len),
                    match r {
                        Ok((b, _, l)) => format!("ok {} bytes, losses {}", b.len(), l.to_json()),
                        Err(e) => format!("SKIP {e}"),
                    }
                );
            }
        }
    }

    #[test]
    fn base64_reads() {
        assert_eq!(b64("aGVsbG8=").unwrap(), b"hello");
        assert_eq!(b64("AAEC").unwrap(), [0, 1, 2]);
        assert!(b64("!!").is_none());
    }
}
