//! ASH0, the compression of Super Mario Maker (Wii U)'s course files as Nintendo's servers kept
//! them (`course_data.cdt` 0x15000 bytes in about 1-2 KB): a 12-byte header (`ASH0`, the size
//! out as a big-endian u32 whose top byte is 0, the offset of the second bit stream), then two
//! MSB-first bit streams, each opening with its Huffman tree: symbols (9-bit leaves: 0-255 a
//! literal byte, 256-511 a copy of `symbol - 253` bytes) and distances (11-bit leaves: a copy
//! starts `distance + 1` bytes back). A tree is written depth first: a 1 bit is a branch (its
//! left child, then its right), a 0 bit a leaf (its value follows). The first bit of each tree is
//! always 1.
//!
//! Written from the format as HerobrineTV's SMM1 Level Downloader (MIT,
//! `AvaloniaApp/Services/Thumbnails/StrictAsh0Decoder.cs`) and the Wii homebrew tools describe
//! it; the code is this project's own.

use crate::error::{Error, Result};

const MAGIC: &[u8; 4] = b"ASH0";
/// The largest output it decodes (the largest SMM1 file, a thumbnail, is far below).
pub const MAX_OUT: usize = 0x40_0000;

fn bad(detail: impl Into<String>) -> Error {
    Error::Format {
        what: "ASH0",
        detail: detail.into(),
    }
}

struct Bits<'a> {
    data: &'a [u8],
    bit: usize,
    end: usize,
}

impl<'a> Bits<'a> {
    fn new(data: &'a [u8], start: usize, end: usize) -> Self {
        Self {
            data,
            bit: start * 8,
            end: end * 8,
        }
    }

    fn bit(&mut self) -> Result<u32> {
        if self.bit >= self.end {
            return Err(bad("truncated"));
        }
        let b = (self.data[self.bit >> 3] >> (7 - (self.bit & 7))) & 1;
        self.bit += 1;
        Ok(b as u32)
    }

    fn bits(&mut self, n: u32) -> Result<u32> {
        let mut v = 0;
        for _ in 0..n {
            v = (v << 1) | self.bit()?;
        }
        Ok(v)
    }
}

/// A tree read from a stream: children are node indexes, or `!leaf` (negative).
struct Tree {
    nodes: Vec<(i32, i32)>,
}

impl Tree {
    fn read(bits: &mut Bits, leaf_bits: u32) -> Result<Self> {
        if bits.bit()? != 1 {
            return Err(bad("tree starts with a leaf"));
        }
        let mut t = Tree { nodes: Vec::new() };
        t.branch(bits, leaf_bits, 1)?;
        Ok(t)
    }

    fn branch(&mut self, bits: &mut Bits, leaf_bits: u32, depth: u32) -> Result<i32> {
        if depth > 64 || self.nodes.len() >= 1 << leaf_bits {
            return Err(bad("malformed tree"));
        }
        let i = self.nodes.len();
        self.nodes.push((0, 0));
        let l = self.child(bits, leaf_bits, depth)?;
        let r = self.child(bits, leaf_bits, depth)?;
        self.nodes[i] = (l, r);
        Ok(i as i32)
    }

    fn child(&mut self, bits: &mut Bits, leaf_bits: u32, depth: u32) -> Result<i32> {
        if bits.bit()? == 1 {
            self.branch(bits, leaf_bits, depth + 1)
        } else {
            Ok(!(bits.bits(leaf_bits)? as i32))
        }
    }

    fn next(&self, bits: &mut Bits) -> Result<u32> {
        let mut n = 0i32;
        while n >= 0 {
            let (l, r) = self.nodes[n as usize];
            n = if bits.bit()? == 0 { l } else { r };
        }
        Ok(!n as u32)
    }
}

/// Whether `data` starts like an ASH0 file.
pub fn is_ash0(data: &[u8]) -> bool {
    data.len() >= 12 && &data[..4] == MAGIC
}

/// Decompress one ASH0 file.
pub fn decompress(data: &[u8]) -> Result<Vec<u8>> {
    if !is_ash0(data) {
        return Err(Error::Magic { what: "ASH0" });
    }
    let be = |at: usize| u32::from_be_bytes(data[at..at + 4].try_into().unwrap()) as usize;
    let size = be(4);
    if size > MAX_OUT {
        return Err(bad(format!("{size} bytes out is too many")));
    }
    let middle = be(8);
    if middle < 12 || middle > data.len() {
        return Err(bad("bad stream offset"));
    }
    let mut symbols = Bits::new(data, 12, middle);
    let mut distances = Bits::new(data, middle, data.len());
    let sym_tree = Tree::read(&mut symbols, 9)?;
    let dist_tree = Tree::read(&mut distances, 11)?;
    let mut out = Vec::with_capacity(size);
    while out.len() < size {
        let s = sym_tree.next(&mut symbols)?;
        if s < 256 {
            out.push(s as u8);
            continue;
        }
        let count = (s - 253) as usize;
        let back = dist_tree.next(&mut distances)? as usize + 1;
        if back > out.len() {
            return Err(bad("a copy reaches before the start"));
        }
        if count > size - out.len() {
            return Err(bad("a copy runs past the end"));
        }
        for _ in 0..count {
            out.push(out[out.len() - back]);
        }
    }
    Ok(out)
}

/// Compress `data` as ASH0 with literals only (each byte a 9-bit code; tests and the local stand-in
/// of the archive's API, `tools/smm1_archive_mock.py`, write the same): any decoder reads it.
pub fn compress_literal(data: &[u8]) -> Vec<u8> {
    struct W {
        out: Vec<u8>,
        acc: u64,
        n: u32,
    }
    impl W {
        fn put(&mut self, v: u32, bits: u32) {
            for i in (0..bits).rev() {
                self.acc = (self.acc << 1) | ((v >> i) & 1) as u64;
                self.n += 1;
                if self.n == 8 {
                    self.out.push(self.acc as u8);
                    self.acc = 0;
                    self.n = 0;
                }
            }
        }
        fn align4(&mut self) {
            while self.n != 0 {
                self.put(0, 1);
            }
            while !self.out.len().is_multiple_of(4) {
                self.out.push(0);
            }
        }
        // a complete tree of `depth` levels over the leaves 0..2^depth, depth first
        fn tree(&mut self, depth: u32, leaf_bits: u32, prefix: u32) {
            if depth == 0 {
                self.put(0, 1);
                self.put(prefix, leaf_bits);
                return;
            }
            self.put(1, 1);
            self.tree(depth - 1, leaf_bits, prefix << 1);
            self.tree(depth - 1, leaf_bits, (prefix << 1) | 1);
        }
    }
    let mut s = W {
        out: Vec::new(),
        acc: 0,
        n: 0,
    };
    // (the root is a branch: the tree's first bit, then its two halves)
    s.tree(9, 9, 0);
    for &b in data {
        s.put(b as u32, 9);
    }
    s.align4();
    let mut d = W {
        out: Vec::new(),
        acc: 0,
        n: 0,
    };
    d.tree(1, 11, 0);
    d.align4();
    let mut out = Vec::with_capacity(12 + s.out.len() + d.out.len());
    out.extend_from_slice(MAGIC);
    out.extend_from_slice(&(data.len() as u32).to_be_bytes());
    out.extend_from_slice(&((12 + s.out.len()) as u32).to_be_bytes());
    out.extend_from_slice(&s.out);
    out.extend_from_slice(&d.out);
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn literal_round_trip() {
        let data: Vec<u8> = (0..5000u32).map(|i| (i * 7 % 251) as u8).collect();
        let z = compress_literal(&data);
        assert!(is_ash0(&z));
        assert_eq!(decompress(&z).unwrap(), data);
    }

    /// A hand-made stream with a copy: "ab" then a 3-byte copy 2 back = "ababa".
    #[test]
    fn copies_repeat_recent_output() {
        // symbols: a tree with leaves 'a', 'b' and 256 (a copy of 3); distances: leaves 1, 0
        let mut bits = String::new();
        let push = |s: &mut String, v: u32, n: u32| {
            for i in (0..n).rev() {
                s.push(if (v >> i) & 1 == 1 { '1' } else { '0' });
            }
        };
        // root: branch(leaf 'a', branch(leaf 'b', leaf 256))
        push(&mut bits, 1, 1);
        push(&mut bits, 0, 1);
        push(&mut bits, b'a' as u32, 9);
        push(&mut bits, 1, 1);
        push(&mut bits, 0, 1);
        push(&mut bits, b'b' as u32, 9);
        push(&mut bits, 0, 1);
        push(&mut bits, 256, 9);
        // a=0, b=10, copy=11
        push(&mut bits, 0, 1);
        push(&mut bits, 0b10, 2);
        push(&mut bits, 0b11, 2);
        let pack = |s: &str| {
            let mut v: Vec<u8> = s
                .as_bytes()
                .chunks(8)
                .map(|c| {
                    let mut b = 0u8;
                    for (i, &ch) in c.iter().enumerate() {
                        b |= ((ch == b'1') as u8) << (7 - i);
                    }
                    b
                })
                .collect();
            while !v.len().is_multiple_of(4) {
                v.push(0);
            }
            v
        };
        let sym = pack(&bits);
        let mut dbits = String::new();
        // branch(leaf 1, leaf 0): the code 0 is distance leaf 1 (2 back)
        push(&mut dbits, 1, 1);
        push(&mut dbits, 0, 1);
        push(&mut dbits, 1, 11);
        push(&mut dbits, 0, 1);
        push(&mut dbits, 0, 11);
        push(&mut dbits, 0, 1);
        let dist = pack(&dbits);
        let mut f = b"ASH0".to_vec();
        f.extend_from_slice(&5u32.to_be_bytes());
        f.extend_from_slice(&((12 + sym.len()) as u32).to_be_bytes());
        f.extend_from_slice(&sym);
        f.extend_from_slice(&dist);
        assert_eq!(decompress(&f).unwrap(), b"ababa");
    }

    #[test]
    fn refuses_bad_input() {
        assert!(decompress(b"nope").is_err());
        let mut z = compress_literal(b"hello");
        z[8..12].copy_from_slice(&9999u32.to_be_bytes());
        assert!(decompress(&z).is_err());
        let z = compress_literal(b"hello");
        assert!(decompress(&z[..z.len() - 8]).is_err());
    }
}
