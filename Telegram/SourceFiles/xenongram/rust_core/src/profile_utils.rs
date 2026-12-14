/// Pure Rust Profile Override Bloom Filter & Handle / Gift Slug / Phone / File-ID Normalizers.
/// Replaces hot lookup & parsing helpers in `xenongram_profile_store.cpp` and `xenongram_fake_store.cpp`.
use std::slice;
use std::sync::atomic::{AtomicU64, Ordering};

static PROFILE_BLOOM: AtomicU64 = AtomicU64::new(0);

#[inline(always)]
fn peer_bloom_mask(raw_id: u64) -> u64 {
    let h1 = raw_id.wrapping_mul(11400714819323198485u64) >> 58;
    let h2 = (raw_id ^ (raw_id >> 17)).wrapping_mul(14029467366897019727u64) >> 58;
    (1u64 << h1) | (1u64 << h2)
}

#[no_mangle]
pub extern "C" fn xg_profile_bloom_rebuild(peer_ids: *const u64, count: usize) {
    if peer_ids.is_null() || count == 0 {
        PROFILE_BLOOM.store(0, Ordering::Release);
        return;
    }
    let ids = unsafe { slice::from_raw_parts(peer_ids, count.min(65536)) };
    let mut bloom = 0u64;
    for &id in ids {
        bloom |= peer_bloom_mask(id);
    }
    PROFILE_BLOOM.store(bloom, Ordering::Release);
}

#[no_mangle]
pub extern "C" fn xg_profile_bloom_maybe_has(raw_peer_id: u64) -> bool {
    let bloom = PROFILE_BLOOM.load(Ordering::Acquire);
    if bloom == 0 {
        return false;
    }
    let mask = peer_bloom_mask(raw_peer_id);
    (bloom & mask) == mask
}

fn write_out(s: &str, out_buf: *mut u8, out_cap: usize) -> usize {
    if out_buf.is_null() || out_cap == 0 {
        return 0;
    }
    let bytes = s.as_bytes();
    let n = bytes.len().min(out_cap);
    unsafe {
        std::ptr::copy_nonoverlapping(bytes.as_ptr(), out_buf, n);
    }
    n
}

fn strip_prefix_ci<'a>(s: &'a str, prefixes: &[&str]) -> &'a str {
    for &p in prefixes {
        if s.len() >= p.len() && s[..p.len()].eq_ignore_ascii_case(p) {
            return &s[p.len()..];
        }
    }
    s
}

#[no_mangle]
pub extern "C" fn xg_normalize_handle(
    in_ptr: *const u8,
    in_len: usize,
    out_buf: *mut u8,
    out_cap: usize,
) -> usize {
    if in_ptr.is_null() || in_len == 0 {
        return 0;
    }
    let raw = match std::str::from_utf8(unsafe { slice::from_raw_parts(in_ptr, in_len) }) {
        Ok(s) => s.trim(),
        Err(_) => return 0,
    };
    let mut s = strip_prefix_ci(
        raw,
        &[
            "https://t.me/",
            "http://t.me/",
            "t.me/",
            "https://telegram.me/",
            "http://telegram.me/",
            "telegram.me/",
        ],
    );
    if let Some(rest) = s.strip_prefix('@') {
        s = rest;
    }
    if let Some(i) = s.find('/') {
        if i > 0 {
            s = &s[..i];
        }
    }
    if let Some(i) = s.find('?') {
        s = &s[..i];
    }
    write_out(s.trim(), out_buf, out_cap)
}

#[no_mangle]
pub extern "C" fn xg_normalize_gift_slug(
    in_ptr: *const u8,
    in_len: usize,
    out_buf: *mut u8,
    out_cap: usize,
) -> usize {
    if in_ptr.is_null() || in_len == 0 {
        return 0;
    }
    let raw = match std::str::from_utf8(unsafe { slice::from_raw_parts(in_ptr, in_len) }) {
        Ok(s) => s.trim(),
        Err(_) => return 0,
    };
    let mut s = strip_prefix_ci(
        raw,
        &[
            "https://t.me/nft/",
            "http://t.me/nft/",
            "t.me/nft/",
            "https://telegram.me/nft/",
            "t.me/gift/",
        ],
    );
    if let Some(i) = s.find('?') {
        s = &s[..i];
    }
    if let Some(i) = s.find('/') {
        s = &s[..i];
    }
    write_out(s.trim(), out_buf, out_cap)
}

#[no_mangle]
pub extern "C" fn xg_normalize_phone_digits(
    in_ptr: *const u8,
    in_len: usize,
    out_buf: *mut u8,
    out_cap: usize,
) -> usize {
    if in_ptr.is_null() || in_len == 0 || out_buf.is_null() || out_cap == 0 {
        return 0;
    }
    let bytes = unsafe { slice::from_raw_parts(in_ptr, in_len) };
    let out = unsafe { slice::from_raw_parts_mut(out_buf, out_cap) };
    let mut n = 0usize;
    for &b in bytes {
        if b.is_ascii_digit() {
            if n >= out_cap {
                break;
            }
            out[n] = b;
            n += 1;
        }
    }
    n
}

#[no_mangle]
pub extern "C" fn xg_sanitize_file_id(
    in_ptr: *const u8,
    in_len: usize,
    out_buf: *mut u8,
    out_cap: usize,
) -> usize {
    if in_ptr.is_null() || in_len == 0 || out_buf.is_null() || out_cap == 0 {
        return 0;
    }
    let raw = match std::str::from_utf8(unsafe { slice::from_raw_parts(in_ptr, in_len) }) {
        Ok(s) => s,
        Err(_) => return 0,
    };
    let mut clean = String::with_capacity(raw.len().min(out_cap));
    for ch in raw.chars() {
        if ch.is_alphanumeric() || ch == '_' || ch == '-' {
            clean.push(ch);
        } else if ch.is_whitespace() {
            clean.push('_');
        }
    }
    write_out(&clean, out_buf, out_cap)
}
