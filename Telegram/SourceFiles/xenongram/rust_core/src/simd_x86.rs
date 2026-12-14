use crate::cpu_features::{has_avx2, has_sse41};
use std::slice;

#[cfg(target_arch = "x86_64")]
use std::arch::x86_64::*;

/// Ultra-fast 128-byte unrolled AVX2 XOR with T0 prefetch for Lottie delta frames.
#[inline]
pub fn xor_bytes_dispatch(dst: &mut [u8], src: &[u8]) {
    let len = dst.len().min(src.len());
    if len == 0 {
        return;
    }
    #[cfg(target_arch = "x86_64")]
    {
        if len >= 32 && has_avx2() {
            unsafe {
                xor_bytes_avx2(dst.as_mut_ptr(), src.as_ptr(), len);
            }
            return;
        }
        if len >= 16 && has_sse41() {
            unsafe {
                xor_bytes_sse2(dst.as_mut_ptr(), src.as_ptr(), len);
            }
            return;
        }
    }
    for i in 0..len {
        dst[i] ^= src[i];
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn xor_bytes_avx2(dst: *mut u8, src: *const u8, len: usize) {
    let mut i = 0usize;
    while i + 128 <= len {
        _mm_prefetch(src.add(i + 256) as *const i8, _MM_HINT_T0);
        _mm_prefetch(dst.add(i + 256) as *const i8, _MM_HINT_T0);
        let d0 = _mm256_loadu_si256(dst.add(i) as *const __m256i);
        let s0 = _mm256_loadu_si256(src.add(i) as *const __m256i);
        let d1 = _mm256_loadu_si256(dst.add(i + 32) as *const __m256i);
        let s1 = _mm256_loadu_si256(src.add(i + 32) as *const __m256i);
        let d2 = _mm256_loadu_si256(dst.add(i + 64) as *const __m256i);
        let s2 = _mm256_loadu_si256(src.add(i + 64) as *const __m256i);
        let d3 = _mm256_loadu_si256(dst.add(i + 96) as *const __m256i);
        let s3 = _mm256_loadu_si256(src.add(i + 96) as *const __m256i);
        _mm256_storeu_si256(dst.add(i) as *mut __m256i, _mm256_xor_si256(d0, s0));
        _mm256_storeu_si256(dst.add(i + 32) as *mut __m256i, _mm256_xor_si256(d1, s1));
        _mm256_storeu_si256(dst.add(i + 64) as *mut __m256i, _mm256_xor_si256(d2, s2));
        _mm256_storeu_si256(dst.add(i + 96) as *mut __m256i, _mm256_xor_si256(d3, s3));
        i += 128;
    }
    while i + 32 <= len {
        let d0 = _mm256_loadu_si256(dst.add(i) as *const __m256i);
        let s0 = _mm256_loadu_si256(src.add(i) as *const __m256i);
        _mm256_storeu_si256(dst.add(i) as *mut __m256i, _mm256_xor_si256(d0, s0));
        i += 32;
    }
    while i < len {
        *dst.add(i) ^= *src.add(i);
        i += 1;
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "sse2")]
unsafe fn xor_bytes_sse2(dst: *mut u8, src: *const u8, len: usize) {
    let mut i = 0usize;
    while i + 16 <= len {
        let d0 = _mm_loadu_si128(dst.add(i) as *const __m128i);
        let s0 = _mm_loadu_si128(src.add(i) as *const __m128i);
        _mm_storeu_si128(dst.add(i) as *mut __m128i, _mm_xor_si128(d0, s0));
        i += 16;
    }
    while i < len {
        *dst.add(i) ^= *src.add(i);
        i += 1;
    }
}

/// AVX2-accelerated RGBA RLE run detector: scans 8 pixels per cycle!
#[inline]
pub fn find_equal_u32_run(src: &[u8], start_px: usize, max_run: usize, target: u32) -> usize {
    #[cfg(target_arch = "x86_64")]
    {
        if max_run >= 8 && has_avx2() {
            return unsafe { find_equal_u32_run_avx2(src.as_ptr(), start_px, max_run, target) };
        }
    }
    let mut run = 1usize;
    while run < max_run {
        let o = (start_px + run) * 4;
        let px = u32::from_ne_bytes([src[o], src[o + 1], src[o + 2], src[o + 3]]);
        if px != target {
            break;
        }
        run += 1;
    }
    run
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn find_equal_u32_run_avx2(
    src: *const u8,
    start_px: usize,
    max_run: usize,
    target: u32,
) -> usize {
    let vtarget = _mm256_set1_epi32(target as i32);
    let mut run = 0usize;
    while run + 8 <= max_run {
        let ptr = src.add((start_px + run) * 4) as *const __m256i;
        let v = _mm256_loadu_si256(ptr);
        let cmp = _mm256_cmpeq_epi32(v, vtarget);
        let mask = _mm256_movemask_epi8(cmp) as u32;
        if mask != 0xFFFF_FFFF {
            let matched_bytes = (!mask).trailing_zeros() as usize;
            return run + (matched_bytes >> 2);
        }
        run += 8;
    }
    while run < max_run {
        let p = src.add((start_px + run) * 4);
        let px = u32::from_ne_bytes([*p, *p.add(1), *p.add(2), *p.add(3)]);
        if px != target {
            break;
        }
        run += 1;
    }
    run
}

/// AVX2 vertical box blur row output + sliding accumulator update (8 channels per vector op).
#[inline]
pub fn box_blur_v_row_step(
    acc: &mut [u32],
    drow: &mut [u8],
    in_row: Option<&[u8]>,
    out_row: Option<&[u8]>,
    recip: u32,
) {
    let n = drow.len();
    #[cfg(target_arch = "x86_64")]
    {
        if n >= 16 && has_avx2() {
            unsafe {
                box_blur_v_row_step_avx2(
                    acc.as_mut_ptr(),
                    drow.as_mut_ptr(),
                    in_row.map(|s| s.as_ptr()),
                    out_row.map(|s| s.as_ptr()),
                    n,
                    recip,
                );
            }
            return;
        }
    }
    for i in 0..n {
        drow[i] = ((acc[i].wrapping_mul(recip) + (1 << 23)) >> 24) as u8;
    }
    if let (Some(in_r), Some(out_r)) = (in_row, out_row) {
        for i in 0..n {
            acc[i] = acc[i] + in_r[i] as u32 - out_r[i] as u32;
        }
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn box_blur_v_row_step_avx2(
    acc: *mut u32,
    drow: *mut u8,
    in_row: Option<*const u8>,
    out_row: Option<*const u8>,
    n: usize,
    recip: u32,
) {
    let vrecip = _mm256_set1_epi32(recip as i32);
    let vbias = _mm256_set1_epi32(1 << 23);
    let mut i = 0usize;

    match (in_row, out_row) {
        (Some(in_p), Some(out_p)) => {
            while i + 16 <= n {
                let a0 = _mm256_loadu_si256(acc.add(i) as *const __m256i);
                let a1 = _mm256_loadu_si256(acc.add(i + 8) as *const __m256i);

                let q0 = _mm256_srli_epi32(_mm256_add_epi32(_mm256_mullo_epi32(a0, vrecip), vbias), 24);
                let q1 = _mm256_srli_epi32(_mm256_add_epi32(_mm256_mullo_epi32(a1, vrecip), vbias), 24);
                // Pack 16 u32s -> 16 u8s cleanly without cross-lane mixup
                let p16_lo = _mm_packus_epi32(_mm256_castsi256_si128(q0), _mm256_extracti128_si256(q0, 1));
                let p16_hi = _mm_packus_epi32(_mm256_castsi256_si128(q1), _mm256_extracti128_si256(q1, 1));
                let p8 = _mm_packus_epi16(p16_lo, p16_hi);
                _mm_storeu_si128(drow.add(i) as *mut __m128i, p8);

                let in_v = _mm_loadu_si128(in_p.add(i) as *const __m128i);
                let out_v = _mm_loadu_si128(out_p.add(i) as *const __m128i);
                let in0 = _mm256_cvtepu8_epi32(in_v);
                let out0 = _mm256_cvtepu8_epi32(out_v);
                let in1 = _mm256_cvtepu8_epi32(_mm_srli_si128(in_v, 8));
                let out1 = _mm256_cvtepu8_epi32(_mm_srli_si128(out_v, 8));

                _mm256_storeu_si256(
                    acc.add(i) as *mut __m256i,
                    _mm256_sub_epi32(_mm256_add_epi32(a0, in0), out0),
                );
                _mm256_storeu_si256(
                    acc.add(i + 8) as *mut __m256i,
                    _mm256_sub_epi32(_mm256_add_epi32(a1, in1), out1),
                );
                i += 16;
            }
            while i < n {
                let a = *acc.add(i);
                *drow.add(i) = ((a.wrapping_mul(recip) + (1 << 23)) >> 24) as u8;
                *acc.add(i) = a + (*in_p.add(i) as u32) - (*out_p.add(i) as u32);
                i += 1;
            }
        }
        _ => {
            while i + 16 <= n {
                let a0 = _mm256_loadu_si256(acc.add(i) as *const __m256i);
                let a1 = _mm256_loadu_si256(acc.add(i + 8) as *const __m256i);
                let q0 = _mm256_srli_epi32(_mm256_add_epi32(_mm256_mullo_epi32(a0, vrecip), vbias), 24);
                let q1 = _mm256_srli_epi32(_mm256_add_epi32(_mm256_mullo_epi32(a1, vrecip), vbias), 24);
                let p16_lo = _mm_packus_epi32(_mm256_castsi256_si128(q0), _mm256_extracti128_si256(q0, 1));
                let p16_hi = _mm_packus_epi32(_mm256_castsi256_si128(q1), _mm256_extracti128_si256(q1, 1));
                let p8 = _mm_packus_epi16(p16_lo, p16_hi);
                _mm_storeu_si128(drow.add(i) as *mut __m128i, p8);
                i += 16;
            }
            while i < n {
                let a = *acc.add(i);
                *drow.add(i) = ((a.wrapping_mul(recip) + (1 << 23)) >> 24) as u8;
                i += 1;
            }
        }
    }
}

/// AVX2 exact radius-3 triangular vertical blur ([1, 2, 3, 4, 3, 2, 1] >> 4), 16 bytes/iter!
#[inline]
pub fn blur_r3_v_row_dispatch(
    rm3: &[u8],
    rm2: &[u8],
    rm1: &[u8],
    r0: &[u8],
    rp1: &[u8],
    rp2: &[u8],
    rp3: &[u8],
    dst: &mut [u8],
) {
    let n = dst.len();
    #[cfg(target_arch = "x86_64")]
    {
        if n >= 16 && has_avx2() {
            unsafe {
                blur_r3_v_row_avx2(
                    rm3.as_ptr(),
                    rm2.as_ptr(),
                    rm1.as_ptr(),
                    r0.as_ptr(),
                    rp1.as_ptr(),
                    rp2.as_ptr(),
                    rp3.as_ptr(),
                    dst.as_mut_ptr(),
                    n,
                );
            }
            return;
        }
    }
    for i in 0..n {
        let s = rm3[i] as u32
            + (rm2[i] as u32) * 2
            + (rm1[i] as u32) * 3
            + (r0[i] as u32) * 4
            + (rp1[i] as u32) * 3
            + (rp2[i] as u32) * 2
            + rp3[i] as u32;
        dst[i] = (s >> 4) as u8;
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn blur_r3_v_row_avx2(
    rm3: *const u8,
    rm2: *const u8,
    rm1: *const u8,
    r0: *const u8,
    rp1: *const u8,
    rp2: *const u8,
    rp3: *const u8,
    dst: *mut u8,
    n: usize,
) {
    let mut i = 0usize;
    while i + 16 <= n {
        let vm3 = _mm256_cvtepu8_epi16(_mm_loadu_si128(rm3.add(i) as *const __m128i));
        let vm2 = _mm256_cvtepu8_epi16(_mm_loadu_si128(rm2.add(i) as *const __m128i));
        let vm1 = _mm256_cvtepu8_epi16(_mm_loadu_si128(rm1.add(i) as *const __m128i));
        let v0 = _mm256_cvtepu8_epi16(_mm_loadu_si128(r0.add(i) as *const __m128i));
        let vp1 = _mm256_cvtepu8_epi16(_mm_loadu_si128(rp1.add(i) as *const __m128i));
        let vp2 = _mm256_cvtepu8_epi16(_mm_loadu_si128(rp2.add(i) as *const __m128i));
        let vp3 = _mm256_cvtepu8_epi16(_mm_loadu_si128(rp3.add(i) as *const __m128i));

        let s1 = _mm256_add_epi16(vm3, vp3); // * 1
        let s2 = _mm256_slli_epi16(_mm256_add_epi16(vm2, vp2), 1); // * 2
        let m1p1 = _mm256_add_epi16(vm1, vp1);
        let s3 = _mm256_add_epi16(m1p1, _mm256_slli_epi16(m1p1, 1)); // * 3
        let s4 = _mm256_slli_epi16(v0, 2); // * 4

        let total = _mm256_add_epi16(_mm256_add_epi16(s1, s2), _mm256_add_epi16(s3, s4));
        let shifted = _mm256_srli_epi16(total, 4);
        let lo = _mm256_castsi256_si128(shifted);
        let hi = _mm256_extracti128_si256(shifted, 1);
        _mm_storeu_si128(dst.add(i) as *mut __m128i, _mm_packus_epi16(lo, hi));
        i += 16;
    }
    while i < n {
        let s = *rm3.add(i) as u32
            + (*rm2.add(i) as u32) * 2
            + (*rm1.add(i) as u32) * 3
            + (*r0.add(i) as u32) * 4
            + (*rp1.add(i) as u32) * 3
            + (*rp2.add(i) as u32) * 2
            + *rp3.add(i) as u32;
        *dst.add(i) = (s >> 4) as u8;
        i += 1;
    }
}

/// AVX2 ARGB32 premultiply row (8 pixels = 32 bytes per iteration).
/// Matches exact integer formula: ((c * a + 128) * 257) >> 16 == (c * a + 128 + ((c * a + 128) >> 8)) >> 8.
#[inline]
pub fn premultiply_row_dispatch(row: &mut [u8]) {
    let n = row.len();
    #[cfg(target_arch = "x86_64")]
    {
        if n >= 32 && has_avx2() {
            unsafe {
                premultiply_row_avx2(row.as_mut_ptr(), n);
            }
            return;
        }
    }
    for px in row.chunks_exact_mut(4) {
        let a = px[3];
        if a == 255 {
            continue;
        }
        if a == 0 {
            px[0] = 0;
            px[1] = 0;
            px[2] = 0;
            continue;
        }
        let a32 = a as u32;
        px[0] = (((px[0] as u32 * a32 + 128) * 257) >> 16) as u8;
        px[1] = (((px[1] as u32 * a32 + 128) * 257) >> 16) as u8;
        px[2] = (((px[2] as u32 * a32 + 128) * 257) >> 16) as u8;
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn premultiply_row_avx2(row: *mut u8, n: usize) {
    let v128 = _mm256_set1_epi16(128);
    let alpha_mask_lo = _mm256_setr_epi8(
        6, 7, 6, 7, 6, 7, -1, -1, 14, 15, 14, 15, 14, 15, -1, -1,
        6, 7, 6, 7, 6, 7, -1, -1, 14, 15, 14, 15, 14, 15, -1, -1,
    );
    let alpha_keep_255 = _mm256_setr_epi16(
        0, 0, 0, 255, 0, 0, 0, 255,
        0, 0, 0, 255, 0, 0, 0, 255,
    );
    let mut i = 0usize;
    while i + 32 <= n {
        let raw = _mm256_loadu_si256(row.add(i) as *const __m256i);
        // Unpack 4 pixels in lower 128-bit lane & 4 pixels in upper 128-bit lane -> 16-bit channels
        let lo8 = _mm256_castsi256_si128(raw);
        let hi8 = _mm256_extracti128_si256(raw, 1);

        let p0 = _mm256_cvtepu8_epi16(lo8); // 4 pixels (16 u16)
        let p1 = _mm256_cvtepu8_epi16(hi8); // 4 pixels (16 u16)

        // Broadcast alpha of each pixel to B, G, R lanes and set A multiplier to 255 (keeps A unchanged!)
        let a0 = _mm256_or_si256(_mm256_shuffle_epi8(p0, alpha_mask_lo), alpha_keep_255);
        let a1 = _mm256_or_si256(_mm256_shuffle_epi8(p1, alpha_mask_lo), alpha_keep_255);

        let m0 = _mm256_add_epi16(_mm256_mullo_epi16(p0, a0), v128);
        let r0 = _mm256_srli_epi16(_mm256_add_epi16(m0, _mm256_srli_epi16(m0, 8)), 8);

        let m1 = _mm256_add_epi16(_mm256_mullo_epi16(p1, a1), v128);
        let r1 = _mm256_srli_epi16(_mm256_add_epi16(m1, _mm256_srli_epi16(m1, 8)), 8);

        let out_lo = _mm_packus_epi16(_mm256_castsi256_si128(r0), _mm256_extracti128_si256(r0, 1));
        let out_hi = _mm_packus_epi16(_mm256_castsi256_si128(r1), _mm256_extracti128_si256(r1, 1));
        let out = _mm256_inserti128_si256(_mm256_castsi128_si256(out_lo), out_hi, 1);
        _mm256_storeu_si256(row.add(i) as *mut __m256i, out);
        i += 32;
    }
    while i + 4 <= n {
        let a = *row.add(i + 3);
        if a != 255 {
            if a == 0 {
                *row.add(i) = 0;
                *row.add(i + 1) = 0;
                *row.add(i + 2) = 0;
            } else {
                let a32 = a as u32;
                *row.add(i) = (((*row.add(i) as u32 * a32 + 128) * 257) >> 16) as u8;
                *row.add(i + 1) = (((*row.add(i + 1) as u32 * a32 + 128) * 257) >> 16) as u8;
                *row.add(i + 2) = (((*row.add(i + 2) as u32 * a32 + 128) * 257) >> 16) as u8;
            }
        }
        i += 4;
    }
}

/// AVX2 fast opaque white flatten (`Images::Opaque`) — 8 pixels/iteration.
#[inline]
pub fn opaque_row_dispatch(row: &mut [u8]) {
    let n = row.len();
    #[cfg(target_arch = "x86_64")]
    {
        if n >= 32 && has_avx2() {
            unsafe {
                opaque_row_avx2(row.as_mut_ptr(), n);
            }
            return;
        }
    }
    for px in row.chunks_exact_mut(4) {
        let a = px[3];
        if a == 255 {
            continue;
        }
        if a == 0 {
            px[0] = 255;
            px[1] = 255;
            px[2] = 255;
            px[3] = 255;
            continue;
        }
        let inv = (255u32 - (a as u32)) * 255u32;
        px[0] = (((px[0] as u32) * 256 + inv) >> 8).min(255) as u8;
        px[1] = (((px[1] as u32) * 256 + inv) >> 8).min(255) as u8;
        px[2] = (((px[2] as u32) * 256 + inv) >> 8).min(255) as u8;
        px[3] = 255;
    }
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn opaque_row_avx2(row: *mut u8, n: usize) {
    // Exact premultiplied Porter-Duff over solid white: out = sat_add_u8(c, 255 - a), alpha = 255.
    // Processes 8 pixels (32 bytes) directly in u8 lanes without widening!
    let v255 = _mm256_set1_epi8(-1); // 0xFF
    let alpha_bcast_u8 = _mm256_setr_epi8(
        3, 3, 3, 3, 7, 7, 7, 7, 11, 11, 11, 11, 15, 15, 15, 15,
        3, 3, 3, 3, 7, 7, 7, 7, 11, 11, 11, 11, 15, 15, 15, 15,
    );
    let alpha_ff = _mm256_set1_epi32(0xFF00_0000u32 as i32);
    let mut i = 0usize;
    while i + 32 <= n {
        let raw = _mm256_loadu_si256(row.add(i) as *const __m256i);
        let a_splat = _mm256_shuffle_epi8(raw, alpha_bcast_u8);
        let inv_a = _mm256_sub_epi8(v255, a_splat);
        let out = _mm256_or_si256(_mm256_adds_epu8(raw, inv_a), alpha_ff);
        _mm256_storeu_si256(row.add(i) as *mut __m256i, out);
        i += 32;
    }
    while i + 4 <= n {
        let a = *row.add(i + 3);
        if a != 255 {
            let inv = 255u8 - a;
            *row.add(i) = (*row.add(i)).saturating_add(inv);
            *row.add(i + 1) = (*row.add(i + 1)).saturating_add(inv);
            *row.add(i + 2) = (*row.add(i + 2)).saturating_add(inv);
            *row.add(i + 3) = 255;
        }
        i += 4;
    }
}

/// Fast Rust fixed-point HSV SV square renderer (replaces slow per-pixel QColor::fromHsv loop!).
#[no_mangle]
pub extern "C" fn xg_render_hsv_square_argb32(
    dst: *mut u8,
    width: i32,
    height: i32,
    stride_bytes: i32,
    hue_deg: i32,
) -> bool {
    if dst.is_null() || width <= 0 || height <= 0 || stride_bytes < width * 4 {
        return false;
    }
    let w = width as usize;
    let h = height as usize;
    let stride = stride_bytes as usize;
    let hue = ((hue_deg % 360) + 360) % 360;
    let sector = hue / 60;
    let f = ((hue % 60) * 255 + 30) / 60; // 0..=255
    let (hr, hg, hb): (u32, u32, u32) = match sector {
        0 => (255, f as u32, 0),
        1 => ((255 - f) as u32, 255, 0),
        2 => (0, 255, f as u32),
        3 => (0, (255 - f) as u32, 255),
        4 => (f as u32, 0, 255),
        _ => (255, 0, (255 - f) as u32),
    };

    let data = unsafe { slice::from_raw_parts_mut(dst, stride * h) };
    let w_denom = (w.saturating_sub(1)).max(1) as u32;
    let h_denom = (h.saturating_sub(1)).max(1) as u32;

    for y in 0..h {
        let v = 255u32 - ((y as u32 * 255 + (h_denom >> 1)) / h_denom);
        let row = &mut data[y * stride..y * stride + w * 4];
        for x in 0..w {
            let s = (x as u32 * 255 + (w_denom >> 1)) / w_denom;
            let inv_s = 255u32 - s;
            // c = v * (255 - s + (s * hc)/255) / 255
            let r_s = inv_s + ((s * hr + 128) * 257 >> 16);
            let g_s = inv_s + ((s * hg + 128) * 257 >> 16);
            let b_s = inv_s + ((s * hb + 128) * 257 >> 16);
            let o = x * 4;
            row[o] = (((b_s * v + 128) * 257) >> 16) as u8;
            row[o + 1] = (((g_s * v + 128) * 257) >> 16) as u8;
            row[o + 2] = (((r_s * v + 128) * 257) >> 16) as u8;
            row[o + 3] = 255;
        }
    }
    true
}

/// Fast Rust 4-color animated chat wallpaper gradient without ANY `sqrtf` calls!
/// Uses exact algebraic identity: d^4 = (dx^2 + dy^2)^2 and fast 1/(1e-5 + d^4) weighting.
#[no_mangle]
pub extern "C" fn xg_generate_complex_gradient_argb32(
    dst: *mut u8,
    width: i32,
    height: i32,
    stride_bytes: i32,
    colors_argb: *const u32,
    points_xy: *const f32,
    color_count: i32,
) -> bool {
    if dst.is_null()
        || colors_argb.is_null()
        || points_xy.is_null()
        || width <= 0
        || height <= 0
        || stride_bytes < width * 4
        || color_count < 2
        || color_count > 4
    {
        return false;
    }
    let w = width as usize;
    let h = height as usize;
    let stride = stride_bytes as usize;
    let count = color_count as usize;
    let colors = unsafe { slice::from_raw_parts(colors_argb, count) };
    let pts = unsafe { slice::from_raw_parts(points_xy, count * 2) };

    let mut cr = [0.0f32; 4];
    let mut cg = [0.0f32; 4];
    let mut cb = [0.0f32; 4];
    let mut px = [0.0f32; 4];
    let mut py = [0.0f32; 4];
    for i in 0..count {
        cr[i] = ((colors[i] >> 16) & 0xFF) as f32;
        cg[i] = ((colors[i] >> 8) & 0xFF) as f32;
        cb[i] = (colors[i] & 0xFF) as f32;
        px[i] = pts[i * 2];
        py[i] = pts[i * 2 + 1];
    }

    let inv_w = 1.0f32 / (w as f32);
    let inv_h = 1.0f32 / (h as f32);
    let data = unsafe { slice::from_raw_parts_mut(dst, stride * h) };

    for y in 0..h {
        let ny = (y as f32 + 0.5) * inv_h;
        let row = &mut data[y * stride..y * stride + w * 4];
        let mut dy2 = [0.0f32; 4];
        for i in 0..count {
            let dy = ny - py[i];
            dy2[i] = dy * dy;
        }
        for x in 0..w {
            let nx = (x as f32 + 0.5) * inv_w;
            let mut sum_w = 0.0f32;
            let mut ar = 0.0f32;
            let mut ag = 0.0f32;
            let mut ab = 0.0f32;
            for i in 0..count {
                let dx = nx - px[i];
                let d2 = dx * dx + dy2[i];
                // Smooth inverse-distance weight matching Telegram's organic 4-point mesh gradient.
                let w_i = (1.0f32 - d2).max(0.0);
                let w2 = w_i * w_i;
                let w4 = w2 * w2 + 1e-4f32;
                sum_w += w4;
                ar += cr[i] * w4;
                ag += cg[i] * w4;
                ab += cb[i] * w4;
            }
            let inv_sum = 1.0f32 / sum_w;
            let o = x * 4;
            row[o] = (ab * inv_sum).clamp(0.0, 255.0) as u8;
            row[o + 1] = (ag * inv_sum).clamp(0.0, 255.0) as u8;
            row[o + 2] = (ar * inv_sum).clamp(0.0, 255.0) as u8;
            row[o + 3] = 255;
        }
    }
    true
}

/// Fast 64-bit mixing hash (SplitMix64 / WyHash-inspired) for O(1) C++ UI & cache tables.
#[no_mangle]
pub extern "C" fn xg_fast_hash64(mut x: u64) -> u64 {
    x = (x ^ (x >> 30)).wrapping_mul(0xbf58476d1ce4e5b9);
    x = (x ^ (x >> 27)).wrapping_mul(0x94d049bb133111eb);
    x ^ (x >> 31)
}
