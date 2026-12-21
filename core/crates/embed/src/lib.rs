//! The course server inside an app: the recomp starts it in its own process (a static library, C
//! interface in recomp/runtime/net/embed_server.h) so a device needs no server of its own. It
//! serves on 127.0.0.1 only, from a folder in the app's data, with one local account; with an
//! upstream source (`tgrcode`) the Endless Challenge and 100 Mario courses come from there
//! ([`mmk_server::upstream`]). Since 0.7.20 it is the hub ([`mmk_server::hub`]): a feed
//! (TGRCode, OpenCourse World's public API, or
//! none) and the optional course pack.

use std::ffi::{CStr, c_char};
use std::path::{Path, PathBuf};
use std::sync::{Arc, OnceLock};

use mmk_server::hub::{self, Feed, HubConfig};
use mmk_server::{ServeOptions, Store, limits::Limits, serve_background};

static STARTED: OnceLock<Option<(u16, String)>> = OnceLock::new();
/// The server's store, once started (the hub's status is read from it).
static STORE: OnceLock<Arc<Store>> = OnceLock::new();

/// Start the server (once per process; later calls return the first result).
///
/// - `dir`: its folder (created).
/// - `upstream`: `"tgrcode"` or null.
/// - `image`, `image_len`: the game's executable as loaded (read-only and data segments), where
///   the course key table is found with the first download; null when there is no upstream.
/// - `name`: the local account's name (made once, its token kept in `dir`).
/// - `token_out`, `token_cap`: the account's token, NUL-terminated.
///
/// Returns the port on 127.0.0.1, 0 on failure (the reason is on stderr).
///
/// # Safety
/// The strings are NUL-terminated; `image` points at `image_len` readable bytes (or is null);
/// `token_out` has room for `token_cap` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn mmk_embed_start(
    dir: *const c_char,
    upstream: *const c_char,
    image: *const u8,
    image_len: usize,
    name: *const c_char,
    token_out: *mut c_char,
    token_cap: usize,
) -> u16 {
    let s = |p: *const c_char| {
        (!p.is_null()).then(|| unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned())
    };
    let (Some(dir), Some(name)) = (s(dir), s(name)) else {
        return 0;
    };
    let feed = match s(upstream).as_deref() {
        Some("tgrcode") => Feed::TgrCode,
        Some(other) => {
            eprintln!("[embed-server] unknown upstream {other}");
            Feed::None
        }
        None => Feed::None,
    };
    let image = (!image.is_null() && image_len > 0)
        .then(|| unsafe { std::slice::from_raw_parts(image, image_len) });
    let config = HubConfig {
        feed,
        smm1: hub::Smm1Use::Off,
        pack_dir: None,
        pack_use: hub::PackUse::Fallback,
    };
    unsafe { started(&dir, config, image, &name, token_out, token_cap) }
}

/// The server started once (the first call's configuration); its port, the token copied out.
///
/// # Safety
/// `token_out` has room for `token_cap` bytes (or is null).
unsafe fn started(
    dir: &str,
    config: HubConfig,
    image: Option<&[u8]>,
    name: &str,
    token_out: *mut c_char,
    token_cap: usize,
) -> u16 {
    let started = STARTED.get_or_init(|| start(Path::new(dir), config, image, name));
    let Some((port, token)) = started else {
        return 0;
    };
    if !token_out.is_null() && token_cap > token.len() {
        unsafe {
            std::ptr::copy_nonoverlapping(token.as_ptr(), token_out.cast::<u8>(), token.len());
            *token_out.add(token.len()) = 0;
        }
    }
    *port
}

/// What `mmk_embed_start2` is started with (C: `MmkEmbedConfig`, recomp/runtime/net/embed_server.c;
/// the contract: `recomp/docs/course-supply.md` "I4"). Null strings count as absent.
#[repr(C)]
pub struct MmkEmbedConfig {
    /// The server's folder (created).
    pub dir: *const c_char,
    /// The local account's name.
    pub name: *const c_char,
    /// `"tgrcode"`, `"ocw:<base>"` or `""` ([`mmk_server::hub::Feed`]), after `smm1=archive;` or
    /// `smm1=mix;` when the SMM1 archive is used too ([`mmk_server::hub::split_smm1`]).
    pub feed: *const c_char,
    /// The course pack's folder; null: no pack.
    pub pack_dir: *const c_char,
    /// `"fallback"` or `"never"`.
    pub pack_use: *const c_char,
    /// The game's executable as loaded (as `mmk_embed_start`'s `image`).
    pub image: *const u8,
    pub image_len: usize,
}

/// As [`mmk_embed_start`], with the 0.7.20 configuration (one server per process: a later call
/// of either returns the first's port): the hub's feed ([`Feed::parse`]; one it can't read starts
/// with none), the course pack's folder and its use.
///
/// # Safety
/// `cfg` points at a valid `MmkEmbedConfig` whose strings are NUL-terminated (or null) and whose
/// `image` points at `image_len` readable bytes (or is null); `token_out` has room for
/// `token_cap` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn mmk_embed_start2(
    cfg: *const MmkEmbedConfig,
    token_out: *mut c_char,
    token_cap: usize,
) -> u16 {
    if cfg.is_null() {
        return 0;
    }
    let c = unsafe { &*cfg };
    let s = |p: *const c_char| {
        (!p.is_null()).then(|| unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned())
    };
    let (Some(dir), Some(name)) = (s(c.dir), s(c.name)) else {
        return 0;
    };
    let whole = s(c.feed).unwrap_or_default();
    // (`smm1=archive;<feed>` / `smm1=mix;<feed>`: the SMM1 archive too, hy_feed's)
    let (smm1, feed_name) = hub::split_smm1(&whole);
    let feed = Feed::parse(feed_name).unwrap_or_else(|| {
        // (never a token in it: hy_feed gives none, so it can be logged)
        eprintln!("[embed-server] feed {feed_name:?}: not one it knows, started with no feed");
        Feed::None
    });
    let image = (!c.image.is_null() && c.image_len > 0)
        .then(|| unsafe { std::slice::from_raw_parts(c.image, c.image_len) });
    let config = HubConfig {
        feed,
        smm1,
        pack_dir: s(c.pack_dir).filter(|d| !d.is_empty()).map(PathBuf::from),
        pack_use: hub::pack_use_of(&s(c.pack_use).unwrap_or_default()),
    };
    unsafe { started(&dir, config, image, &name, token_out, token_cap) }
}

/// The course pack's status (C: `EmbedPackStatus`; `state` is `EMBED_PACK_*`, `use_` 0 fallback,
/// 1 never).
#[repr(C)]
pub struct MmkPackStatus {
    pub state: i32,
    pub have: u32,
    pub want: u32,
    pub played: u32,
    pub bytes: u64,
    pub total_est: u64,
    pub use_: i32,
    pub error: [c_char; 128],
}

/// The hub's status (C: `EmbedHubStatus`; `feed_state` is `EMBED_FEED_*`; per difficulty Easy,
/// Normal, Expert, Super Expert).
#[repr(C)]
pub struct MmkHubStatus {
    pub feed_state: i32,
    pub service: [u32; 4],
    pub pack: [u32; 4],
    /// The SMM1 archive's state (`EMBED_FEED_*`; none when it isn't used) and its held courses.
    pub smm1_state: i32,
    pub smm1: [u32; 4],
}

/// The pack's status now; false: no hub with a pack folder in this process (the hub opens it:
/// [`mmk_server::pack::start`]).
///
/// # Safety
/// `out` points at a writable `MmkPackStatus` (or is null).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn mmk_pack_status(out: *mut MmkPackStatus) -> bool {
    let Some((_, pack)) = mmk_server::pack::current() else {
        return false;
    };
    if out.is_null() {
        return true;
    }
    let s = pack.status();
    let mut error = [0 as c_char; 128];
    // (cut on a character's boundary, NUL-terminated)
    let mut n = s.error.len().min(error.len() - 1);
    while !s.error.is_char_boundary(n) {
        n -= 1;
    }
    for (d, b) in error.iter_mut().zip(&s.error.as_bytes()[..n]) {
        *d = *b as c_char;
    }
    unsafe {
        *out = MmkPackStatus {
            state: s.state as i32,
            have: s.have,
            want: s.want,
            played: s.played,
            bytes: s.bytes,
            total_est: s.total_est,
            use_: match s.pack_use {
                mmk_server::hub::PackUse::Fallback => 0,
                mmk_server::hub::PackUse::Never => 1,
            },
            error,
        };
    }
    true
}

/// The pack's size (courses; 0: none, the pack deleted as [`mmk_pack_delete`]) and use
/// (`"fallback"`, `"never"`; null: unchanged). A larger size starts the download (as
/// `POST /api/pack`). False: no pack folder, or it can't be written.
///
/// # Safety
/// `pack_use` is NUL-terminated (or null).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn mmk_pack_configure(courses: u32, pack_use: *const c_char) -> bool {
    let Some((store, pack)) = mmk_server::pack::current() else {
        return false;
    };
    let pack_use = if pack_use.is_null() {
        None
    } else {
        let s = unsafe { CStr::from_ptr(pack_use) }.to_string_lossy();
        match mmk_server::pack::use_from_name(&s) {
            Some(u) => Some(u),
            None => return false,
        }
    };
    match mmk_server::pack::resize(&store, &pack, courses, pack_use) {
        Ok(()) => true,
        Err(e) => {
            eprintln!("[course-pack] {e}");
            false
        }
    }
}

/// Start / go on with the pack's download (`start`) or pause it (the app going to the
/// background, the player's Cancel). False: no pack, or no size chosen.
#[unsafe(no_mangle)]
pub extern "C" fn mmk_pack_download(start: bool) -> bool {
    let Some((_, pack)) = mmk_server::pack::current() else {
        return false;
    };
    if start { pack.resume() } else { pack.pause() }.is_ok()
}

/// Delete the pack (courses in a run's queue stay: their copies in the hub's store).
#[unsafe(no_mangle)]
pub extern "C" fn mmk_pack_delete() -> bool {
    let Some((store, pack)) = mmk_server::pack::current() else {
        return false;
    };
    mmk_server::pack::delete_with_store(&store, &pack).is_ok()
}

/// The hub's feed state and stock (Easy, Normal, Expert, Super Expert: the service's held,
/// unplayed courses of the 100 Mario band, and the pack's not dealt yet); false: no server.
///
/// # Safety
/// `out` points at a writable `MmkHubStatus` (or is null).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn mmk_hub_status(out: *mut MmkHubStatus) -> bool {
    let (Some(store), false) = (STORE.get(), out.is_null()) else {
        return false;
    };
    let (state, service, pack) = hub::status(store);
    let smm1 = hub::smm1_stock(store);
    unsafe {
        *out = MmkHubStatus {
            feed_state: state as i32,
            service,
            pack,
            smm1_state: store.hub().smm1_state() as i32,
            smm1,
        };
    }
    true
}

fn start(dir: &Path, config: HubConfig, image: Option<&[u8]>, name: &str) -> Option<(u16, String)> {
    let store = match Store::open(dir) {
        Ok(s) => Arc::new(s),
        Err(e) => {
            eprintln!("[embed-server] {}: {e:?}", dir.display());
            return None;
        }
    };
    let token = account(&store, dir, name)?;
    let feed = config.feed.clone();
    let pack = config.pack_dir.is_some();
    hub::start_feed(store.clone(), config, image);
    let _ = STORE.set(store.clone());
    // (one local client: the limits that protect a public server don't apply)
    let opts = ServeOptions {
        threads: 4,
        limits: Limits {
            writes_per_minute: 100_000,
            accounts_per_hour: 1000,
        },
        trust_proxy: false,
    };
    match serve_background(store, "127.0.0.1:0", opts) {
        Ok(port) => {
            eprintln!(
                "[embed-server] {} on http://127.0.0.1:{port}{}{}",
                dir.display(),
                match feed {
                    Feed::TgrCode => " (courses also from tgrcode.com/mm2)",
                    Feed::Ocw { .. } => " (courses also from OpenCourse World's public list)",
                    Feed::None => "",
                },
                if pack { ", then the course pack" } else { "" }
            );
            Some((port, token))
        }
        Err(e) => {
            eprintln!("[embed-server] {e}");
            None
        }
    }
}

/// The local account: the token kept in `dir/local-account.token`, or a new account.
fn account(store: &Store, dir: &Path, name: &str) -> Option<String> {
    let file = dir.join("local-account.token");
    if let Ok(t) = std::fs::read_to_string(&file) {
        let t = t.trim().to_string();
        if store.account(&t).is_some() {
            return Some(t);
        }
    }
    match store.register(name) {
        Ok((_, token)) => {
            if let Err(e) = std::fs::write(&file, &token) {
                eprintln!("[embed-server] {}: {e}", file.display());
            }
            Some(token)
        }
        Err(e) => {
            eprintln!("[embed-server] account {name}: {e:?}");
            None
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CString;
    use std::io::{Read, Write};

    #[test]
    fn it_serves_its_own_account_on_loopback() {
        let dir = std::env::temp_dir().join(format!("mmk-embed-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let d = CString::new(dir.to_str().unwrap()).unwrap();
        let name = CString::new("Player").unwrap();
        // (Nextendo Network's feed, gone since #152: not one it knows, so no feed)
        let feed = CString::new("nextendo").unwrap();
        let never = CString::new("never").unwrap();
        let mut tok = [0 as c_char; 128];
        let mut status = MmkHubStatus {
            feed_state: -1,
            service: [9; 4],
            pack: [9; 4],
            smm1_state: -1,
            smm1: [9; 4],
        };
        assert!(!unsafe { mmk_hub_status(&mut status) }, "no server yet");
        let cfg = MmkEmbedConfig {
            dir: d.as_ptr(),
            name: name.as_ptr(),
            feed: feed.as_ptr(),
            pack_dir: std::ptr::null(),
            pack_use: never.as_ptr(),
            image: std::ptr::null(),
            image_len: 0,
        };
        let port = unsafe { mmk_embed_start2(&cfg, tok.as_mut_ptr(), tok.len()) };
        assert_ne!(port, 0);
        // one server per process: the older call gives the same one
        let again = unsafe {
            mmk_embed_start(
                d.as_ptr(),
                std::ptr::null(),
                std::ptr::null(),
                0,
                name.as_ptr(),
                std::ptr::null_mut(),
                0,
            )
        };
        assert_eq!(again, port);
        // the hub: no feed, nothing held yet
        assert!(unsafe { mmk_hub_status(&mut status) });
        assert_eq!(
            (status.feed_state, status.service, status.pack),
            (mmk_server::hub::FeedState::None as i32, [0; 4], [0; 4])
        );
        let store = STORE.get().unwrap();
        assert_eq!(
            store.hub().pack_use(),
            mmk_server::hub::PackUse::Never,
            "the config's pack use"
        );
        assert!(store.hub().pack.is_none(), "no pack folder: no pack");
        let token = unsafe { CStr::from_ptr(tok.as_ptr()) }
            .to_str()
            .unwrap()
            .to_string();
        assert!(!token.is_empty());
        // the same token next time (kept in the folder)
        assert_eq!(
            account(&Store::open(&dir).unwrap(), &dir, "Player").unwrap(),
            token
        );
        let mut c = std::net::TcpStream::connect(("127.0.0.1", port)).unwrap();
        write!(c, "GET /api/me HTTP/1.1\r\nHost: x\r\nAuthorization: Bearer {token}\r\nConnection: close\r\n\r\n").unwrap();
        let mut out = String::new();
        c.read_to_string(&mut out).unwrap();
        assert!(out.starts_with("HTTP/1.1 200"), "{out}");
        assert!(out.contains("\"Player\""), "{out}");
        let mut c = std::net::TcpStream::connect(("127.0.0.1", port)).unwrap();
        write!(c, "GET /api/hub HTTP/1.1\r\nHost: x\r\nAuthorization: Bearer {token}\r\nConnection: close\r\n\r\n").unwrap();
        let mut out = String::new();
        c.read_to_string(&mut out).unwrap();
        assert!(out.starts_with("HTTP/1.1 200"), "{out}");
        assert!(out.contains("\"feed\":\"none\""), "{out}");
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn the_pack_api_answers_for_the_hubs_pack() {
        let dir = std::env::temp_dir().join(format!("mmk-embed-pack-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let store = Arc::new(Store::open(dir.join("server")).unwrap());
        let _ = mmk_server::pack::start(
            &store,
            &dir.join("coursepack"),
            mmk_server::hub::PackUse::Fallback,
        );
        let mut st: MmkPackStatus = unsafe { std::mem::zeroed() };
        assert!(unsafe { mmk_pack_status(&mut st) });
        assert_eq!((st.state, st.want), (0, 0), "none");
        // (a size without a download: the download itself is the server crate's tests')
        mmk_server::pack::of(&store)
            .unwrap()
            .configure(1000, mmk_server::hub::PackUse::Never)
            .unwrap();
        assert!(unsafe { mmk_pack_status(&mut st) });
        assert_eq!((st.state, st.want, st.use_), (1, 1000, 1), "planned");
        assert_eq!(st.total_est, 1000 * mmk_server::pack::BYTES_PER_COURSE_EST);
        assert!(!unsafe { mmk_pack_configure(5, c"always".as_ptr()) });
        assert!(mmk_pack_download(false));
        assert!(unsafe { mmk_pack_status(&mut st) });
        assert_eq!(st.state, 1);
        assert!(mmk_pack_delete());
        assert!(unsafe { mmk_pack_status(&mut st) });
        assert_eq!(st.state, 0);
        assert!(!dir.join("coursepack").join("pack.json").exists());
        let _ = std::fs::remove_dir_all(&dir);
    }
}
