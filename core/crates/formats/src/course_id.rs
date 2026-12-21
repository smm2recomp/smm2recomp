//! Course codes as shown to players. See `smmfmt/course_id.py` and docs/formats/.

use crate::error::{Error, Result};

const ALPHABET: &[u8; 30] = b"0123456789BCDFGHJKLMNPQRSTVWXY";
const XOR_KEY: u64 = 0x1680_E07C;

/// SMM2 9-character code → (data_id, is_maker_id).
pub fn smm2_code_to_data_id(code: &str) -> Result<(u32, bool)> {
    let s: Vec<u8> = code
        .trim()
        .bytes()
        .filter(|&b| b != b'-')
        .map(|b| b.to_ascii_uppercase())
        .collect();
    let bad = || Error::InvalidCode(code.to_string());
    if s.len() != 9 {
        return Err(bad());
    }
    let mut n: u64 = 0;
    for &c in s.iter().rev() {
        let d = ALPHABET.iter().position(|&a| a == c).ok_or_else(bad)? as u64;
        n = n * 30 + d;
    }
    let low = n & 0xFFF;
    let always_one = (n >> 12) & 1;
    let is_maker = (n >> 13) & 1 == 1;
    let mid = (n >> 14) & 0xFFFFF;
    let check = (n >> 34) & 0x3F;
    let always_eight = (n >> 40) & 0xF;
    let data_id = ((low << 20) | mid) ^ XOR_KEY;
    if always_one != 1 || always_eight != 8 || check != (data_id.wrapping_sub(31)) % 64 {
        return Err(bad());
    }
    Ok((data_id as u32, is_maker))
}

pub fn smm2_data_id_to_code(data_id: u32, is_maker: bool) -> String {
    let id = data_id as u64;
    let x = id ^ XOR_KEY;
    // (data_id - 31) % 64 with Python semantics (non-negative result)
    let check = (id as i64 - 31).rem_euclid(64) as u64;
    let mut n = (8u64 << 40)
        | (check << 34)
        | ((x & 0xFFFFF) << 14)
        | ((is_maker as u64) << 13)
        | (1 << 12)
        | (x >> 20);
    let mut chars = Vec::with_capacity(9);
    for _ in 0..9 {
        chars.push(ALPHABET[(n % 30) as usize] as char);
        n /= 30;
    }
    let s: String = chars.into_iter().collect();
    format!("{}-{}-{}", &s[0..3], &s[3..6], &s[6..9])
}

/// SMM1 code `CCCC-0000-HHHH-HHHH` → data id (last 8 hex digits). The checksum is not verified.
pub fn smm1_code_to_data_id(code: &str) -> Result<u32> {
    let parts: Vec<&str> = code.trim().split('-').collect();
    let ok = parts.len() == 4
        && parts
            .iter()
            .all(|p| p.len() == 4 && p.chars().all(|c| c.is_ascii_hexdigit()));
    if !ok {
        return Err(Error::InvalidCode(code.to_string()));
    }
    u32::from_str_radix(&format!("{}{}", parts[2], parts[3]), 16)
        .map_err(|_| Error::InvalidCode(code.to_string()))
}

/// SMM1 data id → its code `CCCC-0000-HHHH-HHHH`: the checksum is bytes 3 and 2 of
/// HMAC-MD5(key = MD5("9f2b4678"), the id as a little-endian u64) (as HerobrineTV's SMM1 Level
/// Downloader computes it, `AvaloniaApp/Models/LevelCode.cs`, MIT; checked on the game's own
/// example `77A9-0000-003D-1D4F`).
pub fn smm1_data_id_to_code(data_id: u32) -> String {
    let key = md5(b"9f2b4678");
    let mut k = [0u8; 64];
    k[..16].copy_from_slice(&key);
    let pad = |b: u8| k.map(|x| x ^ b);
    let mut inner = pad(0x36).to_vec();
    inner.extend_from_slice(&(data_id as u64).to_le_bytes());
    let mut outer = pad(0x5C).to_vec();
    outer.extend_from_slice(&md5(&inner));
    let h = md5(&outer);
    format!(
        "{:02X}{:02X}-0000-{:04X}-{:04X}",
        h[3],
        h[2],
        data_id >> 16,
        data_id & 0xFFFF
    )
}

/// MD5 (RFC 1321), for the SMM1 code's checksum only.
fn md5(msg: &[u8]) -> [u8; 16] {
    const S: [u32; 64] = [
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9,
        14, 20, 5, 9, 14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15,
        21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
    ];
    let k: Vec<u32> = (0..64)
        .map(|i| ((i as f64 + 1.0).sin().abs() * 4294967296.0) as u32)
        .collect();
    let mut st: [u32; 4] = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476];
    let mut m = msg.to_vec();
    m.push(0x80);
    while m.len() % 64 != 56 {
        m.push(0);
    }
    m.extend_from_slice(&((msg.len() as u64).wrapping_mul(8)).to_le_bytes());
    for chunk in m.chunks(64) {
        let w: Vec<u32> = chunk
            .chunks(4)
            .map(|b| u32::from_le_bytes(b.try_into().unwrap()))
            .collect();
        let [mut a, mut b, mut c, mut d] = st;
        for i in 0..64 {
            let (f, g) = match i / 16 {
                0 => ((b & c) | (!b & d), i),
                1 => ((d & b) | (!d & c), (5 * i + 1) % 16),
                2 => (b ^ c ^ d, (3 * i + 5) % 16),
                _ => (c ^ (b | !d), (7 * i) % 16),
            };
            let t = d;
            d = c;
            c = b;
            b = b.wrapping_add(
                a.wrapping_add(f)
                    .wrapping_add(k[i])
                    .wrapping_add(w[g])
                    .rotate_left(S[i]),
            );
            a = t;
        }
        st = [
            st[0].wrapping_add(a),
            st[1].wrapping_add(b),
            st[2].wrapping_add(c),
            st[3].wrapping_add(d),
        ];
    }
    let mut out = [0u8; 16];
    for (i, v) in st.iter().enumerate() {
        out[i * 4..i * 4 + 4].copy_from_slice(&v.to_le_bytes());
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn known_code() {
        assert_eq!(
            smm2_code_to_data_id("2J5-3K2-Y9G").unwrap(),
            (6635842, false)
        );
        assert_eq!(smm2_data_id_to_code(6635842, false), "2J5-3K2-Y9G");
    }

    #[test]
    fn round_trip_range() {
        for id in (3_000_000..3_000_500).chain([31, 63, 64, 0xFFFFF, 50_000_000]) {
            for maker in [false, true] {
                assert_eq!(
                    smm2_code_to_data_id(&smm2_data_id_to_code(id, maker)).unwrap(),
                    (id, maker)
                );
            }
        }
    }

    #[test]
    fn smm1_codes() {
        let hex = |b: [u8; 16]| b.iter().map(|x| format!("{x:02x}")).collect::<String>();
        assert_eq!(hex(md5(b"")), "d41d8cd98f00b204e9800998ecf8427e");
        assert_eq!(hex(md5(b"abc")), "900150983cd24fb0d6963f7d28e17f72");
        // (the format's documented example)
        assert_eq!(smm1_data_id_to_code(0x003D_1D4F), "77A9-0000-003D-1D4F");
        let c = smm1_data_id_to_code(1_008_512);
        assert_eq!(smm1_code_to_data_id(&c).unwrap(), 1_008_512);
    }

    #[test]
    fn rejects() {
        assert!(smm2_code_to_data_id("2J5-3K2-Y9H").is_err());
        assert!(smm2_code_to_data_id("AAA-AAA-AAA").is_err());
        assert_eq!(
            smm1_code_to_data_id("1A2B-0000-0012-3456").unwrap(),
            0x0012_3456
        );
        assert!(smm1_code_to_data_id("not-a-code").is_err());
    }
}
