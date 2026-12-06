use std::cell::RefCell;
use std::fs;
use std::ptr;
use std::slice;
use std::sync::atomic::{AtomicU64, Ordering};

#[repr(C)]
pub struct XgByteBuffer {
    pub ptr: *mut u8,
    pub len: usize,
    pub cap: usize,
}

impl XgByteBuffer {
    fn empty() -> Self {
        Self {
            ptr: ptr::null_mut(),
            len: 0,
            cap: 0,
        }
    }

    fn from_vec(mut v: Vec<u8>) -> Self {
        let len = v.len();
        let cap = v.capacity();
        let ptr = v.as_mut_ptr();
        std::mem::forget(v);
        Self { ptr, len, cap }
    }
}

#[no_mangle]
pub extern "C" fn xg_buffer_free(buf: XgByteBuffer) {
    if !buf.ptr.is_null() && buf.cap > 0 {
        unsafe {
            drop(Vec::from_raw_parts(buf.ptr, buf.len, buf.cap));
        }
    }
}

// Format: magic "XGR1" (4 bytes) + u32 LE raw_len, followed by packets:
//   tag byte `b`:
//     0x00..=0x7F -> literal run of (b + 1) RGBA pixels (1..=128 pixels)
//     0x80..=0xFF -> RLE repeat run of ((b & 0x7F) + 2) copies of next 4-byte pixel
#[no_mangle]
pub extern "C" fn xg_blob_compress_rgba(rgba: *const u8, len: usize) -> XgByteBuffer {
    if rgba.is_null() || len == 0 || (len % 4) != 0 {
        return XgByteBuffer::empty();
    }
    let src = unsafe { slice::from_raw_parts(rgba, len) };
    let px_count = len / 4;
    let mut out = Vec::with_capacity(8 + len / 4);
    out.extend_from_slice(b"XGR1");
    out.extend_from_slice(&(len as u32).to_le_bytes());

    let mut i = 0usize;
    while i < px_count {
        let cur = &src[i * 4..i * 4 + 4];
        let mut run = 1usize;
        while i + run < px_count && run < 129 {
            let next = &src[(i + run) * 4..(i + run) * 4 + 4];
            if next != cur {
                break;
            }
            run += 1;
        }
        if run >= 2 {
            out.push(0x80 | ((run - 2) as u8));
            out.extend_from_slice(cur);
            i += run;
            continue;
        }

        let lit_start = i;
        i += 1;
        while i < px_count && (i - lit_start) < 128 {
            if i + 1 < px_count {
                let p0 = &src[i * 4..i * 4 + 4];
                let p1 = &src[(i + 1) * 4..(i + 1) * 4 + 4];
                if p0 == p1 {
                    break;
                }
            }
            i += 1;
        }
        let lit_len = i - lit_start;
        out.push((lit_len - 1) as u8);
        out.extend_from_slice(&src[lit_start * 4..i * 4]);
    }

    XgByteBuffer::from_vec(out)
}

#[no_mangle]
pub extern "C" fn xg_blob_decompress_rgba(
    compressed: *const u8,
    len: usize,
    expected_len: usize,
) -> XgByteBuffer {
    if compressed.is_null() || len < 8 {
        return XgByteBuffer::empty();
    }
    let src = unsafe { slice::from_raw_parts(compressed, len) };
    if &src[0..4] != b"XGR1" {
        return XgByteBuffer::empty();
    }
    let raw_len = u32::from_le_bytes([src[4], src[5], src[6], src[7]]) as usize;
    if raw_len == 0 || (raw_len % 4) != 0 || (expected_len != 0 && raw_len != expected_len) {
        return XgByteBuffer::empty();
    }

    let mut out = Vec::with_capacity(raw_len);
    let mut pos = 8usize;
    while pos < src.len() && out.len() < raw_len {
        let tag = src[pos];
        pos += 1;
        if (tag & 0x80) != 0 {
            let count = ((tag & 0x7F) as usize) + 2;
            if pos + 4 > src.len() {
                return XgByteBuffer::empty();
            }
            let px = [src[pos], src[pos + 1], src[pos + 2], src[pos + 3]];
            pos += 4;
            if out.len() + count * 4 > raw_len {
                return XgByteBuffer::empty();
            }
            for _ in 0..count {
                out.extend_from_slice(&px);
            }
        } else {
            let count = (tag as usize) + 1;
            let bytes = count * 4;
            if pos + bytes > src.len() || out.len() + bytes > raw_len {
                return XgByteBuffer::empty();
            }
            out.extend_from_slice(&src[pos..pos + bytes]);
            pos += bytes;
        }
    }

    if out.len() != raw_len {
        return XgByteBuffer::empty();
    }
    XgByteBuffer::from_vec(out)
}

thread_local! {
    static BLUR_SCRATCH: RefCell<Vec<u8>> = const { RefCell::new(Vec::new()) };
}

fn box_blur_h_row(src_row: &[u8], dst_row: &mut [u8], w: usize, radius: i32) {
    if w == 0 {
        return;
    }
    let diameter = 2 * radius + 1;
    let max_x = (w as i32) - 1;
    let mut sum_b = 0i32;
    let mut sum_g = 0i32;
    let mut sum_r = 0i32;
    let mut sum_a = 0i32;

    for k in -radius..=radius {
        let ck = k.clamp(0, max_x) as usize;
        let off = ck * 4;
        sum_b += src_row[off] as i32;
        sum_g += src_row[off + 1] as i32;
        sum_r += src_row[off + 2] as i32;
        sum_a += src_row[off + 3] as i32;
    }

    for x in 0..w {
        let dst_off = x * 4;
        dst_row[dst_off] = (sum_b / diameter).clamp(0, 255) as u8;
        dst_row[dst_off + 1] = (sum_g / diameter).clamp(0, 255) as u8;
        dst_row[dst_off + 2] = (sum_r / diameter).clamp(0, 255) as u8;
        dst_row[dst_off + 3] = (sum_a / diameter).clamp(0, 255) as u8;

        let out_idx = ((x as i32) - radius).clamp(0, max_x) as usize;
        let in_idx = ((x as i32) + radius + 1).clamp(0, max_x) as usize;
        let out_off = out_idx * 4;
        sum_b -= src_row[out_off] as i32;
        sum_g -= src_row[out_off + 1] as i32;
        sum_r -= src_row[out_off + 2] as i32;
        sum_a -= src_row[out_off + 3] as i32;

        let in_off = in_idx * 4;
        sum_b += src_row[in_off] as i32;
        sum_g += src_row[in_off + 1] as i32;
        sum_r += src_row[in_off + 2] as i32;
        sum_a += src_row[in_off + 3] as i32;
    }
}

fn box_blur_v_col(
    src: &[u8],
    dst: &mut [u8],
    w: usize,
    h: usize,
    src_stride: usize,
    dst_stride: usize,
    x: usize,
    radius: i32,
) {
    if h == 0 {
        return;
    }
    let diameter = 2 * radius + 1;
    let max_y = (h as i32) - 1;
    let mut sum_b = 0i32;
    let mut sum_g = 0i32;
    let mut sum_r = 0i32;
    let mut sum_a = 0i32;

    for k in -radius..=radius {
        let ck = k.clamp(0, max_y) as usize;
        let off = ck * src_stride + x * 4;
        sum_b += src[off] as i32;
        sum_g += src[off + 1] as i32;
        sum_r += src[off + 2] as i32;
        sum_a += src[off + 3] as i32;
    }

    let _ = w;
    for y in 0..h {
        let dst_off = y * dst_stride + x * 4;
        dst[dst_off] = (sum_b / diameter).clamp(0, 255) as u8;
        dst[dst_off + 1] = (sum_g / diameter).clamp(0, 255) as u8;
        dst[dst_off + 2] = (sum_r / diameter).clamp(0, 255) as u8;
        dst[dst_off + 3] = (sum_a / diameter).clamp(0, 255) as u8;

        let out_idx = ((y as i32) - radius).clamp(0, max_y) as usize;
        let in_idx = ((y as i32) + radius + 1).clamp(0, max_y) as usize;
        let out_off = out_idx * src_stride + x * 4;
        sum_b -= src[out_off] as i32;
        sum_g -= src[out_off + 1] as i32;
        sum_r -= src[out_off + 2] as i32;
        sum_a -= src[out_off + 3] as i32;

        let in_off = in_idx * src_stride + x * 4;
        sum_b += src[in_off] as i32;
        sum_g += src[in_off + 1] as i32;
        sum_r += src[in_off + 2] as i32;
        sum_a += src[in_off + 3] as i32;
    }
}

#[no_mangle]
pub extern "C" fn xg_box_blur_rgba(
    rgba: *mut u8,
    width: i32,
    height: i32,
    stride_bytes: i32,
    radius: i32,
    passes: i32,
) -> bool {
    if rgba.is_null() || width <= 0 || height <= 0 || radius <= 0 || passes <= 0 {
        return false;
    }
    let w = width as usize;
    let h = height as usize;
    let stride = stride_bytes as usize;
    let row_bytes = w * 4;
    if stride < row_bytes {
        return false;
    }
    let total_bytes = stride.saturating_mul(h);
    let img = unsafe { slice::from_raw_parts_mut(rgba, total_bytes) };
    let r = radius.clamp(1, 16);
    let compact_stride = row_bytes;
    let scratch_len = compact_stride.saturating_mul(h);

    BLUR_SCRATCH.with(|cell| {
        let mut tmp = cell.borrow_mut();
        if tmp.len() < scratch_len {
            tmp.resize(scratch_len, 0);
        }
        let tmp_slice = &mut tmp[..scratch_len];
        for _ in 0..passes {
            for y in 0..h {
                let s_off = y * stride;
                let d_off = y * compact_stride;
                box_blur_h_row(
                    &img[s_off..s_off + row_bytes],
                    &mut tmp_slice[d_off..d_off + row_bytes],
                    w,
                    r,
                );
            }
            for x in 0..w {
                box_blur_v_col(tmp_slice, img, w, h, compact_stride, stride, x, r);
            }
        }
    });
    true
}

#[no_mangle]
pub extern "C" fn xg_measure_luminance_rgba(
    rgba: *const u8,
    width: i32,
    height: i32,
    stride_bytes: i32,
) -> f64 {
    if rgba.is_null() || width <= 0 || height <= 0 || stride_bytes < width * 4 {
        return 0.0;
    }
    let w = width as usize;
    let h = height as usize;
    let stride = stride_bytes as usize;
    let data = unsafe { slice::from_raw_parts(rgba, stride * h) };
    let step_x = (w / 48).max(1);
    let step_y = (h / 48).max(1);

    let mut total_lum = 0.0f64;
    let mut total_weight = 0.0f64;
    let mut y = 0usize;
    while y < h {
        let row = &data[y * stride..y * stride + w * 4];
        let mut x = 0usize;
        while x < w {
            let off = x * 4;
            // Format_ARGB32 / Premultiplied in little-endian is B, G, R, A.
            let b = row[off] as f64;
            let g = row[off + 1] as f64;
            let r = row[off + 2] as f64;
            let a_byte = row[off + 3] as f64;
            let a = a_byte / 255.0;
            if a > 0.05 {
                let lum_norm = (0.2126 * r + 0.7152 * g + 0.0722 * b) / 255.0;
                // Format_ARGB32_Premultiplied already scales RGB by alpha; clamp if unpremultiplied.
                let weighted_lum = if r.max(g).max(b) > a_byte + 1.0 {
                    lum_norm.clamp(0.0, 1.0) * a
                } else {
                    lum_norm.clamp(0.0, a)
                };
                total_lum += weighted_lum;
                total_weight += a;
            }
            x += step_x;
        }
        y += step_y;
    }
    if total_weight > 0.01 {
        (total_lum / total_weight).clamp(0.0, 1.0)
    } else {
        0.0
    }
}

#[no_mangle]
pub extern "C" fn xg_is_banned_nick_rgb(r: u8, g: u8, b: u8) -> bool {
    const TG_PRESETS: &[(u8, u8, u8)] = &[
        (0x2A, 0xAB, 0xEE),
        (0x22, 0x9E, 0xD9),
        (0x64, 0xB5, 0xF6),
        (0xE1, 0x70, 0x76),
        (0xFA, 0xA7, 0x74),
        (0xA6, 0x95, 0xE7),
        (0x7B, 0xC8, 0x62),
        (0x6E, 0xC9, 0xCB),
        (0x65, 0xAA, 0xDD),
        (0xEE, 0x7A, 0xAE),
    ];
    for &(pr, pg, pb) in TG_PRESETS {
        let dr = (r as i32) - (pr as i32);
        let dg = (g as i32) - (pg as i32);
        let db = (b as i32) - (pb as i32);
        if dr * dr + dg * dg + db * db <= 28 * 28 {
            return true;
        }
    }
    false
}

#[no_mangle]
pub extern "C" fn xg_fnv1a64_step(seed: u32, data: *const u8, len: usize) -> u32 {
    if data.is_null() || len == 0 {
        return seed;
    }
    let slice = unsafe { slice::from_raw_parts(data, len) };
    let mut h = if seed == 0 { 0x811c9dc5u32 } else { seed };
    for &b in slice {
        h ^= b as u32;
        h = h.wrapping_mul(0x01000193u32);
    }
    h
}

#[no_mangle]
pub extern "C" fn xg_process_rss_kb() -> u64 {
    let Ok(statm) = fs::read_to_string("/proc/self/statm") else {
        return 0;
    };
    let mut parts = statm.split_whitespace();
    let _total = parts.next();
    let Some(resident_pages_str) = parts.next() else {
        return 0;
    };
    let Ok(resident_pages) = resident_pages_str.parse::<u64>() else {
        return 0;
    };
    // Standard Linux page size is 4 KiB; convert pages -> KiB safely.
    resident_pages.saturating_mul(4)
}

static LAST_TRIM_MS: AtomicU64 = AtomicU64::new(u64::MAX);
static LAST_UNLOAD_MS: AtomicU64 = AtomicU64::new(u64::MAX);
static LAST_DEEP_MS: AtomicU64 = AtomicU64::new(u64::MAX);

#[inline]
fn cooldown_elapsed(now_ms: u64, last_ms: u64, cooldown_ms: u64) -> bool {
    last_ms == u64::MAX || now_ms.saturating_sub(last_ms) >= cooldown_ms
}

#[no_mangle]
pub extern "C" fn xg_ram_governor_tick(
    now_ms: u64,
    window_minimized: bool,
    force_check: bool,
) -> u32 {
    let rss_kb = xg_process_rss_kb();
    let trim_threshold_kb: u64 = if window_minimized { 90 * 1024 } else { 150 * 1024 };
    let unload_threshold_kb: u64 = if window_minimized { 115 * 1024 } else { 190 * 1024 };
    let deep_threshold_kb: u64 = if window_minimized { 135 * 1024 } else { 225 * 1024 };

    let last_trim = LAST_TRIM_MS.load(Ordering::Relaxed);
    let last_unload = LAST_UNLOAD_MS.load(Ordering::Relaxed);
    let last_deep = LAST_DEEP_MS.load(Ordering::Relaxed);

    let mut actions = 0u32;
    if force_check
        || (rss_kb >= trim_threshold_kb
            && cooldown_elapsed(now_ms, last_trim, if window_minimized { 8_000 } else { 10_000 }))
    {
        LAST_TRIM_MS.store(now_ms, Ordering::Relaxed);
        actions |= 1;
    }
    if (force_check && window_minimized)
        || (rss_kb >= unload_threshold_kb
            && cooldown_elapsed(
                now_ms,
                last_unload,
                if window_minimized { 15_000 } else { 25_000 },
            ))
    {
        LAST_UNLOAD_MS.store(now_ms, Ordering::Relaxed);
        actions |= 2;
    }
    if (force_check && window_minimized)
        || (rss_kb >= deep_threshold_kb
            && cooldown_elapsed(
                now_ms,
                last_deep,
                if window_minimized { 25_000 } else { 35_000 },
            ))
    {
        LAST_DEEP_MS.store(now_ms, Ordering::Relaxed);
        actions |= 4;
    }
    actions
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn compress_roundtrip_mixed() {
        let mut src = Vec::with_capacity(64 * 4);
        for i in 0..32u8 {
            src.extend_from_slice(&[10, 20, 30, 255]);
            if i % 7 == 0 {
                src.extend_from_slice(&[i, i.wrapping_mul(3), 99, 200]);
            }
        }
        let compressed = xg_blob_compress_rgba(src.as_ptr(), src.len());
        assert!(!compressed.ptr.is_null());
        assert!(compressed.len < src.len());
        let comp_slice = unsafe { slice::from_raw_parts(compressed.ptr, compressed.len) };
        let decompressed =
            xg_blob_decompress_rgba(comp_slice.as_ptr(), comp_slice.len(), src.len());
        assert!(!decompressed.ptr.is_null());
        let dec_slice = unsafe { slice::from_raw_parts(decompressed.ptr, decompressed.len) };
        assert_eq!(dec_slice, src.as_slice());
        xg_buffer_free(compressed);
        xg_buffer_free(decompressed);
    }

    #[test]
    fn blur_works_without_oob() {
        let mut img = vec![255u8; 32 * 32 * 4];
        assert!(xg_box_blur_rgba(img.as_mut_ptr(), 32, 32, 32 * 4, 3, 2));
        // Edge-clamped blur must not darken solid opaque corners/edges.
        assert_eq!(&img[..4], &[255, 255, 255, 255]);
        assert_eq!(&img[img.len() - 4..], &[255, 255, 255, 255]);
        assert!(xg_process_rss_kb() > 0);
    }

    #[test]
    fn luminance_is_normalized_unit_range() {
        let white_premul = vec![128u8; 16 * 16 * 4];
        let lum = xg_measure_luminance_rgba(white_premul.as_ptr(), 16, 16, 16 * 4);
        assert!(lum > 0.98 && lum <= 1.0, "unexpected lum={lum}");

        let mut mid = Vec::with_capacity(16 * 16 * 4);
        for _ in 0..(16 * 16) {
            mid.extend_from_slice(&[64, 64, 64, 255]);
        }
        let lum_mid = xg_measure_luminance_rgba(mid.as_ptr(), 16, 16, 16 * 4);
        assert!(lum_mid > 0.20 && lum_mid < 0.30, "unexpected lum_mid={lum_mid}");
    }
}
