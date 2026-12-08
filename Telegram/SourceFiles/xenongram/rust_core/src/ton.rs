use std::slice;

const SHA256_K: [u32; 64] = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];

/// Pure zero-dependency FIPS 180-4 SHA-256 implementation.
pub fn sha256(data: &[u8]) -> [u8; 32] {
    let mut h: [u32; 8] = [
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
    ];

    let process_block = |h: &mut [u32; 8], block: &[u8; 64]| {
        let mut w = [0u32; 64];
        for i in 0..16 {
            w[i] = u32::from_be_bytes([
                block[i * 4],
                block[i * 4 + 1],
                block[i * 4 + 2],
                block[i * 4 + 3],
            ]);
        }
        for i in 16..64 {
            let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
            let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16]
                .wrapping_add(s0)
                .wrapping_add(w[i - 7])
                .wrapping_add(s1);
        }

        let mut a = h[0];
        let mut b = h[1];
        let mut c = h[2];
        let mut d = h[3];
        let mut e = h[4];
        let mut f = h[5];
        let mut g = h[6];
        let mut hh = h[7];

        for i in 0..64 {
            let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
            let ch = (e & f) ^ ((!e) & g);
            let t1 = hh
                .wrapping_add(s1)
                .wrapping_add(ch)
                .wrapping_add(SHA256_K[i])
                .wrapping_add(w[i]);
            let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
            let maj = (a & b) ^ (a & c) ^ (b & c);
            let t2 = s0.wrapping_add(maj);

            hh = g;
            g = f;
            f = e;
            e = d.wrapping_add(t1);
            d = c;
            c = b;
            b = a;
            a = t1.wrapping_add(t2);
        }

        h[0] = h[0].wrapping_add(a);
        h[1] = h[1].wrapping_add(b);
        h[2] = h[2].wrapping_add(c);
        h[3] = h[3].wrapping_add(d);
        h[4] = h[4].wrapping_add(e);
        h[5] = h[5].wrapping_add(f);
        h[6] = h[6].wrapping_add(g);
        h[7] = h[7].wrapping_add(hh);
    };

    let mut chunks = data.chunks_exact(64);
    for chunk in &mut chunks {
        let block: &[u8; 64] = chunk.try_into().unwrap();
        process_block(&mut h, block);
    }

    let rem = chunks.remainder();
    let bit_len = (data.len() as u64).wrapping_mul(8);
    let mut pad = [0u8; 128];
    pad[..rem.len()].copy_from_slice(rem);
    pad[rem.len()] = 0x80;

    let pad_len = if rem.len() < 56 { 64 } else { 128 };
    pad[pad_len - 8..pad_len].copy_from_slice(&bit_len.to_be_bytes());
    let b0: &[u8; 64] = pad[0..64].try_into().unwrap();
    process_block(&mut h, b0);
    if pad_len == 128 {
        let b1: &[u8; 64] = pad[64..128].try_into().unwrap();
        process_block(&mut h, b1);
    }

    let mut out = [0u8; 32];
    for i in 0..8 {
        out[i * 4..i * 4 + 4].copy_from_slice(&h[i].to_be_bytes());
    }
    out
}

fn hex_nibble(b: u8) -> Option<u8> {
    match b {
        b'0'..=b'9' => Some(b - b'0'),
        b'a'..=b'f' => Some(b - b'a' + 10),
        b'A'..=b'F' => Some(b - b'A' + 10),
        _ => None,
    }
}

fn decode_hex_bytes(hex: &[u8]) -> Option<Vec<u8>> {
    let mut out = Vec::with_capacity(hex.len() / 2);
    let mut hi: Option<u8> = None;
    for &b in hex {
        if b.is_ascii_whitespace() {
            continue;
        }
        let nib = hex_nibble(b)?;
        if let Some(h) = hi.take() {
            out.push((h << 4) | nib);
        } else {
            hi = Some(nib);
        }
    }
    if hi.is_some() {
        return None;
    }
    Some(out)
}

fn encode_hex_lower(bytes: &[u8], out: &mut [u8]) {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    for (i, &b) in bytes.iter().enumerate() {
        out[i * 2] = HEX[(b >> 4) as usize];
        out[i * 2 + 1] = HEX[(b & 0x0F) as usize];
    }
}

/// Known Marketapp rental smart contract SHA-256 code hashes (including v4 `bb10167a...`!).
const MARKETAPP_CODE_HASHES: [[u8; 32]; 4] = [
    // f7bc366e0fa8d92dce6b3b1d180531df0c06ee15a9606d51a16af4f1273b3540
    [
        0xf7, 0xbc, 0x36, 0x6e, 0x0f, 0xa8, 0xd9, 0x2d, 0xce, 0x6b, 0x3b, 0x1d, 0x18, 0x05, 0x31,
        0xdf, 0x0c, 0x06, 0xee, 0x15, 0xa9, 0x60, 0x6d, 0x51, 0xa1, 0x6a, 0xf4, 0xf1, 0x27, 0x3b,
        0x35, 0x40,
    ],
    // 702cbc3cf73ecf602818743a4bdf4dbf657e7b06fd3e0a5844f0564c8d024ecc
    [
        0x70, 0x2c, 0xbc, 0x3c, 0xf7, 0x3e, 0xcf, 0x60, 0x28, 0x18, 0x74, 0x3a, 0x4b, 0xdf, 0x4d,
        0xbf, 0x65, 0x7e, 0x7b, 0x06, 0xfd, 0x3e, 0x0a, 0x58, 0x44, 0xf0, 0x56, 0x4c, 0x8d, 0x02,
        0x4e, 0xcc,
    ],
    // 090aeb5cc76bdd66f4d7500ffe2792d3c5bebb33e844794d2880b95f13295e80
    [
        0x09, 0x0a, 0xeb, 0x5c, 0xc7, 0x6b, 0xdd, 0x66, 0xf4, 0xd7, 0x50, 0x0f, 0xfe, 0x27, 0x92,
        0xd3, 0xc5, 0xbe, 0xbb, 0x33, 0xe8, 0x44, 0x79, 0x4d, 0x28, 0x80, 0xb9, 0x5f, 0x13, 0x29,
        0x5e, 0x80,
    ],
    // bb10167a2387dde4502dfd3b26aa02de9b7e411b0d3d0e8732438a42601dd3ce (active +888 rental contract)
    [
        0xbb, 0x10, 0x16, 0x7a, 0x23, 0x87, 0xdd, 0xe4, 0x50, 0x2d, 0xfd, 0x3b, 0x26, 0xaa, 0x02,
        0xde, 0x9b, 0x7e, 0x41, 0x1b, 0x0d, 0x3d, 0x0e, 0x87, 0x32, 0x43, 0x8a, 0x42, 0x60, 0x1d,
        0xd3, 0xce,
    ],
];

/// Computes TON Fragment collection NFT index `"0x" + sha256(key)` into `out_buf` (needs >= 67 bytes).
/// Used for instant 1-call on-chain resolution of BOTH `+888` numbers and `@username` collectibles.
#[no_mangle]
pub extern "C" fn xg_ton_nft_index_hex(
    input: *const u8,
    input_len: usize,
    out_buf: *mut u8,
    out_cap: usize,
) -> bool {
    if input.is_null() || out_buf.is_null() || input_len == 0 || out_cap < 67 {
        return false;
    }
    let src = unsafe { slice::from_raw_parts(input, input_len) };
    let digest = sha256(src);
    let dst = unsafe { slice::from_raw_parts_mut(out_buf, out_cap) };
    dst[0] = b'0';
    dst[1] = b'x';
    encode_hex_lower(&digest, &mut dst[2..66]);
    dst[66] = 0;
    true
}

/// Checks if a TON contract `code` BOC hex matches any known Marketapp rental contract SHA-256.
#[no_mangle]
pub extern "C" fn xg_ton_is_marketapp_code_hex(code_hex: *const u8, code_hex_len: usize) -> bool {
    if code_hex.is_null() || code_hex_len < 16 {
        return false;
    }
    let hex_slice = unsafe { slice::from_raw_parts(code_hex, code_hex_len) };
    let Some(raw) = decode_hex_bytes(hex_slice) else {
        return false;
    };
    let digest = sha256(&raw);
    MARKETAPP_CODE_HASHES.iter().any(|h| h == &digest)
}

fn read_be_uint(blob: &[u8], cursor: &mut usize, width: usize) -> Option<u64> {
    if width == 0 || width > 8 || *cursor + width > blob.len() {
        return None;
    }
    let mut val = 0u64;
    for _ in 0..width {
        val = (val << 8) | (blob[*cursor] as u64);
        *cursor += 1;
    }
    Some(val)
}

#[derive(Clone, Copy)]
struct BitSlice<'a> {
    bytes: &'a [u8],
    bit_len: usize,
}

impl<'a> BitSlice<'a> {
    #[inline(always)]
    fn get_bit(&self, idx: usize) -> u8 {
        (self.bytes[idx >> 3] >> (7 - (idx & 7))) & 1
    }

    fn read_u64(&self, start: usize, len: usize) -> Option<u64> {
        if len == 0 || len > 64 || start + len > self.bit_len {
            return None;
        }
        let mut val = 0u64;
        for i in 0..len {
            val = (val << 1) | (self.get_bit(start + i) as u64);
        }
        Some(val)
    }

    fn read_bytes32(&self, start: usize) -> Option<[u8; 32]> {
        if start + 256 > self.bit_len {
            return None;
        }
        let mut out = [0u8; 32];
        for i in 0..32 {
            let mut b = 0u8;
            let base = start + i * 8;
            for bit in 0..8 {
                b = (b << 1) | self.get_bit(base + bit);
            }
            out[i] = b;
        }
        Some(out)
    }
}

fn parse_raw_ton_addr(addr: &[u8]) -> Option<(i32, [u8; 32])> {
    let s = std::str::from_utf8(addr).ok()?.trim();
    let (wc_str, hex_str) = s.split_once(':')?;
    if hex_str.len() != 64 {
        return None;
    }
    let wc: i32 = wc_str.parse().ok()?;
    let decoded = decode_hex_bytes(hex_str.as_bytes())?;
    if decoded.len() != 32 {
        return None;
    }
    let mut hash = [0u8; 32];
    hash.copy_from_slice(&decoded);
    Some((wc, hash))
}

/// Zero-copy pure-Rust TON BOC parser for Marketapp rental smart contracts.
/// Extracts exact `(start_unix, end_unix)` verified against the expected `nft_addr` (`0:<64hex>`).
#[no_mangle]
pub extern "C" fn xg_ton_parse_marketapp_rent_boc(
    data_hex: *const u8,
    data_hex_len: usize,
    nft_addr: *const u8,
    nft_addr_len: usize,
    out_start_unix: *mut i64,
    out_end_unix: *mut i64,
) -> bool {
    if data_hex.is_null()
        || nft_addr.is_null()
        || out_start_unix.is_null()
        || out_end_unix.is_null()
        || data_hex_len < 16
        || nft_addr_len < 66
    {
        return false;
    }
    let hex_slice = unsafe { slice::from_raw_parts(data_hex, data_hex_len) };
    let addr_slice = unsafe { slice::from_raw_parts(nft_addr, nft_addr_len) };

    let Some((expect_wc, expect_hash)) = parse_raw_ton_addr(addr_slice) else {
        return false;
    };
    let Some(blob) = decode_hex_bytes(hex_slice) else {
        return false;
    };
    if blob.len() < 8 || &blob[0..4] != &[0xb5, 0xee, 0x9c, 0x72] {
        return false;
    }

    let flags = blob[4];
    let has_idx = (flags & 0x80) != 0;
    let has_crc32c = (flags & 0x40) != 0;
    let width = (flags & 0x07) as usize;
    let offset_width = blob[5] as usize;
    if !(1..=4).contains(&width) || !(1..=8).contains(&offset_width) {
        return false;
    }

    let mut cursor = 6usize;
    let Some(count) = read_be_uint(&blob, &mut cursor, width).map(|v| v as usize) else {
        return false;
    };
    let Some(roots) = read_be_uint(&blob, &mut cursor, width) else {
        return false;
    };
    let Some(absent) = read_be_uint(&blob, &mut cursor, width) else {
        return false;
    };
    let Some(payload_size) = read_be_uint(&blob, &mut cursor, offset_width).map(|v| v as usize) else {
        return false;
    };
    let Some(root) = read_be_uint(&blob, &mut cursor, width).map(|v| v as usize) else {
        return false;
    };
    if count < 3 || count > 64 || roots != 1 || absent != 0 || root >= count {
        return false;
    }
    if has_idx {
        let idx_bytes = match count.checked_mul(offset_width) {
            Some(v) => v,
            None => return false,
        };
        if cursor + idx_bytes > blob.len() {
            return false;
        }
        cursor += idx_bytes;
    }
    let crc_bytes = if has_crc32c { 4 } else { 0 };
    if cursor + payload_size + crc_bytes != blob.len() {
        return false;
    }
    let payload_end = cursor + payload_size;

    struct Cell<'a> {
        bits: BitSlice<'a>,
        refs: [usize; 4],
        refs_len: usize,
    }
    let mut cells: Vec<Cell<'_>> = Vec::with_capacity(count);

    for index in 0..count {
        if cursor + 2 > payload_end {
            return false;
        }
        let d1 = blob[cursor];
        let d2 = blob[cursor + 1];
        cursor += 2;
        let refs_count = (d1 & 0x07) as usize;
        let has_hashes = (d1 & 0x10) != 0;
        if refs_count > 4 {
            return false;
        }
        if has_hashes {
            let level_mask = (d1 >> 5) & 0x07;
            let hashes_count = 1usize + (level_mask.count_ones() as usize);
            let skip = hashes_count * 34;
            if cursor + skip > payload_end {
                return false;
            }
            cursor += skip;
        }
        let data_bytes = ((d2 as usize) + 1) / 2;
        if cursor + data_bytes > payload_end {
            return false;
        }
        let slice_bytes = &blob[cursor..cursor + data_bytes];
        cursor += data_bytes;

        let mut bit_len = data_bytes * 8;
        if (d2 & 1) != 0 {
            if data_bytes == 0 {
                return false;
            }
            // Strip trailing completion tag `1` + trailing zeroes (safe even with trailing 0x00).
            let mut last = data_bytes;
            while last > 0 && slice_bytes[last - 1] == 0 {
                last -= 1;
                bit_len -= 8;
            }
            if last == 0 {
                return false;
            }
            let tz = slice_bytes[last - 1].trailing_zeros() as usize;
            bit_len -= tz + 1;
        }

        let mut refs = [0usize; 4];
        for r in 0..refs_count {
            let Some(rf) = read_be_uint(&blob, &mut cursor, width).map(|v| v as usize) else {
                return false;
            };
            if rf <= index || rf >= count {
                return false;
            }
            refs[r] = rf;
        }
        cells.push(Cell {
            bits: BitSlice {
                bytes: slice_bytes,
                bit_len,
            },
            refs,
            refs_len: refs_count,
        });
    }

    if cursor != payload_end || cells[root].refs_len < 2 {
        return false;
    }

    let identity = cells[cells[root].refs[0]].bits;
    let rental = cells[cells[root].refs[1]].bits;
    if identity.bit_len < 534 || rental.bit_len < 99 {
        return false;
    }
    // Both owner_address (0..267) and nft_address (267..534) start with MsgAddressInt tag `100`.
    if identity.read_u64(0, 3) != Some(0b100) || identity.read_u64(267, 3) != Some(0b100) {
        return false;
    }
    let Some(wc_u8) = identity.read_u64(270, 8) else {
        return false;
    };
    let wc = (wc_u8 as i8) as i32;
    let Some(parsed_hash) = identity.read_bytes32(278) else {
        return false;
    };
    if wc != expect_wc || parsed_hash != expect_hash {
        return false;
    }

    let Some(state_flag) = rental.read_u64(0, 3) else {
        return false;
    };
    let Some(duration_u) = rental.read_u64(3, 32) else {
        return false;
    };
    let Some(end_u) = rental.read_u64(35, 64) else {
        return false;
    };
    if state_flag != 1 {
        return false;
    }
    let duration = duration_u as i64;
    let end_unix = end_u as i64;
    let start_unix = end_unix.saturating_sub(duration);
    // Support short rentals (>= 1 hour) up to 10 years, valid Unix epoch [2020..2100].
    if duration < 3600
        || duration > 315_360_000
        || start_unix < 1_577_836_800
        || start_unix >= end_unix
        || end_unix > 4_102_444_800
    {
        return false;
    }

    unsafe {
        *out_start_unix = start_unix;
        *out_end_unix = end_unix;
    }
    true
}
