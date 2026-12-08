use std::cell::RefCell;
use std::slice;

thread_local! {
    static BLUR_TMP: RefCell<Vec<u8>> = const { RefCell::new(Vec::new()) };
    static BLUR_ACC: RefCell<Vec<u32>> = const { RefCell::new(Vec::new()) };
}

pub fn release_blur_scratch() {
    BLUR_TMP.with(|c| {
        let mut v = c.borrow_mut();
        v.clear();
        v.shrink_to_fit();
    });
    BLUR_ACC.with(|c| {
        let mut v = c.borrow_mut();
        v.clear();
        v.shrink_to_fit();
    });
}

#[inline(always)]
fn shrink_if_huge<T>(v: &mut Vec<T>, max_keep: usize) {
    if v.capacity() > max_keep {
        v.clear();
        v.shrink_to_fit();
    }
}

/// Branchless interior horizontal box blur pass using fixed-point reciprocal (zero divisions).
fn box_blur_h_row(src: &[u8], dst: &mut [u8], w: usize, radius: usize) {
    if w == 0 {
        return;
    }
    let r = radius;
    let d = (2 * r + 1) as u64;
    // 24-bit fixed-point reciprocal: (sum * recip + (1<<23)) >> 24 == round(sum / d)
    let recip = (((1u64 << 24) + (d >> 1)) / d) as u32;
    let last = w - 1;

    let mut sb = src[0] as u32 * (r as u32 + 1);
    let mut sg = src[1] as u32 * (r as u32 + 1);
    let mut sr = src[2] as u32 * (r as u32 + 1);
    let mut sa = src[3] as u32 * (r as u32 + 1);

    for k in 1..=r {
        let idx = k.min(last) * 4;
        sb += src[idx] as u32;
        sg += src[idx + 1] as u32;
        sr += src[idx + 2] as u32;
        sa += src[idx + 3] as u32;
    }

    // Small width fallback where left/right border regions overlap.
    if w <= 2 * r + 2 {
        for x in 0..w {
            let o = x * 4;
            dst[o] = ((sb.wrapping_mul(recip) + (1 << 23)) >> 24).min(255) as u8;
            dst[o + 1] = ((sg.wrapping_mul(recip) + (1 << 23)) >> 24).min(255) as u8;
            dst[o + 2] = ((sr.wrapping_mul(recip) + (1 << 23)) >> 24).min(255) as u8;
            dst[o + 3] = ((sa.wrapping_mul(recip) + (1 << 23)) >> 24).min(255) as u8;

            let out_i = x.saturating_sub(r) * 4;
            let in_i = (x + r + 1).min(last) * 4;
            sb = sb + src[in_i] as u32 - src[out_i] as u32;
            sg = sg + src[in_i + 1] as u32 - src[out_i + 1] as u32;
            sr = sr + src[in_i + 2] as u32 - src[out_i + 2] as u32;
            sa = sa + src[in_i + 3] as u32 - src[out_i + 3] as u32;
        }
        return;
    }

    // Region 1: Left clamped edge [0..r]
    let left_b = src[0] as u32;
    let left_g = src[1] as u32;
    let left_r = src[2] as u32;
    let left_a = src[3] as u32;
    for x in 0..=r {
        let o = x * 4;
        dst[o] = ((sb.wrapping_mul(recip) + (1 << 23)) >> 24) as u8;
        dst[o + 1] = ((sg.wrapping_mul(recip) + (1 << 23)) >> 24) as u8;
        dst[o + 2] = ((sr.wrapping_mul(recip) + (1 << 23)) >> 24) as u8;
        dst[o + 3] = ((sa.wrapping_mul(recip) + (1 << 23)) >> 24) as u8;

        let in_i = (x + r + 1) * 4;
        sb = sb + src[in_i] as u32 - left_b;
        sg = sg + src[in_i + 1] as u32 - left_g;
        sr = sr + src[in_i + 2] as u32 - left_r;
        sa = sa + src[in_i + 3] as u32 - left_a;
    }

    // Region 2: Fast branchless interior [r+1 .. w-r-1]
    let mid_end = w - r - 1;
    for x in (r + 1)..mid_end {
        let o = x * 4;
        dst[o] = ((sb.wrapping_mul(recip) + (1 << 23)) >> 24) as u8;
        dst[o + 1] = ((sg.wrapping_mul(recip) + (1 << 23)) >> 24) as u8;
        dst[o + 2] = ((sr.wrapping_mul(recip) + (1 << 23)) >> 24) as u8;
        dst[o + 3] = ((sa.wrapping_mul(recip) + (1 << 23)) >> 24) as u8;

        let out_i = (x - r) * 4;
        let in_i = (x + r + 1) * 4;
        sb = sb + src[in_i] as u32 - src[out_i] as u32;
        sg = sg + src[in_i + 1] as u32 - src[out_i + 1] as u32;
        sr = sr + src[in_i + 2] as u32 - src[out_i + 2] as u32;
        sa = sa + src[in_i + 3] as u32 - src[out_i + 3] as u32;
    }

    // Region 3: Right clamped edge [w-r-1 .. w]
    let right_off = last * 4;
    let right_b = src[right_off] as u32;
    let right_g = src[right_off + 1] as u32;
    let right_r = src[right_off + 2] as u32;
    let right_a = src[right_off + 3] as u32;
    for x in mid_end..w {
        let o = x * 4;
        dst[o] = ((sb.wrapping_mul(recip) + (1 << 23)) >> 24) as u8;
        dst[o + 1] = ((sg.wrapping_mul(recip) + (1 << 23)) >> 24) as u8;
        dst[o + 2] = ((sr.wrapping_mul(recip) + (1 << 23)) >> 24) as u8;
        dst[o + 3] = ((sa.wrapping_mul(recip) + (1 << 23)) >> 24) as u8;

        let out_i = (x - r) * 4;
        sb = sb + right_b - src[out_i] as u32;
        sg = sg + right_g - src[out_i + 1] as u32;
        sr = sr + right_r - src[out_i + 2] as u32;
        sa = sa + right_a - src[out_i + 3] as u32;
    }
}

/// Row-major vertical box blur pass: 100% linear cache-friendly access, LLVM SIMD auto-vectorized!
fn box_blur_v_row_major(
    src: &[u8],
    dst: &mut [u8],
    w: usize,
    h: usize,
    src_stride: usize,
    dst_stride: usize,
    radius: usize,
    acc: &mut [u32],
) {
    let row_bytes = w * 4;
    let r = radius;
    let d = (2 * r + 1) as u64;
    let recip = (((1u64 << 24) + (d >> 1)) / d) as u32;
    let last_y = h - 1;
    let r_plus_1 = (r + 1) as u32;

    // Seed sliding row accumulator with (r + 1) * row[0] + sum(row[1..=r]).
    let first_row = &src[0..row_bytes];
    for i in 0..row_bytes {
        acc[i] = first_row[i] as u32 * r_plus_1;
    }
    for k in 1..=r {
        let sy = k.min(last_y);
        let srow = &src[sy * src_stride..sy * src_stride + row_bytes];
        for i in 0..row_bytes {
            acc[i] += srow[i] as u32;
        }
    }

    // Sweep y = 0..h row-by-row: contiguous inner loops auto-vectorize cleanly to SSE2/AVX2.
    for y in 0..h {
        let drow = &mut dst[y * dst_stride..y * dst_stride + row_bytes];
        for i in 0..row_bytes {
            drow[i] = ((acc[i].wrapping_mul(recip) + (1 << 23)) >> 24) as u8;
        }

        let out_y = y.saturating_sub(r);
        let in_y = (y + r + 1).min(last_y);
        if out_y != in_y {
            let out_row = &src[out_y * src_stride..out_y * src_stride + row_bytes];
            let in_row = &src[in_y * src_stride..in_y * src_stride + row_bytes];
            for i in 0..row_bytes {
                acc[i] = acc[i] + in_row[i] as u32 - out_row[i] as u32;
            }
        }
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
    let total_bytes = match stride.checked_mul(h) {
        Some(v) => v,
        None => return false,
    };
    let img = unsafe { slice::from_raw_parts_mut(rgba, total_bytes) };
    let r = (radius.clamp(1, 64)) as usize;
    let num_passes = passes.clamp(1, 4);
    let compact_stride = row_bytes;
    let scratch_len = match compact_stride.checked_mul(h) {
        Some(v) => v,
        None => return false,
    };

    BLUR_TMP.with(|tmp_cell| {
        BLUR_ACC.with(|acc_cell| {
            let mut tmp = tmp_cell.borrow_mut();
            let mut acc = acc_cell.borrow_mut();
            if tmp.len() < scratch_len {
                tmp.resize(scratch_len, 0);
            }
            if acc.len() < row_bytes {
                acc.resize(row_bytes, 0);
            }
            let tmp_slice = &mut tmp[..scratch_len];
            let acc_slice = &mut acc[..row_bytes];

            for _ in 0..num_passes {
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
                box_blur_v_row_major(
                    tmp_slice,
                    img,
                    w,
                    h,
                    compact_stride,
                    stride,
                    r,
                    acc_slice,
                );
            }
            // Prevent persistent thread-local bloat after occasional large wallpaper blurs.
            shrink_if_huge(&mut tmp, 1024 * 1024);
            shrink_if_huge(&mut acc, 64 * 1024);
        });
    });
    true
}

/// Fast zero-allocation exact radius-3 triangular blur ([1,2,3,4,3,2,1]/16)
/// matching lib_ui Images::Blur() with row-major SIMD-friendly vertical pass.
#[no_mangle]
pub extern "C" fn xg_fast_blur_r3_rgba(
    rgba: *mut u8,
    width: i32,
    height: i32,
    stride_bytes: i32,
) -> bool {
    if rgba.is_null() || width < 8 || height < 8 {
        return false;
    }
    let w = width as usize;
    let h = height as usize;
    let stride = stride_bytes as usize;
    let row_bytes = w * 4;
    if stride < row_bytes {
        return false;
    }
    let total_bytes = match stride.checked_mul(h) {
        Some(v) => v,
        None => return false,
    };
    let img = unsafe { slice::from_raw_parts_mut(rgba, total_bytes) };
    let scratch_len = match row_bytes.checked_mul(h) {
        Some(v) => v,
        None => return false,
    };

    // Exact radius=3 triangular filter == 2 passes of radius=1.5? No: [1,2,3,4,3,2,1]/16
    // equals 2 passes of box(width=4) == [1,1,1,1] * [1,1,1,1] / 16!
    // Even simpler: compute [1,2,3,4,3,2,1] >> 4 directly per row and per row-major vertical window!
    BLUR_TMP.with(|tmp_cell| {
        let mut tmp = tmp_cell.borrow_mut();
        if tmp.len() < scratch_len {
            tmp.resize(scratch_len, 0);
        }
        let mid = &mut tmp[..scratch_len];

        // Horizontal pass: [1, 2, 3, 4, 3, 2, 1] >> 4
        let last_x = w - 1;
        for y in 0..h {
            let srow = &img[y * stride..y * stride + row_bytes];
            let drow = &mut mid[y * row_bytes..(y + 1) * row_bytes];
            for x in 0usize..3 {
                let xm3 = 0usize;
                let xm2 = x.saturating_sub(2) * 4;
                let xm1 = x.saturating_sub(1) * 4;
                let x0 = x * 4;
                let xp1 = (x + 1) * 4;
                let xp2 = (x + 2) * 4;
                let xp3 = (x + 3) * 4;
                for c in 0..4 {
                    let s = srow[xm3 + c] as u32
                        + (srow[xm2 + c] as u32) * 2
                        + (srow[xm1 + c] as u32) * 3
                        + (srow[x0 + c] as u32) * 4
                        + (srow[xp1 + c] as u32) * 3
                        + (srow[xp2 + c] as u32) * 2
                        + srow[xp3 + c] as u32;
                    drow[x0 + c] = (s >> 4) as u8;
                }
            }
            for x in 3..(w - 3) {
                let o = x * 4;
                for c in 0..4 {
                    let s = srow[o - 12 + c] as u32
                        + (srow[o - 8 + c] as u32) * 2
                        + (srow[o - 4 + c] as u32) * 3
                        + (srow[o + c] as u32) * 4
                        + (srow[o + 4 + c] as u32) * 3
                        + (srow[o + 8 + c] as u32) * 2
                        + srow[o + 12 + c] as u32;
                    drow[o + c] = (s >> 4) as u8;
                }
            }
            for x in (w - 3)..w {
                let xm3 = (x - 3) * 4;
                let xm2 = (x - 2) * 4;
                let xm1 = (x - 1) * 4;
                let x0 = x * 4;
                let xp1 = (x + 1).min(last_x) * 4;
                let xp2 = (x + 2).min(last_x) * 4;
                let xp3 = last_x * 4;
                for c in 0..4 {
                    let s = srow[xm3 + c] as u32
                        + (srow[xm2 + c] as u32) * 2
                        + (srow[xm1 + c] as u32) * 3
                        + (srow[x0 + c] as u32) * 4
                        + (srow[xp1 + c] as u32) * 3
                        + (srow[xp2 + c] as u32) * 2
                        + srow[xp3 + c] as u32;
                    drow[x0 + c] = (s >> 4) as u8;
                }
            }
        }

        // Row-major vertical pass: [1, 2, 3, 4, 3, 2, 1] >> 4 (contiguous x loop -> SIMD!)
        let last_y = h - 1;
        for y in 0..h {
            let rm3 = &mid[y.saturating_sub(3) * row_bytes..][..row_bytes];
            let rm2 = &mid[y.saturating_sub(2) * row_bytes..][..row_bytes];
            let rm1 = &mid[y.saturating_sub(1) * row_bytes..][..row_bytes];
            let r0 = &mid[y * row_bytes..][..row_bytes];
            let rp1 = &mid[(y + 1).min(last_y) * row_bytes..][..row_bytes];
            let rp2 = &mid[(y + 2).min(last_y) * row_bytes..][..row_bytes];
            let rp3 = &mid[(y + 3).min(last_y) * row_bytes..][..row_bytes];
            let dst = &mut img[y * stride..y * stride + row_bytes];
            for i in 0..row_bytes {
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
        shrink_if_huge(&mut tmp, 1024 * 1024);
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
    let step_x = (w / 36).max(1);
    let step_y = (h / 36).max(1);

    // Fixed-point BT.709 weights scaled by 1024: R=218, G=732, B=74 (sum=1024).
    let mut total_lum: u64 = 0;
    let mut total_alpha: u64 = 0;
    let mut y = 0usize;
    while y < h {
        let row = &data[y * stride..y * stride + w * 4];
        let mut x = 0usize;
        while x < w {
            let off = x * 4;
            let b = row[off] as u32;
            let g = row[off + 1] as u32;
            let r = row[off + 2] as u32;
            let a = row[off + 3] as u32;
            if a > 12 {
                let lum = (218 * r + 732 * g + 74 * b) >> 10; // 0..=255
                let max_rgb = r.max(g).max(b);
                // If unpremultiplied (max_rgb > a), scale by alpha/255; else already premultiplied.
                let weighted = if max_rgb > a + 1 {
                    (lum * a + 127) / 255
                } else {
                    lum.min(a)
                };
                total_lum += weighted as u64;
                total_alpha += a as u64;
            }
            x += step_x;
        }
        y += step_y;
    }
    if total_alpha > 4 {
        (total_lum as f64 / total_alpha as f64).clamp(0.0, 1.0)
    } else {
        0.0
    }
}
