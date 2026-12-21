//! The course supply's pure rules for the Endless Challenge and 100 Mario pick (0.7.20; the contract
//! is `recomp/docs/course-supply.md`): which source a course should come from first (the tier
//! order, OWNER_DECISIONS 3), when a difficulty's stock is short (the low-water mark), and the
//! state of a pull source from its recent answers (ok / slow / down, with separate thresholds for
//! listings and course files).
//!
//! The server applies them (`mmk_server::endless`, `mmk_server::upstream::Chain`); the pick rules
//! take a candidate's tiers from [`tiers`] ([`crate::endless::Candidate::tiers`]).

use crate::endless::Difficulty;

/// Where a held course came from (`Meta.source` in the server's index).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum Source {
    /// The device's own: uploads, and courses held before 0.7.20.
    #[default]
    Local,
    /// TGRCode's archive (`courses=tgrcode`).
    TgrCode,
    /// The offline course pack (Hugging Face `TheGreatRambler/mm2_level`).
    Archive,
    /// OpenCourse World's public API.
    Ocw,
    /// Nextendo Network: harvested from the player's own native play while it ran. It shut down for
    /// good in December 2026 (#152) and nothing adds to it any more; kept so a store that holds
    /// such courses reads them back as they are.
    Nextendo,
    /// The SMM1 archive (Archive Team's 2021 grab of SMM1's course world, through a community
    /// API: `mmk_server::smm1_archive`), converted to SMM2 courses; opt in (`smm1_courses=`).
    Smm1,
}

impl Source {
    /// The name in `index.json`, the HTTP routes and the mod (`"local"`, `"tgrcode"`,
    /// `"archive"`, `"ocw"`, `"nextendo"`, `"smm1"`).
    pub fn name(self) -> &'static str {
        match self {
            Source::Local => "local",
            Source::TgrCode => "tgrcode",
            Source::Archive => "archive",
            Source::Ocw => "ocw",
            Source::Nextendo => "nextendo",
            Source::Smm1 => "smm1",
        }
    }

    pub fn from_name(s: &str) -> Option<Self> {
        Some(match s {
            "local" => Source::Local,
            "tgrcode" => Source::TgrCode,
            "archive" => Source::Archive,
            "ocw" => Source::Ocw,
            "nextendo" => Source::Nextendo,
            "smm1" => Source::Smm1,
            _ => return None,
        })
    }
}

/// The state of the hub's feed (`GET /api/hub` `feed_state`; the numbers are the C side's
/// `EMBED_FEED_*`, runtime/net/embed_server.h).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum FeedState {
    /// No feed: held courses and the pack only (`courses=local`).
    None = 0,
    Ok = 1,
    /// Answering, but slowly (or busy): the pack may fill.
    Slow = 2,
    /// Not answering: the pack fills; asked again after [`DOWN_FOR_S`].
    Down = 3,
    // (4 was Push, Nextendo's push-only feed, until Nextendo Network shut down: #152)
}

impl FeedState {
    pub fn name(self) -> &'static str {
        match self {
            FeedState::None => "none",
            FeedState::Ok => "ok",
            FeedState::Slow => "slow",
            FeedState::Down => "down",
        }
    }
}

/// `course_pack_use=`: "When needed" (fallback) or "Never". There is no "Always"
/// (OWNER_DECISIONS 2).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PackUse {
    Fallback,
    Never,
}

/// How a course fits the difficulty asked for.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Fit {
    /// Rated, in the difficulty's band (the ruleset's: SMM2's clear-rate bands or SMM1's
    /// fail-rate bands).
    Band,
    /// Rated, in a widened band (as `pick` / `pick_hundred` widen today).
    Wide,
    /// Too few attempts to be rated (a band hint at most).
    Unrated,
}

/// The pick's tier for a course: lower is dealt first; None: never dealt. `from_pack`: the
/// course comes from the pack (not imported yet, or imported with source `archive`); every
/// other source counts as the service's (the device's own courses too).
///
/// The order (OWNER_DECISIONS 3; course-supply.md "Tier order"):
/// - Easy and Normal while the feed is Ok: service band, service wide, pack band, pack
///   wide, unrated (0..=4) - the pack only once the service has none left.
/// - Expert and Super Expert, or any difficulty while the feed is Slow, Down or None: service
///   band, pack band, service wide, pack wide, unrated.
/// - `PackUse::Never`: pack courses are None.
pub fn tier(
    from_pack: bool,
    fit: Fit,
    d: Difficulty,
    feed: FeedState,
    pack_use: PackUse,
) -> Option<u8> {
    if from_pack && pack_use == PackUse::Never {
        return None;
    }
    // (the pack goes before the service's widened band where the service has few rated courses -
    // Expert, Super Expert - or isn't answering)
    let pack_early =
        matches!(d, Difficulty::Expert | Difficulty::SuperExpert) || feed != FeedState::Ok;
    Some(match (fit, from_pack, pack_early) {
        (Fit::Band, false, _) => 0,
        (Fit::Wide, false, false) => 1,
        (Fit::Band, true, false) => 2,
        (Fit::Band, true, true) => 1,
        (Fit::Wide, false, true) => 2,
        (Fit::Wide, true, _) => 3,
        (Fit::Unrated, _, _) => 4,
    })
}

/// A course's tier for each [`Fit`] (indexed `Fit as usize`: band, wide, unrated), as the pick
/// rules take it ([`crate::endless::Candidate::tiers`]).
pub fn tiers(
    from_pack: bool,
    d: Difficulty,
    feed: FeedState,
    pack_use: PackUse,
) -> [Option<u8>; 3] {
    [Fit::Band, Fit::Wide, Fit::Unrated].map(|f| tier(from_pack, f, d, feed, pack_use))
}

/// The tiers of a course with no supply order (an offline library, a server with no hub): band,
/// wide, unrated, as the pick rules have always gone.
pub const PLAIN_TIERS: [Option<u8>; 3] = [Some(0), Some(1), Some(4)];

/// Held, unplayed courses per difficulty below which the hub asks its feed for more
/// (`Job::Short(d)`) and the pack is counted on: 20 (12 for Super Expert).
pub fn low_water(d: Difficulty) -> usize {
    match d {
        Difficulty::SuperExpert => 12,
        _ => 20,
    }
}

/// The stock of a difficulty is short.
pub fn short(held_unplayed: usize, d: Difficulty) -> bool {
    held_unplayed < low_water(d)
}

/// A listing answer (a search, a list page) slower than this counts as slow.
pub const SLOW_LIST_MS: u64 = 8_000;
/// A course file slower than this counts as slow (OCW's files took 5-6.3 s while it was
/// healthy, #61: a listing's threshold would flap).
pub const SLOW_FILE_MS: u64 = 20_000;
/// Slow answers in a row before the state is Slow (one outlier doesn't flip it).
pub const SLOW_AFTER: u32 = 2;
/// Answers in time in a row before Slow is Ok again.
pub const OK_AFTER: u32 = 3;
/// Failures in a row (no connection, a timeout, HTTP 5xx) before the state is Down...
pub const DOWN_AFTER_FAILS: u32 = 3;
/// ... or failures only, for this long.
pub const DOWN_AFTER_S: u64 = 120;
/// Once Down, nothing is asked for this long; then one request probes it.
pub const DOWN_FOR_S: u64 = 300;

/// One answer of a pull source.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Answer {
    /// In `ms`; `file`: a course file (else a listing).
    Ok { ms: u64, file: bool },
    /// HTTP 429: counts as slow, never as down.
    Busy,
    /// No connection, a timeout or HTTP 5xx.
    Failed,
}

/// The state of a pull source from its answers ([`FeedState`]); `now_s` is any monotonic clock
/// in seconds.
#[derive(Clone, Debug, Default)]
pub struct FeedHealth {
    pub has_feed: bool,
    pub slow_run: u32,
    pub ok_run: u32,
    pub fail_run: u32,
    pub first_fail_s: Option<u64>,
    pub down_until_s: Option<u64>,
    pub slow: bool,
    /// When the state last changed (`GET /api/hub` `since`), in the caller's clock.
    pub since_s: u64,
}

impl FeedHealth {
    /// A health record for a feed (`has_feed` false: [`FeedState::None`]).
    pub fn new(has_feed: bool) -> Self {
        Self {
            has_feed,
            ..Self::default()
        }
    }

    /// Note an answer.
    pub fn note(&mut self, now_s: u64, answer: Answer) {
        let before = self.state(now_s);
        match answer {
            Answer::Failed => {
                self.ok_run = 0;
                self.fail_run += 1;
                let first = *self.first_fail_s.get_or_insert(now_s);
                if self.fail_run >= DOWN_AFTER_FAILS || now_s.saturating_sub(first) >= DOWN_AFTER_S
                {
                    // (asked again once, as a probe, after DOWN_FOR_S; a failed probe starts the
                    // wait again)
                    self.down_until_s = Some(now_s + DOWN_FOR_S);
                }
            }
            Answer::Busy | Answer::Ok { .. } => {
                self.fail_run = 0;
                self.first_fail_s = None;
                self.down_until_s = None;
                let slow = match answer {
                    Answer::Ok { ms, file } => ms > if file { SLOW_FILE_MS } else { SLOW_LIST_MS },
                    _ => true,
                };
                if slow {
                    self.ok_run = 0;
                    self.slow_run += 1;
                    if self.slow_run >= SLOW_AFTER {
                        self.slow = true;
                    }
                } else {
                    self.slow_run = 0;
                    self.ok_run += 1;
                    if self.ok_run >= OK_AFTER {
                        self.slow = false;
                    }
                }
            }
        }
        if self.state(now_s) != before {
            self.since_s = now_s;
        }
    }

    /// The state now.
    pub fn state(&self, _now_s: u64) -> FeedState {
        if !self.has_feed {
            FeedState::None
        } else if self.down_until_s.is_some() {
            // (Down until an answer comes: the probe after DOWN_FOR_S decides)
            FeedState::Down
        } else if self.slow {
            FeedState::Slow
        } else {
            FeedState::Ok
        }
    }

    /// The source may be asked now (false while Down, until [`DOWN_FOR_S`] have passed: then
    /// once, as a probe).
    pub fn may_ask(&self, now_s: u64) -> bool {
        self.has_feed && self.down_until_s.is_none_or(|t| now_s > t)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use Difficulty::*;
    use FeedState as F;
    use Fit::*;

    #[test]
    fn source_names_round_trip() {
        for s in [
            Source::Local,
            Source::TgrCode,
            Source::Archive,
            Source::Ocw,
            Source::Nextendo,
            Source::Smm1,
        ] {
            assert_eq!(Source::from_name(s.name()), Some(s));
        }
        assert_eq!(Source::from_name("tgr"), None);
    }

    #[test]
    fn tier_easy_normal_service_first() {
        for d in [Easy, Normal] {
            let t = |p, f| tier(p, f, d, F::Ok, PackUse::Fallback);
            assert_eq!(t(false, Band), Some(0));
            assert_eq!(t(false, Wide), Some(1));
            assert_eq!(t(true, Band), Some(2));
            assert_eq!(t(true, Wide), Some(3));
            assert_eq!(t(false, Unrated), Some(4));
        }
    }

    #[test]
    fn tier_pack_fills_hard_bands_and_failing_feeds() {
        let cases = [
            (Expert, F::Ok),
            (SuperExpert, F::Ok),
            (Easy, F::Slow),
            (Normal, F::Down),
            (Easy, F::None),
        ];
        for (d, feed) in cases {
            let t = |p, f| tier(p, f, d, feed, PackUse::Fallback);
            assert_eq!(t(false, Band), Some(0), "{d:?} {feed:?}");
            assert_eq!(t(true, Band), Some(1), "{d:?} {feed:?}");
            assert_eq!(t(false, Wide), Some(2), "{d:?} {feed:?}");
            assert_eq!(t(true, Wide), Some(3), "{d:?} {feed:?}");
            assert_eq!(t(false, Unrated), Some(4), "{d:?} {feed:?}");
        }
    }

    #[test]
    fn tier_never_keeps_the_pack_out() {
        for d in [Easy, Normal, Expert, SuperExpert] {
            for feed in [F::None, F::Ok, F::Slow, F::Down] {
                for fit in [Band, Wide, Unrated] {
                    assert_eq!(tier(true, fit, d, feed, PackUse::Never), None);
                }
                assert!(tier(false, Band, d, feed, PackUse::Never).is_some());
            }
        }
    }

    #[test]
    fn low_water_marks() {
        assert_eq!(low_water(Easy), 20);
        assert_eq!(low_water(SuperExpert), 12);
    }

    #[test]
    fn short_below_low_water() {
        assert!(short(19, Easy));
        assert!(!short(20, Easy));
        assert!(short(11, SuperExpert));
        assert!(!short(12, SuperExpert));
    }

    #[test]
    fn health_slow_needs_two_in_a_row_and_files_have_their_own_threshold() {
        let mut h = FeedHealth::new(true);
        assert_eq!(h.state(0), F::Ok);
        h.note(
            1,
            Answer::Ok {
                ms: 9_000,
                file: false,
            },
        );
        assert_eq!(h.state(1), F::Ok, "one slow listing");
        h.note(
            2,
            Answer::Ok {
                ms: 9_000,
                file: false,
            },
        );
        assert_eq!(h.state(2), F::Slow);
        let mut h = FeedHealth::new(true);
        for t in 0..5 {
            h.note(
                t,
                Answer::Ok {
                    ms: 6_300,
                    file: true,
                },
            ); // OCW's healthy file times
        }
        assert_eq!(h.state(5), F::Ok);
        let mut h = FeedHealth::new(true);
        h.note(1, Answer::Busy);
        h.note(2, Answer::Busy);
        assert_eq!(h.state(2), F::Slow, "busy counts as slow");
        for t in 3..6 {
            h.note(
                t,
                Answer::Ok {
                    ms: 500,
                    file: false,
                },
            );
        }
        assert_eq!(h.state(6), F::Ok, "three in time: ok again");
    }

    #[test]
    fn health_down_after_three_failures_then_a_probe() {
        let mut h = FeedHealth::new(true);
        for t in 0..3 {
            h.note(t, Answer::Failed);
        }
        assert_eq!(h.state(3), F::Down);
        assert!(!h.may_ask(3 + DOWN_FOR_S - 1));
        assert!(h.may_ask(3 + DOWN_FOR_S));
        h.note(
            400,
            Answer::Ok {
                ms: 300,
                file: false,
            },
        );
        assert_eq!(h.state(400), F::Ok);
        // failures only for two minutes count too, however few
        let mut h = FeedHealth::new(true);
        h.note(0, Answer::Failed);
        h.note(DOWN_AFTER_S + 1, Answer::Failed);
        assert_eq!(h.state(DOWN_AFTER_S + 1), F::Down);
    }

    #[test]
    fn health_says_since_when() {
        let mut h = FeedHealth::new(true);
        h.note(
            10,
            Answer::Ok {
                ms: 100,
                file: false,
            },
        );
        assert_eq!(h.since_s, 0, "no change");
        for t in 20..23 {
            h.note(t, Answer::Failed);
        }
        assert_eq!((h.state(22), h.since_s), (F::Down, 22));
        h.note(400, Answer::Busy);
        assert_eq!(
            (h.state(400), h.since_s),
            (F::Ok, 400),
            "one busy answer: not slow yet"
        );
    }

    #[test]
    fn health_none() {
        let mut h = FeedHealth::new(false);
        for t in 0..5 {
            h.note(t, Answer::Failed);
        }
        assert_eq!(h.state(5), F::None);
        assert!(!h.may_ask(5));
    }
}
