//! The hub (0.7.20; the contract is `recomp/docs/course-supply.md`): the built-in server as the
//! course supply of the 100 Mario Challenge on every service, and of both Challenge Modes with no
//! service. It deals only courses it holds on the device, so a skip or a clear never waits on the
//! network; its stock comes from one feed (TGRCode, OpenCourse World's public API, or none), the
//! courses harvested from the player's own OpenCourse World play and, when the player chose one,
//! the offline course pack ([`crate::pack`]). (Nextendo Network was a feed until it shut down for
//! good in December 2026, #152; courses it left in a store still read back as `nextendo`.)
//!
//! Routes (all need the local account's token; JSON):
//!
//! | method | path | does |
//! |---|---|---|
//! | GET | `/api/hub` | the feed, its state, the stock per difficulty and the pack's status |
//! | POST | `/api/hub/warm?d=&ruleset=` | Challenge Modes opened: the stock of `d` topped up, the first course held |
//! | PUT | `/api/hub/me` (body `{"service", "pid"}`) | the player's id on the service (own-course exclusion) |
//! | POST | `/api/endless/candidates` (body `{"source", "courses": [...]}`) | course records seen in the player's native play |
//! | PUT | `/api/remote/<source>/<data_id>/data` (body: the game's 0x5C000 file or the plain 0x5BFC0 body) | a course file from the player's native play |
//! | GET | `/api/endless/<d>/wants?ruleset=&source=` | (reserved for in-flow requests, not in 0.7.20: always nothing) |
//! | GET, POST | `/api/pack` (POST body `{"courses", "use"}`) | the pack's status; its size and use |
//! | POST | `/api/pack/cancel`, `/api/pack/resume` | pause / go on with the download |
//! | DELETE | `/api/pack` | delete the pack (courses in a run's queue stay) |
//!
//! The hub's state ([`Hub`]: the feed's health, the course key table for pushed files, the pack,
//! the player's ID on the service, the course records seen in native play) lives in the store;
//! [`start`] starts it with the fetcher over a [`crate::upstream::Chain`] (feed, then pack). The
//! store keeps other sources' courses compressed in `cache/` with their source and IDs
//! ([`crate::Meta::source`], [`game_id`]); the pick deals by the tier order
//! ([`mmk_modes::supply::tier`]) and asks for more below the low-water mark
//! ([`crate::endless`]).

use std::collections::{HashMap, VecDeque};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::Instant;

use mmk_modes::endless::{Difficulty, Ruleset};
use mmk_modes::supply::FeedHealth;
use serde_json::{Value, json};

use crate::upstream::{self, Chain, Decoder, Keys, Options};
use crate::{MAX_UPLOAD, Meta, Store, StoreError, now};
pub use mmk_modes::supply::{FeedState, PackUse, Source};

type Response = (u16, &'static str, Vec<u8>);

/// Course records from native play kept until their file comes (`POST /api/endless/candidates`):
/// the oldest go first past this many.
pub const CANDIDATES_KEPT: usize = 5000;

/// The hub's clock for the feed's state (seconds since the process first asked).
pub fn clock_s() -> u64 {
    static T0: OnceLock<Instant> = OnceLock::new();
    T0.get_or_init(Instant::now).elapsed().as_secs()
}

/// Own uploads take data IDs from 0x100001 up to below this (`Store::next_id` never counts a
/// course of another source and never goes past it). Nintendo's (TGRCode's, the pack's) start at
/// 3,000,004; OpenCourse World's uploads at 1,000,000,000.
pub const OWN_ID_MAX: u32 = 3_000_000;
/// A course of a source whose data ID can't be used as it is (a Nextendo ID in the own range, or
/// one another course already holds) gets the next ID from here (`index.json` `next_alias`).
pub const ALIAS_BASE: u32 = 0xC000_0000;
/// Courses kept per source in `cache/` (ocw, archive; nextendo's from before #152), least recently used out first;
/// never one in a run's queue, never the player's own, never TGRCode's.
pub const CACHE_CAP: usize = 3000;
/// The folder (in the server's) of the compressed copies of other sources' courses
/// (`cache/<code>.z`, deflate); own uploads stay `courses/<code>.bin`.
pub const CACHE_DIR: &str = "cache";

/// The hub's feed, as `mmk_embed_start2` is given it (`hy_feed` on the C side).
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Feed {
    /// `""`: held courses and the pack only.
    None,
    /// `"tgrcode"`.
    TgrCode,
    /// `"ocw:https://<domain>"` or `"ocw:https://<domain>@<ip>"` (`ip`: connect there, with the
    /// domain's name for TLS).
    Ocw { base: String, ip: Option<String> },
}

impl Feed {
    /// The feed named by `s`; None: not one of them.
    pub fn parse(s: &str) -> Option<Feed> {
        match s {
            "" => Some(Feed::None),
            "tgrcode" => Some(Feed::TgrCode),
            _ => {
                let rest = s.strip_prefix("ocw:")?;
                let (base, ip) = match rest.split_once('@') {
                    Some((b, ip)) => (b, Some(ip.to_string())),
                    None => (rest, None),
                };
                if !base.starts_with("https://") && !base.starts_with("http://") {
                    return None;
                }
                Some(Feed::Ocw {
                    base: base.trim_end_matches('/').to_string(),
                    ip,
                })
            }
        }
    }

    /// The name `GET /api/hub` gives (`"none"`, `"tgrcode"`, `"ocw"`).
    pub fn name(&self) -> &'static str {
        match self {
            Feed::None => "none",
            Feed::TgrCode => "tgrcode",
            Feed::Ocw { .. } => "ocw",
        }
    }
}

impl Feed {
    /// The store's source of the feed's courses (None: no feed to pull from).
    pub fn source(&self) -> Option<Source> {
        match self {
            Feed::TgrCode => Some(Source::TgrCode),
            Feed::Ocw { .. } => Some(Source::Ocw),
            Feed::None => None,
        }
    }
}

/// Where 100 Mario's courses come from besides the feed: the SMM1 archive
/// ([`crate::smm1_archive`]), opted into in smm2mods.ini (`smm1_courses=`).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Smm1Use {
    /// SMM2 courses only (the default; SMM1 courses held from before are not dealt).
    #[default]
    Off,
    /// SMM1 archive courses; the feed's SMM2 courses (and the pack's) only while the archive
    /// has none to give or isn't answering.
    Only,
    /// Both, about half each.
    Mix,
}

impl Smm1Use {
    pub fn name(self) -> &'static str {
        match self {
            Smm1Use::Off => "off",
            Smm1Use::Only => "archive",
            Smm1Use::Mix => "mix",
        }
    }
}

/// The SMM1 archive's part of the feed string the C side gives (`hy_feed`): `smm1=archive;<feed>`
/// or `smm1=mix;<feed>` -> (the use, the rest); anything else -> (off, all of it).
pub fn split_smm1(feed: &str) -> (Smm1Use, &str) {
    for (p, u) in [
        ("smm1=archive;", Smm1Use::Only),
        ("smm1=mix;", Smm1Use::Mix),
    ] {
        if let Some(rest) = feed.strip_prefix(p) {
            return (u, rest);
        }
    }
    (Smm1Use::Off, feed)
}

/// What the hub is started with (`MmkEmbedConfig`).
#[derive(Clone, Debug)]
pub struct HubConfig {
    pub feed: Feed,
    /// The SMM1 archive's use (off: none of its requests is ever made).
    pub smm1: Smm1Use,
    /// The pack's folder (`coursepack`, beside the server's); None: no pack.
    pub pack_dir: Option<std::path::PathBuf>,
    pub pack_use: PackUse,
}

/// `course_pack_use=` as the C side gives it (`"fallback"`, `"never"`; anything else: fallback).
pub fn pack_use_of(s: &str) -> PackUse {
    match s {
        "never" => PackUse::Never,
        _ => PackUse::Fallback,
    }
}

/// The hub's state, held by the store (one per server).
pub struct Hub {
    /// None: a server started without a hub (`mmk server`): no feed, no pack, the pick in its
    /// plain order.
    pub config: Option<HubConfig>,
    /// The feed's state (shared with the fetcher).
    pub health: Arc<Mutex<FeedHealth>>,
    /// The SMM1 archive's state and stats (shared with the fetcher), when it is used.
    pub smm1_health: Arc<Mutex<FeedHealth>>,
    pub smm1_stats: Mutex<Option<Arc<Mutex<crate::smm1_archive::Stats>>>>,
    /// The course key table for pushed files (shared with the fetcher).
    pub(crate) decoder: Arc<Mutex<Decoder>>,
    /// The course pack ([`crate::pack::Pack`], as [`crate::pack::start`] attached it to the
    /// store), when the hub has a folder for one.
    pub pack: Option<Arc<crate::pack::Pack>>,
    /// The pack's courses not dealt yet per difficulty, as it last said.
    pub(crate) pack_stock: Arc<Mutex<[Option<usize>; 4]>>,
    /// The player's ID on the service (`PUT /api/hub/me`): a secret, kept here only.
    me: Mutex<Option<(Source, String)>>,
    /// Course records from native play, by (source, data ID), until their file comes.
    candidates: Mutex<Candidates>,
}

/// Course records by (source, data ID), and their keys oldest first.
type Candidates = (HashMap<(Source, u32), Meta>, VecDeque<(Source, u32)>);

impl Hub {
    /// A server's hub with no feed and no pack.
    pub fn none() -> Self {
        Self::new(None, Keys::Find(Vec::new()), None)
    }

    fn new(config: Option<HubConfig>, keys: Keys, pack: Option<Arc<crate::pack::Pack>>) -> Self {
        let feed = config.as_ref().map_or(Feed::None, |c| c.feed.clone());
        let smm1 = config.as_ref().map_or(Smm1Use::Off, |c| c.smm1);
        Self {
            health: Arc::new(Mutex::new(FeedHealth::new(feed != Feed::None))),
            smm1_health: Arc::new(Mutex::new(FeedHealth::new(smm1 != Smm1Use::Off))),
            smm1_stats: Mutex::new(None),
            decoder: Arc::new(Mutex::new(Decoder::new(keys))),
            pack,
            pack_stock: Default::default(),
            me: Mutex::new(None),
            candidates: Default::default(),
            config,
        }
    }

    /// The feed's state now.
    pub fn feed_state(&self) -> FeedState {
        self.health.lock().unwrap().state(clock_s())
    }

    /// The SMM1 archive's use.
    pub fn smm1_use(&self) -> Smm1Use {
        self.config.as_ref().map_or(Smm1Use::Off, |c| c.smm1)
    }

    /// The SMM1 archive's state now (None when it isn't used).
    pub fn smm1_state(&self) -> FeedState {
        self.smm1_health.lock().unwrap().state(clock_s())
    }

    /// The state 100 Mario's notices go by: the archive's when it is the only source, else the
    /// feed's.
    pub fn dealing_state(&self) -> FeedState {
        match self.smm1_use() {
            Smm1Use::Only => self.smm1_state(),
            _ => self.feed_state(),
        }
    }

    pub fn pack_use(&self) -> PackUse {
        self.config
            .as_ref()
            .map_or(PackUse::Fallback, |c| c.pack_use)
    }

    /// The pick deals by the supply's tier order (a hub was started).
    pub fn tiered(&self) -> bool {
        self.config.is_some()
    }

    /// The player's (service, ID) on the service, if the mod gave it.
    pub fn me(&self) -> Option<(Source, String)> {
        self.me.lock().unwrap().clone()
    }

    fn take_candidate(&self, key: (Source, u32)) -> Option<Meta> {
        let mut c = self.candidates.lock().unwrap();
        let m = c.0.remove(&key)?;
        c.1.retain(|k| *k != key);
        Some(m)
    }

    fn keep_candidate(&self, m: Meta) {
        let key = (m.source, m.src_id);
        let mut c = self.candidates.lock().unwrap();
        if c.0.insert(key, m).is_none() {
            c.1.push_back(key);
        }
        while c.1.len() > CANDIDATES_KEPT {
            if let Some(k) = c.1.pop_front() {
                c.0.remove(&k);
            }
        }
    }
}

/// The hub's feed state and stock (C: `mmk_hub_status`): the state, then per difficulty (Easy,
/// Normal, Expert, Super Expert) the held unplayed courses of the service and the pack's.
pub fn status(store: &Store) -> (FeedState, [u32; 4], [u32; 4]) {
    let hub = store.hub();
    let mut service = [0u32; 4];
    let mut pack = [0u32; 4];
    let told = *hub.pack_stock.lock().unwrap();
    for d in Difficulty::ALL {
        let s = store.hub_stock(d);
        service[d.index()] = s.service as u32;
        pack[d.index()] = told[d.index()].unwrap_or(s.pack) as u32;
    }
    (hub.dealing_state(), service, pack)
}

/// The SMM1 archive's held, unplayed courses per difficulty (C: `mmk_hub_status` `smm1`).
pub fn smm1_stock(store: &Store) -> [u32; 4] {
    Difficulty::ALL.map(|d| store.hub_stock(d).smm1 as u32)
}

/// Start the hub for `store` (once; false if it has one already): its state, and the fetcher over
/// `Chain(primary, pack)` when there is anything to pull from. `primary`: the feed's source (as
/// `config.feed` names it; None for no feed); `pack`: the pack's
/// ([`crate::pack::Archive`]).
pub fn start(
    store: Arc<Store>,
    config: HubConfig,
    keys: Keys,
    primary: Option<Box<dyn upstream::Source>>,
    pack: Option<Box<dyn upstream::Source>>,
    opts: Options,
) -> bool {
    start_with(store, config, keys, primary, pack, None, opts)
}

/// [`start`] with the SMM1 archive's client too (when [`HubConfig::smm1`] uses it).
pub fn start_with(
    store: Arc<Store>,
    config: HubConfig,
    keys: Keys,
    primary: Option<Box<dyn upstream::Source>>,
    pack: Option<Box<dyn upstream::Source>>,
    smm1: Option<crate::smm1_archive::Archive>,
    opts: Options,
) -> bool {
    let kind = config.feed.source();
    let smm1_use = config.smm1;
    let extras = config.feed == Feed::TgrCode;
    let pack_use = config.pack_use;
    // (the pack [`crate::pack::start`] opened and attached for this store: one reader and one
    // download per folder, the same the routes and the C API find)
    let opened = config
        .pack_dir
        .as_ref()
        .and_then(|_| crate::pack::of(&store));
    if store.hub.set(Hub::new(Some(config), keys, opened)).is_err() {
        return false;
    }
    // (made now, so the app can keep it out of the iOS backup before anything is cached)
    if let Err(e) = std::fs::create_dir_all(store.dir().join(CACHE_DIR)) {
        eprintln!("[hub] {CACHE_DIR}: {e}");
    }
    let hub = store.hub();
    let primary = match (kind, primary) {
        (Some(k), Some(p)) => Some((k, p)),
        _ => None,
    };
    let smm1 = smm1.filter(|_| smm1_use != Smm1Use::Off).map(|a| {
        *hub.smm1_stats.lock().unwrap() = Some(a.stats());
        upstream::Smm1Lane::new(a, smm1_use, hub.smm1_health.clone())
    });
    if primary.is_some() || pack.is_some() || smm1.is_some() {
        let chain = Chain {
            smm1,
            primary,
            pack,
            pack_use,
            health: hub.health.clone(),
            pack_stock: hub.pack_stock.clone(),
            extras,
        };
        upstream::start_chain(store.clone(), chain, hub.decoder.clone(), opts);
    }
    true
}

/// [`start`] with the sources `config` names: TGRCode's API, OCW's public API
/// ([`crate::ocw::Ocw`]), the pack in `config.pack_dir` ([`crate::pack::Archive`]). `image`: the
/// game's executable as loaded, where the course key table is found (TGRCode's and OCW's files
/// need it: without it they are not asked).
pub fn start_feed(store: Arc<Store>, config: HubConfig, image: Option<&[u8]>) -> bool {
    let keys = Keys::Find(image.map(|i| vec![i.to_vec()]).unwrap_or_default());
    let primary: Option<Box<dyn upstream::Source>> = match (&config.feed, image) {
        (Feed::TgrCode, Some(_)) => Some(Box::new(upstream::TgrCode::new())),
        (Feed::Ocw { base, ip }, Some(_)) => {
            // (its catalogue in cache/, which iOS doesn't back up)
            let cache = store.dir().join(CACHE_DIR);
            let _ = std::fs::create_dir_all(&cache);
            // (tests: MMK_OCW_TEST_BASE=http://127.0.0.1:<port> - a local stand-in for OCW's public
            // API and files, on this machine only; real OCW is HTTPS, B14)
            let ocw = match std::env::var("MMK_OCW_TEST_BASE") {
                Ok(t) if is_loopback_base(&t) => {
                    eprintln!("[hub] OpenCourse World's feed from the test stand-in at {t}");
                    crate::ocw::Ocw::with_bases(&t, &t, None)
                }
                _ => crate::ocw::Ocw::new(base, ip.as_deref()),
            };
            Some(Box::new(ocw.with_catalogue(&cache)))
        }
        (Feed::TgrCode | Feed::Ocw { .. }, None) => {
            eprintln!("[hub] no game image: no course key table, the feed is not asked");
            None
        }
        _ => None,
    };
    // (opened once, attached to the store for /api/pack and the C API; its download goes on if it
    // was going when the app stopped)
    let pack: Option<Box<dyn upstream::Source>> = config.pack_dir.as_ref().map(|dir| {
        let pack = crate::pack::start(&store, dir, config.pack_use);
        Box::new(pack.archive()) as Box<dyn upstream::Source>
    });
    let smm1 = (config.smm1 != Smm1Use::Off).then(|| {
        // (tests: MMK_SMM1_TEST_BASE=http://127.0.0.1:<port> - tools/smm1_archive_mock.py, this
        // machine only)
        let base = match std::env::var("MMK_SMM1_TEST_BASE") {
            Ok(t) if is_loopback_base(&t) => {
                eprintln!("[hub] the SMM1 archive from the test stand-in at {t}");
                t
            }
            _ => crate::smm1_archive::DEFAULT_BASE.to_string(),
        };
        eprintln!(
            "[hub] SMM1 archive courses: {} (a community archive with no published terms; read only)",
            config.smm1.name()
        );
        crate::smm1_archive::Archive::new(&base, Some(store.dir()))
    });
    let opts = Options::for_feed(config.feed.source());
    start_with(store, config, keys, primary, pack, smm1, opts)
}

/// A source the player's native play may push courses of (not the device's own; not Nextendo's,
/// which shut down for good: #152).
fn pushed(s: Source) -> bool {
    !matches!(s, Source::Local | Source::Nextendo | Source::Smm1)
}

/// The data ID the game is given for a course of `source` with the source's own `src_id` (the
/// store's code is always `smm2_data_id_to_code(game_id)`, so the mod's `code_to_data_id` gives
/// it back): `src_id` itself, unless it is a Nextendo ID in the own range (0x100000 up to
/// [`OWN_ID_MAX`]) or `held` says another (source, ID) holds that code already - then
/// `*next_alias` (from [`ALIAS_BASE`]), which moves on. `held(id)`: the (source, source's ID)
/// of the course the store holds under `id`'s code, if any (that same course: `src_id` back).
/// Asked only for a course the store doesn't hold yet under its (source, src_id); `Meta` keeps
/// both IDs.
pub fn game_id(
    source: Source,
    src_id: u32,
    held: &dyn Fn(u32) -> Option<(Source, u32)>,
    next_alias: &mut u32,
) -> u32 {
    let own_range = source == Source::Nextendo && (0x10_0000..OWN_ID_MAX).contains(&src_id);
    // (an SMM1 archive course: its level ID in a range of its own, never an SMM2 data ID)
    let id = if source == Source::Smm1 {
        crate::smm1_archive::game_data_id(src_id)
    } else {
        src_id
    };
    let taken = held(id).is_some_and(|h| h != (source, src_id));
    if !own_range && !taken {
        return id;
    }
    // (the next alias no course holds; nothing is refused for a collision)
    loop {
        let id = *next_alias;
        *next_alias = next_alias.saturating_add(1);
        if held(id).is_none() || id == u32::MAX {
            return id;
        }
    }
}

/// `http://127.0.0.1:<port>` or `http://localhost:<port>` (an optional path after it), nothing
/// else: no user part, no other host (`MMK_OCW_TEST_BASE`).
fn is_loopback_base(t: &str) -> bool {
    let Some(rest) = t.strip_prefix("http://") else {
        return false;
    };
    let authority = rest.split(['/', '?', '#']).next().unwrap_or_default();
    let Some((host, port)) = authority.rsplit_once(':') else {
        return false;
    };
    matches!(host, "127.0.0.1" | "localhost")
        && !port.is_empty()
        && port.bytes().all(|b| b.is_ascii_digit())
}

/// A course record from a source with only its IDs (the rest from its file on import).
fn bare(source: Source, src_id: u32) -> Meta {
    Meta {
        code: String::new(),
        data_id: src_id,
        name: String::new(),
        description: String::new(),
        maker: String::new(),
        style: String::new(),
        theme: 0,
        uploaded: 0,
        plays: 0,
        clears: 0,
        attempts: 0,
        likes: 0,
        boos: 0,
        owner: 0,
        maker_id: String::new(),
        record_ms: 0,
        record_holder: String::new(),
        record_verified: false,
        first_clear: String::new(),
        upstream: true,
        based_on: String::new(),
        based_on_maker: String::new(),
        source,
        src_id,
        display_code: String::new(),
        maker_pid: String::new(),
        hint: -1,
        used: 0,
        in_main: false,
    }
}

/// A course record of `POST /api/endless/candidates` (I2) as metadata; Err: why it is refused.
fn candidate_meta(source: Source, c: &Value) -> Result<Meta, String> {
    let id = c["data_id"]
        .as_u64()
        .filter(|&i| i > 0 && i <= u32::MAX as u64)
        .ok_or("no data_id")? as u32;
    let s = |k: &str| c[k].as_str().unwrap_or_default().to_string();
    let n = |k: &str| c[k].as_u64().unwrap_or(0);
    let mut m = bare(source, id);
    m.display_code = s("code").chars().take(32).collect();
    m.name = s("name").chars().take(64).collect();
    m.maker = s("maker").chars().take(32).collect();
    m.maker_pid = s("maker_pid");
    if !m.maker_pid.bytes().all(|b| b.is_ascii_digit()) {
        return Err("maker_pid: a decimal number".into());
    }
    m.style = c["style"]
        .as_u64()
        .and_then(|i| ["M1", "M3", "MW", "WU", "3W"].get(i as usize))
        .map_or(String::new(), |s| s.to_string());
    m.theme = n("theme").min(255) as u8;
    m.uploaded = n("uploaded");
    m.plays = n("plays");
    m.clears = n("clears");
    m.attempts = n("attempts");
    m.likes = n("likes");
    m.boos = n("boos");
    m.hint = c["searched_d"].as_i64().unwrap_or(-1).clamp(-1, 3) as i8;
    Ok(m)
}

/// The hub's routes (above); None: not one of them.
pub(crate) fn route(
    store: &Store,
    method: &str,
    parts: &[&str],
    q: &HashMap<String, String>,
    who: Option<&str>,
    body: &[u8],
) -> Option<Response> {
    let ours = matches!(
        (method, parts),
        ("GET", ["api", "hub"])
            | ("GET", ["api", "hub", "smm1"])
            | ("POST", ["api", "hub", "warm"])
            | ("PUT", ["api", "hub", "me"])
            | ("POST", ["api", "endless", "candidates"])
            | ("GET", ["api", "endless", _, "wants"])
            | ("PUT", ["api", "remote", _, _, "data"])
            | ("GET" | "POST" | "DELETE", ["api", "pack"])
            | ("POST", ["api", "pack", "cancel" | "resume"])
    );
    if !ours {
        return None;
    }
    let resp = |status: u16, msg: &str| {
        (
            status,
            "application/json",
            serde_json::to_vec(&json!({ "error": msg })).unwrap(),
        )
    };
    if who.is_none() {
        return Some(resp(401, "sign in"));
    }
    if parts.get(1) == Some(&"pack") {
        return Some(pack_route(store, method, parts, body));
    }
    let ok = |status: u16, v: Value| (status, "application/json", serde_json::to_vec(&v).unwrap());
    let hub = store.hub();
    if (method, parts) == ("GET", &["api", "hub", "smm1"][..]) {
        return Some(ok(200, smm1_json(store)));
    }
    let difficulty = |name: Option<&str>| name.and_then(Difficulty::from_name);
    Some(match (method, parts) {
        ("GET", ["api", "hub"]) => ok(200, hub_json(store)),
        ("POST", ["api", "hub", "warm"]) => {
            let Some(d) = difficulty(q.get("d").map(String::as_str)) else {
                return Some(resp(400, "d: easy, normal, expert or super_expert"));
            };
            let ruleset = match q.get("ruleset").map(|r| Ruleset::from_name(r)) {
                None => Ruleset::Hundred,
                Some(Some(r)) => r,
                Some(None) => return Some(resp(400, "ruleset: smm2 or hundred")),
            };
            let held = store.hub_warm(who.unwrap_or_default(), d, ruleset);
            ok(202, json!({ "held_ahead": held }))
        }
        ("PUT", ["api", "hub", "me"]) => {
            let v = serde_json::from_slice::<Value>(body).unwrap_or(Value::Null);
            let service = match v["service"].as_str() {
                Some("ocw") => Source::Ocw,
                _ => return Some(resp(400, "service: ocw")),
            };
            let pid = v["pid"].as_str().unwrap_or_default();
            if pid.is_empty() || pid.len() > 20 || !pid.bytes().all(|b| b.is_ascii_digit()) {
                return Some(resp(400, "pid: a decimal number"));
            }
            // (a secret: never logged)
            *hub.me.lock().unwrap() = Some((service, pid.to_string()));
            (204, "application/json", Vec::new())
        }
        ("POST", ["api", "endless", "candidates"]) => {
            let v = serde_json::from_slice::<Value>(body).unwrap_or(Value::Null);
            let Some(source) = v["source"]
                .as_str()
                .and_then(Source::from_name)
                .filter(|s| pushed(*s))
            else {
                return Some(resp(400, "source: ocw, tgrcode or archive"));
            };
            let (mut accepted, mut known, mut refused) = (0, 0, Vec::new());
            for c in v["courses"].as_array().into_iter().flatten() {
                match candidate_meta(source, c) {
                    Ok(m) if store.held_from(source, m.src_id).is_some() => known += 1,
                    Ok(m) => {
                        hub.keep_candidate(m);
                        accepted += 1;
                    }
                    Err(why) => refused.push(json!({ "data_id": c["data_id"], "why": why })),
                }
            }
            ok(
                200,
                json!({ "accepted": accepted, "known": known, "refused": refused }),
            )
        }
        ("GET", ["api", "endless", d, "wants"]) => {
            let Some(d) = difficulty(Some(d)) else {
                return Some(resp(404, "no such difficulty"));
            };
            // (in-flow requests are not in 0.7.20: nothing to do)
            let s = store.hub_stock(d);
            ok(
                200,
                json!({ "search": 0, "files": [], "held_ahead": s.service + s.pack }),
            )
        }
        ("PUT", ["api", "remote", source, id, "data"]) => {
            let Some(source) = Source::from_name(source).filter(|s| pushed(*s)) else {
                return Some(resp(400, "unknown source"));
            };
            let Some(id) = id.parse::<u32>().ok().filter(|&i| i > 0) else {
                return Some(resp(400, "data_id: a number"));
            };
            if body.len() > MAX_UPLOAD {
                return Some(resp(413, "too large"));
            }
            let Some(plain) = hub.decoder.lock().unwrap().body(body) else {
                return Some(resp(422, "not a course file it can read"));
            };
            let known = store.held_from(source, id);
            let meta = known
                .clone()
                .or_else(|| hub.take_candidate((source, id)))
                .unwrap_or_else(|| bare(source, id));
            match store.import(&plain, meta) {
                Ok(m) => ok(
                    200,
                    json!({ "code": m.code, "game_id": m.data_id, "known": known.is_some() }),
                ),
                Err(StoreError::NotACourse(e)) => resp(422, &e),
                Err(StoreError::TooLarge) => resp(413, "too large"),
                Err(e) => resp(500, &format!("{e:?}")),
            }
        }
        _ => return None,
    })
}

/// `GET /api/hub`.
fn hub_json(store: &Store) -> Value {
    let hub = store.hub();
    let (state, service, pack) = status(store);
    let feed = hub.config.as_ref().map_or(Feed::None, |c| c.feed.clone());
    let since = {
        let h = hub.health.lock().unwrap();
        now().saturating_sub(clock_s().saturating_sub(h.since_s))
    };
    let stock: serde_json::Map<String, Value> = Difficulty::ALL
        .iter()
        .map(|d| {
            let i = d.index();
            (
                d.name().to_string(),
                json!({ "service": service[i], "pack": pack[i] }),
            )
        })
        .collect();
    let pack_json = match &hub.pack {
        Some(p) => p.status().to_json(),
        None => crate::pack::PackStatus {
            state: crate::pack::PackState::None,
            have: 0,
            want: 0,
            played: 0,
            bytes: 0,
            total_est: 0,
            pack_use: hub.pack_use(),
            error: String::new(),
        }
        .to_json(),
    };
    json!({ "feed": feed.name(), "feed_state": state.name(), "since": since, "stock": stock,
            "pack": pack_json, "smm1": {
                "use": hub.smm1_use().name(),
                "state": hub.smm1_state().name(),
            } })
}

/// `GET /api/hub/smm1`: the SMM1 archive's use, state and stats (requests sent, converted,
/// skipped and why).
fn smm1_json(store: &Store) -> Value {
    let hub = store.hub();
    let stats = hub
        .smm1_stats
        .lock()
        .unwrap()
        .as_ref()
        .map(|s| s.lock().unwrap().to_json());
    json!({
        "use": hub.smm1_use().name(),
        "state": hub.smm1_state().name(),
        "source": crate::smm1_archive::DEFAULT_BASE,
        "terms": "none published (a community archive: read only, a few requests a minute)",
        "stats": stats,
    })
}

/// `/api/pack` and its actions (WP3's; [`route`] has checked the path and the account): the pack
/// [`crate::pack::start`] attached to this store answers ([`crate::pack::route`]).
pub(crate) fn pack_route(store: &Store, method: &str, parts: &[&str], body: &[u8]) -> Response {
    crate::pack::route(store, method, parts, body)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn feeds_parse() {
        assert_eq!(Feed::parse(""), Some(Feed::None));
        assert_eq!(Feed::parse("tgrcode"), Some(Feed::TgrCode));
        assert_eq!(Feed::parse("nextendo"), None);
        assert_eq!(
            Feed::parse("ocw:https://opencourse.world/"),
            Some(Feed::Ocw {
                base: "https://opencourse.world".into(),
                ip: None
            })
        );
        assert_eq!(
            Feed::parse("ocw:https://opencourse.world@203.0.113.7"),
            Some(Feed::Ocw {
                base: "https://opencourse.world".into(),
                ip: Some("203.0.113.7".into())
            })
        );
        assert_eq!(Feed::parse("ocw:opencourse.world"), None);
        assert_eq!(Feed::parse("local"), None);
    }

    fn tmp(name: &str) -> std::path::PathBuf {
        let d =
            std::env::temp_dir().join(format!("mmk-hub-{name}-{}-{}", std::process::id(), now()));
        let _ = std::fs::remove_dir_all(&d);
        d
    }

    /// A made-up key table (tests only; the game's own is never part of the project).
    fn table() -> mmk_formats::smm2::KeyTable {
        std::array::from_fn(|i| 0x9E37_79B9u32.wrapping_mul(i as u32 + 1) | 0x0101_0101)
    }

    fn body(style: &str, theme: u8) -> Vec<u8> {
        let mut c = mmk_formats::smm2::Course::blank(style);
        c.main.header.theme = theme;
        c.to_bytes().unwrap()
    }

    fn bcd(body: &[u8]) -> Vec<u8> {
        use mmk_formats::smm2::crypto;
        crypto::encrypt_bcd(
            body,
            &table(),
            crypto::default_header(),
            [7; 16],
            [1, 2, 3, 4],
        )
        .unwrap()
    }

    /// A request as the mod makes it: (status, JSON body).
    fn call(
        store: &Store,
        method: &str,
        url: &str,
        token: Option<&str>,
        body: &[u8],
    ) -> (u16, Value) {
        let headers: Vec<(String, String)> = token
            .map(|t| vec![("Authorization".into(), format!("Bearer {t}"))])
            .unwrap_or_default();
        let (st, _, b) = crate::handle(store, method, url, &headers, body);
        (st, serde_json::from_slice(&b).unwrap_or(Value::Null))
    }

    fn token(store: &Store) -> String {
        let (st, v) = call(store, "POST", "/api/accounts", None, br#"{"name":"Pia"}"#);
        assert_eq!(st, 201);
        v["token"].as_str().unwrap().to_string()
    }

    fn config(feed: Feed) -> HubConfig {
        HubConfig {
            feed,
            smm1: Smm1Use::Off,
            pack_dir: None,
            pack_use: PackUse::Fallback,
        }
    }

    #[test]
    fn the_routes_need_the_account() {
        let dir = tmp("auth");
        let store = Store::open(&dir).unwrap();
        let q = HashMap::new();
        assert_eq!(
            route(&store, "GET", &["api", "hub"], &q, None, b"")
                .unwrap()
                .0,
            401
        );
        assert_eq!(
            route(&store, "GET", &["api", "hub"], &q, Some("M"), b"")
                .unwrap()
                .0,
            200
        );
        assert!(route(&store, "GET", &["api", "endless"], &q, Some("M"), b"").is_none());
        assert!(
            route(
                &store,
                "POST",
                &["api", "endless", "easy", "start"],
                &q,
                Some("M"),
                b""
            )
            .is_none()
        );
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn start_feed_opens_the_pack_once_for_the_hub_the_routes_and_the_c_api() {
        // (integration of WP2 and WP3: one Pack per folder, the hub's, /api/pack's and
        // pack::current's the same; its Archive is the hub's source and says its stock)
        let dir = tmp("startfeed");
        let store = Arc::new(Store::open(dir.join("server")).unwrap());
        let t = token(&store);
        let cfg = HubConfig {
            feed: Feed::None,
            smm1: Smm1Use::Off,
            pack_dir: Some(dir.join("coursepack")),
            pack_use: PackUse::Fallback,
        };
        assert!(start_feed(store.clone(), cfg, None));
        let attached = crate::pack::of(&store).expect("attached");
        let held = store.hub().pack.clone().expect("the hub's pack");
        assert!(Arc::ptr_eq(&attached, &held));
        let (st, v) = call(&store, "GET", "/api/pack", Some(&t), b"");
        assert_eq!((st, v["state"].as_str()), (200, Some("none")));
        let (st, v) = call(&store, "GET", "/api/hub", Some(&t), b"");
        assert_eq!((st, v["pack"]["state"].as_str()), (200, Some("none")));
        let (_, _, pack) = status(&store);
        assert_eq!(pack, [0; 4]);
        let mut a = held.archive();
        assert_eq!(upstream::Source::stock(&mut a, Difficulty::Easy), Some(0));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn the_hub_says_its_feed_state_and_stock() {
        let dir = tmp("status");
        let store = Arc::new(Store::open(&dir).unwrap());
        // (a server with no hub: no feed)
        let t = token(&store);
        let (st, v) = call(&store, "GET", "/api/hub", Some(&t), b"");
        assert_eq!(
            (st, v["feed"].as_str(), v["feed_state"].as_str()),
            (200, Some("none"), Some("none"))
        );
        assert!(start(
            store.clone(),
            config(Feed::None),
            Keys::Find(Vec::new()),
            None,
            None,
            Options::for_feed(None)
        ));
        assert!(
            !start(
                store.clone(),
                config(Feed::None),
                Keys::Find(Vec::new()),
                None,
                None,
                Options::for_feed(None)
            ),
            "once"
        );
        let m = store
            .import(&body("M1", 0), {
                let mut m = bare(Source::Ocw, 7_000_001);
                m.attempts = 100;
                m.clears = 90; // (fail rate 10: Easy's and Normal's band)
                m
            })
            .unwrap();
        let (_, v) = call(&store, "GET", "/api/hub", Some(&t), b"");
        assert_eq!(
            (v["feed"].as_str(), v["feed_state"].as_str()),
            (Some("none"), Some("none"))
        );
        assert_eq!(v["stock"]["easy"]["service"], 1);
        assert_eq!(v["stock"]["normal"]["service"], 1);
        assert_eq!(v["stock"]["expert"]["service"], 0);
        assert_eq!(v["stock"]["easy"]["pack"], 0);
        assert_eq!(v["pack"]["state"].as_str(), Some("none"));
        assert!(v["since"].as_u64().unwrap() > 1_700_000_000);
        assert_eq!(status(&store), (FeedState::None, [1, 1, 0, 0], [0; 4]));
        // played: not stock any more
        store.note_played("someone", &m.code).unwrap();
        assert_eq!(status(&store).1, [0; 4]);
        // (the reserved in-flow route: nothing to do)
        let (st, v) = call(
            &store,
            "GET",
            "/api/endless/easy/wants?ruleset=hundred&source=ocw",
            Some(&t),
            b"",
        );
        assert_eq!(
            (
                st,
                v["search"].as_u64(),
                v["files"].as_array().map(Vec::len)
            ),
            (200, Some(0), Some(0))
        );
        assert_eq!(
            call(&store, "GET", "/api/endless/hardest/wants", Some(&t), b"").0,
            404
        );
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn courses_from_native_play_are_held_with_their_records() {
        let dir = tmp("push");
        let store = Arc::new(Store::open(&dir).unwrap());
        assert!(start(
            store.clone(),
            config(Feed::None),
            Keys::Table(Box::new(table())),
            None,
            None,
            Options::for_feed(None)
        ));
        let t = token(&store);
        let t = Some(t.as_str());
        let cands = json!({"source": "ocw", "courses": [
            {"data_id": 1_000_000_005u64, "code": "OC-CODE-1", "name": "Pushed", "maker": "Oc", "maker_pid": "77",
             "style": 1, "theme": 2, "class": -1, "searched_d": 1, "plays": 40, "clears": 10,
             "attempts": 120, "likes": 3, "boos": 1, "uploaded": 1_765_000_000u64},
            {"code": "no id"},
            {"data_id": 5, "maker_pid": "not a number"}]});
        let (st, v) = call(
            &store,
            "POST",
            "/api/endless/candidates",
            t,
            cands.to_string().as_bytes(),
        );
        assert_eq!(
            (st, v["accepted"].as_u64(), v["known"].as_u64()),
            (200, Some(1), Some(0))
        );
        assert_eq!(v["refused"].as_array().unwrap().len(), 2);
        assert_eq!(v["refused"][1]["data_id"], 5);
        // the listed course is not held (not dealt) until its file comes
        assert!(store.held_from(Source::Ocw, 1_000_000_005).is_none());
        // its file, as the game has it (encrypted)
        let (st, v) = call(
            &store,
            "PUT",
            "/api/remote/ocw/1000000005/data",
            t,
            &bcd(&body("M3", 2)),
        );
        assert_eq!((st, v["known"].as_bool()), (200, Some(false)), "{v}");
        let code = v["code"].as_str().unwrap().to_string();
        assert_eq!(v["game_id"].as_u64(), Some(1_000_000_005));
        let m = store.get(&code).unwrap();
        assert_eq!(
            (m.source, m.src_id, m.name.as_str(), m.display_code()),
            (Source::Ocw, 1_000_000_005, "Pushed", "OC-CODE-1")
        );
        assert_eq!(
            (m.attempts, m.clears, m.maker_pid.as_str(), m.hint, m.theme),
            (120, 10, "77", 1, 2)
        );
        assert_eq!(store.data(&code).unwrap(), body("M3", 2));
        assert!(dir.join(format!("cache/{code}.z")).exists());
        // the same again: known; then a plain body with no record: held, unrated, named from the file
        let (st, v) = call(
            &store,
            "PUT",
            "/api/remote/ocw/1000000005/data",
            t,
            &bcd(&body("M3", 2)),
        );
        assert_eq!(
            (st, v["known"].as_bool(), v["code"].as_str()),
            (200, Some(true), Some(code.as_str()))
        );
        let (st, v) = call(
            &store,
            "PUT",
            "/api/remote/ocw/1000000614/data",
            t,
            &body("MW", 0),
        );
        assert_eq!((st, v["game_id"].as_u64()), (200, Some(1_000_000_614)));
        let m = store.get(v["code"].as_str().unwrap()).unwrap();
        assert_eq!(
            (m.source, m.attempts, m.style.as_str()),
            (Source::Ocw, 0, "MW")
        );
        // a candidate already held: known
        let again = json!({"source": "ocw", "courses": [{"data_id": 1_000_000_614u64}]});
        let (_, v) = call(
            &store,
            "POST",
            "/api/endless/candidates",
            t,
            again.to_string().as_bytes(),
        );
        assert_eq!(
            (v["accepted"].as_u64(), v["known"].as_u64()),
            (Some(0), Some(1))
        );
        // refused
        assert_eq!(
            call(&store, "PUT", "/api/remote/ocw/9/data", t, b"not a course").0,
            422
        );
        // (Nextendo Network shut down: #152)
        assert_eq!(
            call(
                &store,
                "PUT",
                "/api/remote/nextendo/9/data",
                t,
                &body("M1", 0)
            )
            .0,
            400
        );
        assert_eq!(
            call(
                &store,
                "PUT",
                "/api/remote/elsewhere/9/data",
                t,
                &body("M1", 0)
            )
            .0,
            400
        );
        assert_eq!(
            call(&store, "PUT", "/api/remote/local/9/data", t, &body("M1", 0)).0,
            400
        );
        assert_eq!(
            call(&store, "PUT", "/api/remote/ocw/x/data", t, &body("M1", 0)).0,
            400
        );
        assert_eq!(
            call(
                &store,
                "PUT",
                "/api/remote/ocw/9/data",
                t,
                &vec![0; crate::MAX_UPLOAD + 1]
            )
            .0,
            413
        );
        assert_eq!(
            call(
                &store,
                "POST",
                "/api/endless/candidates",
                t,
                br#"{"source":"x","courses":[]}"#
            )
            .0,
            400
        );
        assert_eq!(
            call(
                &store,
                "PUT",
                "/api/remote/ocw/9/data",
                None,
                &body("M1", 0)
            )
            .0,
            401
        );
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn the_players_own_courses_on_the_service_are_never_dealt() {
        let dir = tmp("me");
        let store = Arc::new(Store::open(&dir).unwrap());
        assert!(start(
            store.clone(),
            config(Feed::None),
            Keys::Find(Vec::new()),
            None,
            None,
            Options::for_feed(None)
        ));
        let t = token(&store);
        let t = Some(t.as_str());
        for (i, pid) in ["41", "41", "99"].iter().enumerate() {
            let mut m = bare(Source::Ocw, 7_000_000 + i as u32);
            m.maker_pid = pid.to_string();
            m.attempts = 100;
            m.clears = 90;
            store.import(&body("M1", 0), m).unwrap();
        }
        assert_eq!(
            call(
                &store,
                "PUT",
                "/api/hub/me",
                t,
                br#"{"service":"ocw","pid":"41"}"#
            )
            .0,
            204
        );
        assert_eq!(
            call(
                &store,
                "PUT",
                "/api/hub/me",
                t,
                br#"{"service":"nextendo","pid":"41"}"#
            )
            .0,
            400
        );
        assert_eq!(
            call(
                &store,
                "PUT",
                "/api/hub/me",
                t,
                br#"{"service":"ocw","pid":"x1"}"#
            )
            .0,
            400
        );
        assert_eq!(store.hub().me(), Some((Source::Ocw, "41".to_string())));
        assert_eq!(
            call(
                &store,
                "POST",
                "/api/endless/easy/start",
                t,
                br#"{"ruleset":"hundred"}"#
            )
            .0,
            201
        );
        let (_, v) = call(
            &store,
            "GET",
            "/api/endless/easy/next?ruleset=hundred",
            t,
            b"",
        );
        let courses = v["courses"].as_array().unwrap();
        assert_eq!(courses.len(), 1, "{v}");
        assert_eq!(courses[0]["game_id"].as_u64(), Some(7_000_002));
        assert_eq!(
            (courses[0]["source"].as_str(), courses[0]["held"].as_bool()),
            (Some("ocw"), Some(true))
        );
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// The SMM1 archive used alone: its courses are fetched (sub areas only where they have
    /// parts), converted, kept apart from SMM2's IDs, skipped with a reason when they can't
    /// convert, dealt in 100 Mario and never in SMM2's Endless; when it goes down the SMM2 courses
    /// held are dealt and it says so.
    #[test]
    fn smm1_archive_courses_deal_in_100_mario() {
        use crate::smm1_archive::{self, stub};
        let main = stub::cdt("M1", &[]);
        let sub = stub::cdt("M1", &[(1, 5, 2)]);
        let mut levels = Vec::new();
        for i in 0..14u32 {
            // easy (90 % cleared); one with a sub area
            let s = (i == 3).then_some(sub.as_slice());
            levels.push(stub::level(100 + i, 90, 100, &main, s));
        }
        // a part SMM2 lacks, and a broken file
        levels.push(stub::level(
            200,
            95,
            100,
            &stub::cdt("M1", &[(51, 20, 2)]),
            None,
        ));
        let mut broken = stub::level(201, 95, 100, &main, None);
        broken["course_data_ash"] = json!("QVNIMGp1bms=");
        levels.push(broken);
        let api = stub::start(levels);
        let dir = tmp("smm1");
        let store = Arc::new(Store::open(&dir).unwrap());
        // two SMM2 courses held already (the fallback), the same band
        for i in 0..2 {
            let mut m = bare(Source::TgrCode, 3_000_104 + i);
            (m.attempts, m.clears) = (100, 90);
            store.import(&body("M1", 0), m).unwrap();
        }
        let mut archive = smm1_archive::Archive::new(&api.base, Some(&dir));
        archive.pacer.interval = std::time::Duration::ZERO;
        let cfg = HubConfig {
            smm1: Smm1Use::Only,
            ..config(Feed::None)
        };
        let opts = Options {
            prime: false,
            ..Options::for_feed(None)
        };
        assert!(start_with(
            store.clone(),
            cfg,
            Keys::Find(Vec::new()),
            None,
            None,
            Some(archive),
            opts
        ));
        let t = token(&store);
        let t = Some(t.as_str());
        // the warm-up finds the stock short and the fetcher fills it
        call(
            &store,
            "POST",
            "/api/hub/warm?d=easy&ruleset=hundred",
            t,
            b"",
        );
        let t0 = std::time::Instant::now();
        while store.hub_stock(Difficulty::Easy).smm1 < 14 && t0.elapsed().as_secs() < 20 {
            std::thread::sleep(std::time::Duration::from_millis(50));
        }
        assert_eq!(store.hub_stock(Difficulty::Easy).smm1, 14);
        let held = store.held_from(Source::Smm1, 103).unwrap();
        assert_eq!(held.data_id, smm1_archive::SMM1_BASE + 103);
        assert_eq!(
            held.display_code,
            mmk_formats::course_id::smm1_data_id_to_code(103)
        );
        assert!(store.held_from(Source::TgrCode, 103).is_none());
        // one search, one sub area: 2 requests
        let paths = api.paths.lock().unwrap().clone();
        assert_eq!(paths.len(), 2, "{paths:?}");
        assert!(paths[0].starts_with("/randomLevels?count=20&minclearrate=66&maxclearrate=100"));
        assert_eq!(paths[1], "/level/103?files=1");
        let (_, v) = call(&store, "GET", "/api/hub/smm1", t, b"");
        assert_eq!(v["use"], "archive");
        assert_eq!(v["stats"]["skipped"]["parts"], 1);
        assert_eq!(v["stats"]["skipped"]["unreadable"], 1);
        assert_eq!(v["stats"]["converted"], 14);
        assert_eq!(v["stats"]["requests_total"], 2);
        assert!(dir.join(smm1_archive::STATS_FILE).is_file());
        // 100 Mario deals SMM1 courses; SMM2's Endless never does
        call(
            &store,
            "POST",
            "/api/endless/easy/start",
            t,
            br#"{"ruleset":"hundred"}"#,
        );
        let (_, v) = call(
            &store,
            "GET",
            "/api/endless/easy/next?ruleset=hundred",
            t,
            b"",
        );
        let courses = v["courses"].as_array().unwrap();
        assert!(!courses.is_empty());
        assert!(courses.iter().all(|c| c["source"] == "smm1"), "{courses:?}");
        // the game refuses one: it is never fetched again and leaves the cache
        let code = courses[0]["code"].as_str().unwrap().to_string();
        let id = store.get(&code).unwrap().src_id;
        let (st, _) = call(
            &store,
            "POST",
            "/api/endless/easy/result?ruleset=hundred",
            t,
            format!(r#"{{"code":"{code}","result":"broken"}}"#).as_bytes(),
        );
        assert_eq!(st, 200);
        assert!(store.held_from(Source::Smm1, id).is_none());
        let (_, v) = call(&store, "GET", "/api/hub/smm1", t, b"");
        assert_eq!(v["stats"]["skipped"]["game_refused"], 1);
        assert_eq!(v["stats"]["game_refused"], json!([id]));
        call(
            &store,
            "POST",
            "/api/endless/normal/start",
            t,
            br#"{"ruleset":"smm2"}"#,
        );
        let (_, v) = call(
            &store,
            "GET",
            "/api/endless/normal/next?ruleset=smm2",
            t,
            b"",
        );
        let courses = v["courses"].as_array().unwrap();
        assert!(courses.iter().all(|c| c["source"] != "smm1"), "{courses:?}");
        // the archive goes down: it says so
        api.down.store(true, std::sync::atomic::Ordering::SeqCst);
        {
            let mut h = store.hub().smm1_health.lock().unwrap();
            for _ in 0..3 {
                h.note(clock_s(), mmk_modes::supply::Answer::Failed);
            }
        }
        let (_, v) = call(&store, "GET", "/api/hub", t, b"");
        assert_eq!(v["smm1"]["state"], "down");
        assert_eq!(v["feed_state"], "down", "the state 100 Mario goes by");
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// Mix: 100 Mario deals SMM1 archive courses and SMM2 courses side by side; the stock is
    /// short when either half is.
    #[test]
    fn smm1_mix_deals_both() {
        use crate::smm1_archive;
        let dir = tmp("smm1mix");
        let store = Arc::new(Store::open(&dir).unwrap());
        // half the low-water mark of each (10 of 20)
        for i in 0..10u32 {
            let mut m = bare(Source::TgrCode, 3_000_200 + i);
            (m.attempts, m.clears) = (100, 90);
            store.import(&body("M1", 0), m).unwrap();
            let level = json!({"name": format!("SMM1 {i}"), "creator": "someone", "clears": 90,
                "total_attempts": 100, "gamestyle": "M1"});
            let m = smm1_archive::meta_of(500 + i, &level);
            store.import(&body("M1", 0), m).unwrap();
        }
        let cfg = HubConfig {
            smm1: Smm1Use::Mix,
            ..config(Feed::None)
        };
        let opts = Options {
            prime: false,
            ..Options::for_feed(None)
        };
        assert!(start_with(
            store.clone(),
            cfg,
            Keys::Find(Vec::new()),
            None,
            None,
            None,
            opts
        ));
        let stock = store.hub_stock(Difficulty::Easy);
        assert_eq!((stock.smm1, stock.smm2), (10, 10));
        assert!(!stock.short(Difficulty::Easy, Smm1Use::Mix));
        let half_short = crate::endless::Stock {
            smm1: 0,
            ..stock
        };
        assert!(half_short.short(Difficulty::Easy, Smm1Use::Mix));
        let t = token(&store);
        let t = Some(t.as_str());
        call(
            &store,
            "POST",
            "/api/endless/easy/start",
            t,
            br#"{"ruleset":"hundred"}"#,
        );
        let (_, v) = call(
            &store,
            "GET",
            "/api/endless/easy/next?count=10&ruleset=hundred",
            t,
            b"",
        );
        let courses = v["courses"].as_array().unwrap();
        let smm1 = courses.iter().filter(|c| c["source"] == "smm1").count();
        assert!(smm1 > 0 && smm1 < courses.len(), "{courses:?}");
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn the_smm1_use_rides_on_the_feed_string() {
        assert_eq!(
            split_smm1("smm1=archive;tgrcode"),
            (Smm1Use::Only, "tgrcode")
        );
        assert_eq!(split_smm1("smm1=mix;"), (Smm1Use::Mix, ""));
        assert_eq!(split_smm1("ocw:https://x"), (Smm1Use::Off, "ocw:https://x"));
        // SMM1 IDs never land on an SMM2 one
        let none = |_: u32| None;
        let mut alias = ALIAS_BASE;
        assert_eq!(
            game_id(Source::Smm1, 3_000_004, &none, &mut alias),
            crate::smm1_archive::SMM1_BASE + 3_000_004
        );
    }

    #[test]
    fn warming_up_draws_the_runs_first_batch() {
        let dir = tmp("warm");
        let store = Arc::new(Store::open(&dir).unwrap());
        assert!(start(
            store.clone(),
            config(Feed::None),
            Keys::Find(Vec::new()),
            None,
            None,
            Options::for_feed(None)
        ));
        let t = token(&store);
        let t = Some(t.as_str());
        for i in 0..12 {
            let mut m = bare(Source::Archive, 3_000_004 + i);
            m.attempts = 100;
            m.clears = 90;
            store.import(&body("M1", 0), m).unwrap();
        }
        // no run: the stock
        let (st, v) = call(
            &store,
            "POST",
            "/api/hub/warm?d=easy&ruleset=hundred",
            t,
            b"",
        );
        assert_eq!((st, v["held_ahead"].as_u64()), (202, Some(12)));
        call(
            &store,
            "POST",
            "/api/endless/easy/start",
            t,
            br#"{"ruleset":"hundred"}"#,
        );
        call(
            &store,
            "POST",
            "/api/endless/normal/start",
            t,
            br#"{"ruleset":"smm2"}"#,
        );
        let (st, v) = call(
            &store,
            "POST",
            "/api/hub/warm?d=easy&ruleset=hundred",
            t,
            b"",
        );
        assert_eq!(
            (st, v["held_ahead"].as_u64()),
            (202, Some(10)),
            "a batch drawn, all held"
        );
        let (_, s) = call(&store, "GET", "/api/endless", t, b"");
        assert_eq!(
            s["last"].as_str(),
            Some("normal"),
            "a warm-up doesn't pick the player's last difficulty"
        );
        let (_, v) = call(
            &store,
            "GET",
            "/api/endless/easy/next?ruleset=hundred",
            t,
            b"",
        );
        assert_eq!(
            v["courses"].as_array().unwrap().len(),
            10,
            "the batch the warm-up drew"
        );
        assert_eq!(call(&store, "POST", "/api/hub/warm?d=hard", t, b"").0, 400);
        assert_eq!(
            call(&store, "POST", "/api/hub/warm?d=easy&ruleset=x", t, b"").0,
            400
        );
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// A synthetic course pack in three pieces of ten Easy-band courses, a castle in each: what
    /// [`crate::pack::Archive`] gives the hub (its courses not dealt yet, each body on request).
    struct Synthetic {
        records: Vec<Value>,
        files: HashMap<String, Vec<u8>>,
        dealt: std::collections::HashSet<String>,
    }

    impl Synthetic {
        fn new() -> Self {
            let mut records = Vec::new();
            let mut files = HashMap::new();
            for piece in 0..3u32 {
                for i in 0..10u32 {
                    let id = 3_000_004 + piece * 100 + i;
                    let code = crate::smm2_data_id_to_code(id, false).replace('-', "");
                    let castle = i == 9;
                    files.insert(code.clone(), body("M1", if castle { 2 } else { 0 }));
                    records.push(json!({"course_id": code, "data_id": id, "name": format!("piece {piece} #{i}"),
                        "uploader": {"name": "Maker", "code": "MKR000001"}, "attempts": 100, "clears": 85,
                        "plays": 40, "likes": 9, "boos": 1, "game_style": 0, "theme": if castle { 2 } else { 0 }}));
                }
            }
            Self {
                records,
                files,
                dealt: Default::default(),
            }
        }
    }

    impl upstream::Source for Synthetic {
        fn endless(
            &mut self,
            d: Difficulty,
            count: usize,
        ) -> Result<Vec<Value>, upstream::SourceError> {
            // (in the difficulty's band; a castle page per band, as the pack has: castles come up early)
            let mut out: Vec<Value> = self
                .records
                .iter()
                .filter(|r| !self.dealt.contains(r["course_id"].as_str().unwrap()) && fits(r, d))
                .cloned()
                .collect();
            out.sort_by_key(|r| r["theme"] != json!(2));
            out.truncate(count);
            Ok(out)
        }
        fn course(&mut self, code: &str) -> Result<Vec<u8>, upstream::SourceError> {
            self.dealt.insert(code.to_string());
            self.files
                .get(code)
                .cloned()
                .ok_or_else(|| upstream::SourceError::Failed("no such course".into()))
        }
        fn stock(&mut self, d: Difficulty) -> Option<usize> {
            let left = self
                .records
                .iter()
                .filter(|r| !self.dealt.contains(r["course_id"].as_str().unwrap()) && fits(r, d));
            Some(left.count())
        }
    }

    fn fits(r: &Value, d: Difficulty) -> bool {
        let c = mmk_modes::endless::Candidate {
            attempts: r["attempts"].as_u64().unwrap(),
            clears: r["clears"].as_u64().unwrap(),
            ..Default::default()
        };
        mmk_modes::endless::hundred_fit(&c, d) == mmk_modes::supply::Fit::Band
    }

    fn wait_for(what: &str, mut ok: impl FnMut() -> bool) {
        let t0 = Instant::now();
        while !ok() {
            assert!(t0.elapsed().as_secs() < 20, "{what}");
            std::thread::sleep(std::time::Duration::from_millis(20));
        }
    }

    #[test]
    fn a_whole_hundred_mario_run_from_a_synthetic_pack_ends_on_a_castle() {
        let dir = tmp("pack_run");
        let store = Arc::new(Store::open(&dir).unwrap());
        // no feed (courses=local), the pack after it: the start primes every difficulty
        assert!(start(
            store.clone(),
            config(Feed::None),
            Keys::Find(Vec::new()),
            None,
            Some(Box::new(Synthetic::new())),
            Options::for_feed(None)
        ));
        let t = token(&store);
        let t = Some(t.as_str());
        wait_for(
            "the pack's courses are imported up to Easy's low water",
            // (and the pack has said what it has left: it says so once its fill is done)
            || {
                store.hub_stock(Difficulty::Easy).pack >= supply_low_water(Difficulty::Easy)
                    && status(&store).2[0] == 10
            },
        );
        assert_eq!(
            store.count_of(Source::Archive),
            20,
            "only the low water, not the pack whole"
        );
        let (_, v) = call(&store, "GET", "/api/hub", t, b"");
        assert_eq!(
            (v["feed"].as_str(), v["feed_state"].as_str()),
            (Some("none"), Some("none"))
        );
        assert_eq!(
            v["stock"]["easy"]["pack"], 10,
            "the pack's own count of courses not dealt yet"
        );
        assert_eq!(
            call(
                &store,
                "POST",
                "/api/endless/easy/start",
                t,
                br#"{"ruleset":"hundred"}"#
            )
            .0,
            201
        );
        let mut played: Vec<Value> = Vec::new();
        let mut done = false;
        for _ in 0..40 {
            let (st, v) = call(
                &store,
                "GET",
                "/api/endless/easy/next?ruleset=hundred",
                t,
                b"",
            );
            assert_eq!(st, 200, "{v}");
            let c = v["courses"][0].clone();
            assert_eq!(
                (c["source"].as_str(), c["held"].as_bool()),
                (Some("archive"), Some(true)),
                "{c}"
            );
            let code = c["code"].as_str().unwrap().to_string();
            assert_eq!(
                store.data(&code).unwrap().len(),
                mmk_formats::smm2::COURSE_SIZE
            );
            let r = json!({"code": code, "result": "clear"}).to_string();
            let (st, a) = call(
                &store,
                "POST",
                "/api/endless/easy/result?ruleset=hundred",
                t,
                r.as_bytes(),
            );
            assert_eq!(st, 200, "{a}");
            played.push(c);
            if a["run_complete"].as_bool() == Some(true) {
                done = true;
                break;
            }
        }
        assert!(done, "the run completes");
        assert_eq!(played.len(), 8, "Easy: eight clears");
        assert_eq!(played[7]["theme"], 2, "the last course is a castle");
        // the deals took the stock below its low water: the rest of the pack comes in
        wait_for("the low water refills from the pack", || {
            store.count_of(Source::Archive) == 30
        });
        let _ = std::fs::remove_dir_all(&dir);
    }

    fn supply_low_water(d: Difficulty) -> usize {
        mmk_modes::supply::low_water(d)
    }

    #[test]
    fn game_ids_stay_out_of_the_own_range_and_never_collide() {
        let none = |_: u32| None;
        let mut alias = ALIAS_BASE;
        // Nintendo's, OCW's: as they are
        assert_eq!(
            game_id(Source::Archive, 3_000_004, &none, &mut alias),
            3_000_004
        );
        assert_eq!(
            game_id(Source::Ocw, 1_000_073_490, &none, &mut alias),
            1_000_073_490
        );
        // a Nextendo ID in the own range: an alias
        assert_eq!(
            game_id(Source::Nextendo, 0x10_0005, &none, &mut alias),
            ALIAS_BASE
        );
        assert_eq!(alias, ALIAS_BASE + 1);
        // an ID another source holds: an alias; the same course again: its ID
        let held = |id: u32| (id == 3_500_000).then_some((Source::Archive, 3_500_000));
        assert_eq!(
            game_id(Source::Nextendo, 3_500_000, &held, &mut alias),
            ALIAS_BASE + 1
        );
        assert_eq!(
            game_id(Source::Archive, 3_500_000, &held, &mut alias),
            3_500_000
        );
        assert_eq!(alias, ALIAS_BASE + 2);
    }

    #[test]
    fn the_ocw_test_base_is_loopback_only() {
        assert!(super::is_loopback_base("http://127.0.0.1:8123"));
        assert!(super::is_loopback_base("http://localhost:9/x"));
        for bad in [
            "http://127.0.0.1:@example.org",
            "http://127.0.0.1:80@example.org/",
            "http://127.0.0.1.example.org:80",
            "https://127.0.0.1:80",
            "http://localhost:",
            "http://example.org:80",
        ] {
            assert!(!super::is_loopback_base(bad), "{bad}");
        }
    }
}
