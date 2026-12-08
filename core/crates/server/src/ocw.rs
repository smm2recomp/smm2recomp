//! OpenCourse World as the hub's feed (0.7.20; the contract is `recomp/docs/course-supply.md`,
//! WP4): its public REST API, read without logging in (OWNER_DECISIONS 5), paced and cached. No
//! token is ever sent, no NEX request is made, and the player's OCW Endless run (its seed, lives,
//! leaderboard) is never touched.
//!
//! - The catalogue: `GET <base>/api/latest/courses?size=100&offset=<n>` (public; newest first by
//!   row id, so pages shift as courses are uploaded: duplicates are dropped, gaps are fine; a
//!   course's `id` is its code, the data ID decoded from it; `style` and `theme` are names), kept
//!   as `ocw-catalogue.json` in the server's folder and walked a page at a time. Kept: `endless`
//!   and not `deleted`, a data ID of at least 1,000,000,000 (OCW's uploads), an upload time.
//! - Banding: clears and `tries` (OCW's attempts); fewer than 20 tries: unrated. OCW gives every
//!   upload Nintendo's class 0, so its class is not used.
//! - Files: `GET <base>/level_data/<data_id>` (public; the game's 0x5C000 file, decrypted with the
//!   key table found in the game as TGRCode's are).
//! - Pacing: one request at a time, [`INTERVAL_S`] apart; 429 / Retry-After as `upstream`.
//! - `/api` is HTTPS only on OCW's production server: the base is `https://<domain>`. With an `ip`
//!   in ocw-config.json (feed `ocw:https://<domain>@<ip>`) the connection goes to that address
//!   with the domain's name for TLS.
//!
//! WP0 skeleton: the source answers "not done yet"; WP4 fills it in, and the `#[ignore]`d tests
//! say what it must do.

use mmk_modes::endless::Difficulty;
use serde_json::Value;

use crate::upstream::{Source, SourceError};

/// OCW's uploads have data IDs from here (`course_data_id START 1000000000` in its schema).
pub const UPLOAD_ID_START: u32 = 1_000_000_000;
/// Seconds from one request's start to the next's, at least.
pub const INTERVAL_S: u64 = 3;
/// Courses per catalogue page (OCW's most: `size` is capped at 100).
pub const PAGE: usize = 100;

/// OCW's public API as a course source.
pub struct Ocw {
    /// `https://<domain>`.
    pub base: String,
    /// An address to connect to instead of the domain's (ocw-config.json `ip`).
    pub ip: Option<String>,
}

impl Ocw {
    pub fn new(base: &str, ip: Option<&str>) -> Self {
        Self {
            base: base.trim_end_matches('/').to_string(),
            ip: ip.map(str::to_string),
        }
    }
}

/// An OCW course object (`/api/latest/courses`, `orm/course.go`) as the record the hub imports
/// (TGRCode's shape: `course_id`, `data_id`, `name`, `description`, `uploader{name}`,
/// `game_style`, `theme`, `uploaded`, `plays`, `clears`, `attempts` (OCW's `tries`), `likes`,
/// `boos`); None: not one to deal (deleted, not for Endless, not an OCW upload).
pub fn record_of(_course: &Value) -> Option<Value> {
    None // (TODO WP4)
}

impl Source for Ocw {
    fn endless(&mut self, _d: Difficulty, _count: usize) -> Result<Vec<Value>, SourceError> {
        Err(SourceError::Failed(
            "OpenCourse World's feed is not done yet".into(),
        )) // (TODO WP4)
    }

    fn course(&mut self, _code: &str) -> Result<Vec<u8>, SourceError> {
        Err(SourceError::Failed(
            "OpenCourse World's feed is not done yet".into(),
        )) // (TODO WP4)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use mmk_formats::course_id::smm2_data_id_to_code;
    use serde_json::json;

    fn course(data_id: u32, endless: bool, deleted: bool) -> Value {
        // (ocw-server orm/course.go's JSON: "id" is the course code - the data ID is decoded from it
        // - style and theme are names)
        json!({
            "id": smm2_data_id_to_code(data_id, false), "owner_id": "XXX-XXX-XXX",
            "owner": {"id": "XXX-XXX-XXX", "username": "maker1"}, "player_results": [],
            "title": "Castle run", "description": "d", "created": "2025-11-02T10:00:00Z",
            "style": "SMB1", "theme": "Castle", "tag1": 0, "tag2": 0, "upload_time": 35000,
            "clear_condition": 0, "clear_condition_magnitude": 0, "deleted": deleted,
            "plays": 40, "tries": 120, "deaths": 90, "clears": 30, "likes": 4, "boos": 1,
            "like_ratio": 0.8, "boo_ratio": 0.2, "clear_rate": 25.0, "endless": endless, "comment_count": 0
        })
    }

    #[test]
    #[ignore = "WP4: OCW records"]
    fn ocw_courses_become_records() {
        let r = record_of(&course(1_000_000_614, true, false)).unwrap();
        assert_eq!(r["data_id"], 1_000_000_614);
        assert_eq!(r["attempts"], 120);
        assert_eq!(r["clears"], 30);
        assert_eq!(r["uploader"]["name"], "maker1");
        assert_eq!(r["game_style"], 0);
        assert_eq!(r["theme"], 2);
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
    }
}
