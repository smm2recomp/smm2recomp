//! The hub (0.7.20; the contract is `recomp/docs/course-supply.md`): the built-in server as the
//! course supply of the 100 Mario Challenge on every service, and of both Challenge Modes with no
//! service. It deals only courses it holds on the device, so a skip or a clear never waits on the
//! network; its stock comes from one feed (TGRCode, OpenCourse World's public API, Nextendo courses
//! harvested from the player's own play, or none) and, when the player chose one, the offline
//! course pack ([`crate::pack`]).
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
//! | GET | `/api/endless/<d>/wants?ruleset=&source=` | (reserved for the Nextendo in-flow requests, not in 0.7.20: always nothing) |
//! | GET, POST | `/api/pack` (POST body `{"courses", "use"}`) | the pack's status; its size and use |
//! | POST | `/api/pack/cancel`, `/api/pack/resume` | pause / go on with the download |
//! | DELETE | `/api/pack` | delete the pack (courses in a run's queue stay) |
//!
//! WP0 skeleton: the routes answer 501 and the functions are stubs; WP2 (hub, store, routes), WP3
//! (pack) and WP4 (OCW feed) fill them in. The `#[ignore]`d tests say what they must do.

use std::collections::HashMap;

use serde_json::json;

use crate::Store;
pub use mmk_modes::supply::{FeedState, PackUse, Source};

type Response = (u16, &'static str, Vec<u8>);

/// Own uploads take data IDs from 0x100001 up to below this (`Store::next_id` never counts a
/// course of another source and never goes past it). Nintendo's (TGRCode's, the pack's) start at
/// 3,000,004; OpenCourse World's uploads at 1,000,000,000.
pub const OWN_ID_MAX: u32 = 3_000_000;
/// A course of a source whose data ID can't be used as it is (a Nextendo ID in the own range, or
/// one another course already holds) gets the next ID from here (`index.json` `next_alias`).
pub const ALIAS_BASE: u32 = 0xC000_0000;
/// Courses kept per source in `cache/` (nextendo, ocw, archive), least recently used out first;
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
    /// `"nextendo"`: push only.
    Nextendo,
}

impl Feed {
    /// The feed named by `s`; None: not one of them.
    pub fn parse(s: &str) -> Option<Feed> {
        match s {
            "" => Some(Feed::None),
            "tgrcode" => Some(Feed::TgrCode),
            "nextendo" => Some(Feed::Nextendo),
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

    /// The name `GET /api/hub` gives (`"none"`, `"tgrcode"`, `"ocw"`, `"nextendo"`).
    pub fn name(&self) -> &'static str {
        match self {
            Feed::None => "none",
            Feed::TgrCode => "tgrcode",
            Feed::Ocw { .. } => "ocw",
            Feed::Nextendo => "nextendo",
        }
    }
}

/// What the hub is started with (`MmkEmbedConfig`).
#[derive(Clone, Debug)]
pub struct HubConfig {
    pub feed: Feed,
    /// The pack's folder (`coursepack`, beside the server's); None: no pack.
    pub pack_dir: Option<std::path::PathBuf>,
    pub pack_use: PackUse,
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
    _source: Source,
    src_id: u32,
    _held: &dyn Fn(u32) -> Option<(Source, u32)>,
    _next_alias: &mut u32,
) -> u32 {
    src_id // (TODO WP2)
}

/// The hub's routes (above); None: not one of them.
pub(crate) fn route(
    store: &Store,
    method: &str,
    parts: &[&str],
    _q: &HashMap<String, String>,
    who: Option<&str>,
    body: &[u8],
) -> Option<Response> {
    let ours = matches!(
        (method, parts),
        ("GET", ["api", "hub"])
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
    Some(resp(501, "not implemented yet")) // (TODO WP2)
}

/// `/api/pack` and its actions (WP3's; [`route`] has checked the path and the account).
pub(crate) fn pack_route(_store: &Store, _method: &str, _parts: &[&str], _body: &[u8]) -> Response {
    (
        501,
        "application/json",
        serde_json::to_vec(&json!({ "error": "not implemented yet" })).unwrap(),
    ) // (TODO WP3)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn feeds_parse() {
        assert_eq!(Feed::parse(""), Some(Feed::None));
        assert_eq!(Feed::parse("tgrcode"), Some(Feed::TgrCode));
        assert_eq!(Feed::parse("nextendo"), Some(Feed::Nextendo));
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

    #[test]
    fn new_routes_need_the_account_and_are_not_done_yet() {
        let dir = std::env::temp_dir().join(format!("mmk-hub-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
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
            501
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
    #[ignore = "WP2: data IDs of other sources"]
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
}
