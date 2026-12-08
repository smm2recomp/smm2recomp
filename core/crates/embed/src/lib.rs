//! The course server inside an app: the recomp starts it in its own process (a static library, C
//! interface in recomp/runtime/net/embed_server.h) so a device needs no server of its own. It
//! serves on 127.0.0.1 only, from a folder in the app's data, with one local account; with an
//! upstream source (`tgrcode`) the Endless Challenge and 100 Mario courses come from there
//! ([`mmk_server::upstream`]).

use std::ffi::{CStr, c_char};
use std::path::Path;
use std::sync::{Arc, OnceLock};

use mmk_server::upstream::{self, Keys, TgrCode};
use mmk_server::{ServeOptions, Store, limits::Limits, serve_background};

static STARTED: OnceLock<Option<(u16, String)>> = OnceLock::new();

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
    let upstream = s(upstream);
    let image = (!image.is_null() && image_len > 0)
        .then(|| unsafe { std::slice::from_raw_parts(image, image_len) });
    let started = STARTED.get_or_init(|| start(Path::new(&dir), upstream.as_deref(), image, &name));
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
    /// `"tgrcode"`, `"ocw:<base>"`, `"nextendo"` or `""` ([`mmk_server::hub::Feed`]).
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
/// of either returns the first's port). WP0 skeleton: the `tgrcode` feed and no feed start as
/// before; the OCW and Nextendo feeds and the pack are WP2-4's (they start with no feed for now).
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
    let feed = if c.feed.is_null() {
        String::new()
    } else {
        unsafe { CStr::from_ptr(c.feed) }
            .to_string_lossy()
            .into_owned()
    };
    let upstream: *const c_char = match mmk_server::hub::Feed::parse(&feed) {
        Some(mmk_server::hub::Feed::TgrCode) => c"tgrcode".as_ptr(),
        Some(mmk_server::hub::Feed::None) => std::ptr::null(),
        _ => {
            eprintln!("[embed-server] feed {feed:?}: not done yet, started with no feed"); // (TODO WP2, WP4)
            std::ptr::null()
        }
    };
    unsafe {
        mmk_embed_start(
            c.dir,
            upstream,
            c.image,
            c.image_len,
            c.name,
            token_out,
            token_cap,
        )
    }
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
}

/// The pack's status now; false: no hub, or no pack yet. WP0 skeleton: false (TODO WP3).
///
/// # Safety
/// `out` points at a writable `MmkPackStatus` (or is null).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn mmk_pack_status(_out: *mut MmkPackStatus) -> bool {
    false
}

/// The pack's size (courses; 0: none) and use (`"fallback"`, `"never"`). WP0 skeleton: false
/// (TODO WP3).
///
/// # Safety
/// `pack_use` is NUL-terminated (or null).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn mmk_pack_configure(_courses: u32, _pack_use: *const c_char) -> bool {
    false
}

/// Start / go on with the pack's download (`start`) or pause it. WP0 skeleton: false (TODO WP3).
#[unsafe(no_mangle)]
pub extern "C" fn mmk_pack_download(_start: bool) -> bool {
    false
}

/// Delete the pack (courses in a run's queue stay). WP0 skeleton: false (TODO WP3).
#[unsafe(no_mangle)]
pub extern "C" fn mmk_pack_delete() -> bool {
    false
}

/// The hub's feed state and stock. WP0 skeleton: false (TODO WP2).
///
/// # Safety
/// `out` points at a writable `MmkHubStatus` (or is null).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn mmk_hub_status(_out: *mut MmkHubStatus) -> bool {
    false
}

fn start(
    dir: &Path,
    upstream: Option<&str>,
    image: Option<&[u8]>,
    name: &str,
) -> Option<(u16, String)> {
    let store = match Store::open(dir) {
        Ok(s) => Arc::new(s),
        Err(e) => {
            eprintln!("[embed-server] {}: {e:?}", dir.display());
            return None;
        }
    };
    let token = account(&store, dir, name)?;
    match upstream {
        Some("tgrcode") => match image {
            Some(img) => upstream::start(
                store.clone(),
                Box::new(TgrCode::new()),
                Keys::Find(vec![img.to_vec()]),
                Default::default(),
            ),
            None => eprintln!("[embed-server] no game image: no course key table, no upstream"),
        },
        Some(other) => eprintln!("[embed-server] unknown upstream {other}"),
        None => {}
    }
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
                "[embed-server] {} on http://127.0.0.1:{port}{}",
                dir.display(),
                if upstream.is_some() {
                    " (courses also from tgrcode.com/mm2)"
                } else {
                    ""
                }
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
        let mut tok = [0 as c_char; 128];
        let port = unsafe {
            mmk_embed_start(
                d.as_ptr(),
                std::ptr::null(),
                std::ptr::null(),
                0,
                name.as_ptr(),
                tok.as_mut_ptr(),
                tok.len(),
            )
        };
        assert_ne!(port, 0);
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
    }
}
