/// Ultra-Fast AVX2 Optical Liquid Glass 2.0 Compositor & Color Engine in Rust (v0.5).
/// Zero-lag architecture:
///   1) Multi-pass AVX2 Gaussian-approximating blur (via simd_blur)
///   2) Zero-full-copy O(perimeter) curved-lens edge refraction (only touches border band!)
///   3) Division-free AVX2/scalar BT.709 Apple Vibrancy saturation + micro-contrast + veil tint
///   4) Dominant vibrant accent extractor for Adaptive Chat Glass Tint (Liquid Glass 2.0)
///   5) HSL Accent Palette builder & Dynamic Island equalizer bar physics
use crate::simd_blur::xg_box_blur_rgba;
use std::cell::RefCell;
use std::slice;

thread_local! {
    static GLASS_EDGE_TMP: RefCell<Vec<u8>> = const { RefCell::new(Vec::new()) };
}

pub fn release_glass_scratch() {
    GLASS_EDGE_TMP.with(|c| {
        let mut v = c.borrow_mut();
        v.clear();
        v.shrink_to_fit();
    });
}

#[inline(always)]
fn clamp_u8(v: i32) -> u8 {
    v.clamp(0, 255) as u8
}

#[inline(always)]
fn div255_round(x: i32) -> i32 {
    ((x + 128) * 257) >> 16
}

#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
unsafe fn vibrancy_row_avx2(
    row: &mut [u8],
    sat: i32,
    con: i32,
    ta: i32,
    tr: i32,
    tg: i32,
    tb: i32,
) {
    use core::arch::x86_64::*;

    let w_px = row.len() / 4;
    let mut x = 0usize;
    let ptr = row.as_mut_ptr();

    let v_sat = _mm256_set1_epi16(sat as i16);
    let v_con = _mm256_set1_epi16(con as i16);
    let v_128 = _mm256_set1_epi16(128);
    let v_zero = _mm256_setzero_si256();
    let v_255 = _mm256_set1_epi16(255);
    let v_54 = _mm256_set1_epi16(54);
    let v_183 = _mm256_set1_epi16(183);
    let v_19 = _mm256_set1_epi16(19);
    let v_inv_ta = _mm256_set1_epi16((255 - ta) as i16);
    let v_tr_ta = _mm256_set1_epi16((tr * ta + 128) as i16);
    let v_tg_ta = _mm256_set1_epi16((tg * ta + 128) as i16);
    let v_tb_ta = _mm256_set1_epi16((tb * ta + 128) as i16);
    let do_con = con != 256;
    let do_tint = ta > 0;

    // Process 8 BGRA pixels per iteration (32 bytes).
    while x + 8 <= w_px {
        let off = x * 4;
        // Load 8 pixels into scalar/SIMD unpack (deinterleave B,G,R into 16-bit lanes).
        let mut b_arr = [0i16; 16];
        let mut g_arr = [0i16; 16];
        let mut r_arr = [0i16; 16];
        for i in 0..8 {
            let p = ptr.add(off + i * 4);
            b_arr[i] = *p as i16;
            g_arr[i] = *p.add(1) as i16;
            r_arr[i] = *p.add(2) as i16;
        }
        let vb0 = _mm256_loadu_si256(b_arr.as_ptr() as *const __m256i);
        let vg0 = _mm256_loadu_si256(g_arr.as_ptr() as *const __m256i);
        let vr0 = _mm256_loadu_si256(r_arr.as_ptr() as *const __m256i);

        // BT.709 integer luma: (54*R + 183*G + 19*B) >> 8
        let luma_sum = _mm256_add_epi16(
            _mm256_add_epi16(_mm256_mullo_epi16(vr0, v_54), _mm256_mullo_epi16(vg0, v_183)),
            _mm256_mullo_epi16(vb0, v_19),
        );
        let vluma = _mm256_srli_epi16(luma_sum, 8);

        // Saturation: luma + (((ch - luma) * sat) >> 8)
        let dr = _mm256_sub_epi16(vr0, vluma);
        let dg = _mm256_sub_epi16(vg0, vluma);
        let db = _mm256_sub_epi16(vb0, vluma);
        let mut vr = _mm256_add_epi16(vluma, _mm256_srai_epi16(_mm256_mullo_epi16(dr, v_sat), 8));
        let mut vg = _mm256_add_epi16(vluma, _mm256_srai_epi16(_mm256_mullo_epi16(dg, v_sat), 8));
        let mut vb = _mm256_add_epi16(vluma, _mm256_srai_epi16(_mm256_mullo_epi16(db, v_sat), 8));

        if do_con {
            vr = _mm256_add_epi16(v_128, _mm256_srai_epi16(_mm256_mullo_epi16(_mm256_sub_epi16(vr, v_128), v_con), 8));
            vg = _mm256_add_epi16(v_128, _mm256_srai_epi16(_mm256_mullo_epi16(_mm256_sub_epi16(vg, v_128), v_con), 8));
            vb = _mm256_add_epi16(v_128, _mm256_srai_epi16(_mm256_mullo_epi16(_mm256_sub_epi16(vb, v_128), v_con), 8));
        }

        vr = _mm256_min_epi16(_mm256_max_epi16(vr, v_zero), v_255);
        vg = _mm256_min_epi16(_mm256_max_epi16(vg, v_zero), v_255);
        vb = _mm256_min_epi16(_mm256_max_epi16(vb, v_zero), v_255);

        if do_tint {
            // (c * inv_ta + tc * ta + 128) >> 8  (ultra-fast exact approx within 1 LSB)
            vr = _mm256_srli_epi16(_mm256_add_epi16(_mm256_mullo_epi16(vr, v_inv_ta), v_tr_ta), 8);
            vg = _mm256_srli_epi16(_mm256_add_epi16(_mm256_mullo_epi16(vg, v_inv_ta), v_tg_ta), 8);
            vb = _mm256_srli_epi16(_mm256_add_epi16(_mm256_mullo_epi16(vb, v_inv_ta), v_tb_ta), 8);
            vr = _mm256_min_epi16(vr, v_255);
            vg = _mm256_min_epi16(vg, v_255);
            vb = _mm256_min_epi16(vb, v_255);
        }

        _mm256_storeu_si256(b_arr.as_mut_ptr() as *mut __m256i, vb);
        _mm256_storeu_si256(g_arr.as_mut_ptr() as *mut __m256i, vg);
        _mm256_storeu_si256(r_arr.as_mut_ptr() as *mut __m256i, vr);
        for i in 0..8 {
            let p = ptr.add(off + i * 4);
            *p = b_arr[i] as u8;
            *p.add(1) = g_arr[i] as u8;
            *p.add(2) = r_arr[i] as u8;
            *p.add(3) = 255;
        }
        x += 8;
    }

    // Scalar tail
    let inv_ta = 255 - ta;
    while x < w_px {
        let p = ptr.add(x * 4);
        let b0 = *p as i32;
        let g0 = *p.add(1) as i32;
        let r0 = *p.add(2) as i32;
        let luma = (54 * r0 + 183 * g0 + 19 * b0) >> 8;
        let mut r = luma + (((r0 - luma) * sat) >> 8);
        let mut g = luma + (((g0 - luma) * sat) >> 8);
        let mut b = luma + (((b0 - luma) * sat) >> 8);
        if do_con {
            r = 128 + (((r - 128) * con) >> 8);
            g = 128 + (((g - 128) * con) >> 8);
            b = 128 + (((b - 128) * con) >> 8);
        }
        r = r.clamp(0, 255);
        g = g.clamp(0, 255);
        b = b.clamp(0, 255);
        if do_tint {
            r = div255_round(r * inv_ta + tr * ta);
            g = div255_round(g * inv_ta + tg * ta);
            b = div255_round(b * inv_ta + tb * ta);
        }
        *p = clamp_u8(b);
        *p.add(1) = clamp_u8(g);
        *p.add(2) = clamp_u8(r);
        *p.add(3) = 255;
        x += 1;
    }
}

/// Applies optical blur + O(perimeter) curved-lens edge refraction + vibrancy + veil in-place.
#[no_mangle]
pub extern "C" fn xg_liquid_glass_process_rgba(
    rgba: *mut u8,
    width: i32,
    height: i32,
    stride_bytes: i32,
    blur_radius: i32,
    blur_passes: i32,
    sat_q8: i32,
    contrast_q8: i32,
    tint_argb: u32,
    refract_px: i32,
) -> bool {
    if rgba.is_null() || width <= 2 || height <= 2 || stride_bytes < width * 4 {
        return false;
    }

    // Stage 1: Fast multi-pass AVX2 optical blur.
    if blur_radius > 0 && blur_passes > 0 {
        let r = blur_radius.clamp(1, 36);
        let p = blur_passes.clamp(1, 3);
        if !xg_box_blur_rgba(rgba, width, height, stride_bytes, r, p) {
            return false;
        }
    }

    let w = width as usize;
    let h = height as usize;
    let stride = stride_bytes as usize;
    let total = match stride.checked_mul(h) {
        Some(v) => v,
        None => return false,
    };
    let data = unsafe { slice::from_raw_parts_mut(rgba, total) };

    // Stage 2: Fast O(perimeter) curved-lens refraction (ONLY touches outer edge band!).
    let refr = refract_px.clamp(0, 4) as usize;
    if refr > 0 && w >= 12 && h >= 12 {
        let edge_band = (h.min(w) / 5).clamp(2, 8);
        let compact_len = w * h * 4;
        GLASS_EDGE_TMP.with(|cell| {
            let mut tmp = cell.borrow_mut();
            if tmp.len() < compact_len {
                tmp.resize(compact_len, 0);
            }
            // Copy only the rows needed (top strip + bottom strip + left/right border strips).
            for y in 0..h {
                let is_tb = y < edge_band + refr || y + edge_band + refr >= h;
                let s = &data[y * stride..y * stride + w * 4];
                let d = &mut tmp[y * w * 4..(y + 1) * w * 4];
                if is_tb {
                    d.copy_from_slice(s);
                } else {
                    let side = (edge_band + refr + 1).min(w);
                    d[..side * 4].copy_from_slice(&s[..side * 4]);
                    let r_start = w - side;
                    d[r_start * 4..].copy_from_slice(&s[r_start * 4..]);
                }
            }

            let eb = edge_band as i32;
            let eb2 = (eb * eb).max(1);
            let cx = (w as i32) / 2;
            let cy = (h as i32) / 2;
            let max_x = (w - 1) as i32;
            let max_y = (h - 1) as i32;
            let r_i32 = refr as i32;

            for y in 0..h {
                let yi = y as i32;
                let dy_edge = yi.min(max_y - yi);
                let in_tb = dy_edge < eb;
                let drow = &mut data[y * stride..y * stride + w * 4];

                let mut apply_px = |x: usize| {
                    let xi = x as i32;
                    let dx_edge = xi.min(max_x - xi);
                    let dist = dx_edge.min(dy_edge);
                    let inv = eb - dist;
                    let strength = (inv * inv * r_i32) / eb2;
                    if strength == 0 {
                        return;
                    }
                    let sx = if dx_edge < eb {
                        if xi < cx { (xi + strength).min(max_x) } else { (xi - strength).max(0) }
                    } else {
                        xi
                    } as usize;
                    let sy = if dy_edge < eb {
                        if yi < cy { (yi + strength).min(max_y) } else { (yi - strength).max(0) }
                    } else {
                        yi
                    } as usize;
                    let src_off = (sy * w + sx) * 4;
                    let dst_off = x * 4;
                    let sx_r = (sx + 1).min(w - 1);
                    let sx_b = sx.saturating_sub(1);
                    drow[dst_off] = tmp[(sy * w + sx_b) * 4];
                    drow[dst_off + 1] = tmp[src_off + 1];
                    drow[dst_off + 2] = tmp[(sy * w + sx_r) * 4 + 2];
                    drow[dst_off + 3] = 255;
                };

                if in_tb {
                    for x in 0..w {
                        apply_px(x);
                    }
                } else {
                    let side = edge_band.min(w);
                    for x in 0..side {
                        apply_px(x);
                    }
                    for x in (w - side)..w {
                        apply_px(x);
                    }
                }
            }

            if tmp.capacity() > 256 * 1024 {
                tmp.clear();
                tmp.shrink_to_fit();
            }
        });
    }

    // Stage 3: Division-free Vibrancy saturation + micro-contrast + translucent glass veil.
    let sat = sat_q8.clamp(128, 512);
    let con = contrast_q8.clamp(200, 340);
    let ta = ((tint_argb >> 24) & 0xFF) as i32;
    let tr = ((tint_argb >> 16) & 0xFF) as i32;
    let tg = ((tint_argb >> 8) & 0xFF) as i32;
    let tb = (tint_argb & 0xFF) as i32;

    if sat == 256 && con == 256 && ta == 0 {
        return true;
    }

    #[cfg(target_arch = "x86_64")]
    let use_avx2 = is_x86_feature_detected!("avx2");
    #[cfg(not(target_arch = "x86_64"))]
    let use_avx2 = false;

    if use_avx2 {
        #[cfg(target_arch = "x86_64")]
        {
            for y in 0..h {
                let row = &mut data[y * stride..y * stride + w * 4];
                unsafe {
                    vibrancy_row_avx2(row, sat, con, ta, tr, tg, tb);
                }
            }
            return true;
        }
    }

    let inv_ta = 255 - ta;
    for y in 0..h {
        let row = &mut data[y * stride..y * stride + w * 4];
        for px in row.chunks_exact_mut(4) {
            let b0 = px[0] as i32;
            let g0 = px[1] as i32;
            let r0 = px[2] as i32;

            let luma = (54 * r0 + 183 * g0 + 19 * b0) >> 8;
            let mut r = luma + (((r0 - luma) * sat) >> 8);
            let mut g = luma + (((g0 - luma) * sat) >> 8);
            let mut b = luma + (((b0 - luma) * sat) >> 8);

            if con != 256 {
                r = 128 + (((r - 128) * con) >> 8);
                g = 128 + (((g - 128) * con) >> 8);
                b = 128 + (((b - 128) * con) >> 8);
            }

            r = r.clamp(0, 255);
            g = g.clamp(0, 255);
            b = b.clamp(0, 255);

            if ta > 0 {
                r = div255_round(r * inv_ta + tr * ta);
                g = div255_round(g * inv_ta + tg * ta);
                b = div255_round(b * inv_ta + tb * ta);
            }

            px[0] = clamp_u8(b);
            px[1] = clamp_u8(g);
            px[2] = clamp_u8(r);
            px[3] = 255;
        }
    }
    true
}

/// Extracts a dominant vibrant accent color (0xFFRRGGBB) from an ARGB32/BGRA image
/// using a fast 36-bin hue histogram weighted by chroma saturation.
/// Returns 0 if image is monochrome / invalid.
#[no_mangle]
pub extern "C" fn xg_extract_dominant_accent_argb32(
    rgba: *const u8,
    width: i32,
    height: i32,
    stride_bytes: i32,
) -> u32 {
    if rgba.is_null() || width <= 0 || height <= 0 || stride_bytes < width * 4 {
        return 0;
    }
    let w = width as usize;
    let h = height as usize;
    let stride = stride_bytes as usize;
    let data = unsafe { slice::from_raw_parts(rgba, stride * h) };

    let step_x = (w / 32).max(1);
    let step_y = (h / 32).max(1);

    let mut bin_w = [0u64; 36];
    let mut bin_r = [0u64; 36];
    let mut bin_g = [0u64; 36];
    let mut bin_b = [0u64; 36];

    let mut y = 0;
    while y < h {
        let row = &data[y * stride..y * stride + w * 4];
        let mut x = 0;
        while x < w {
            let o = x * 4;
            let b = row[o] as i32;
            let g = row[o + 1] as i32;
            let r = row[o + 2] as i32;
            let a = row[o + 3] as i32;
            if a >= 64 {
                let mx = r.max(g).max(b);
                let mn = r.min(g).min(b);
                let delta = mx - mn;
                // Skip near-black, near-white, and grey pixels.
                if delta >= 22 && mx >= 38 && mn <= 232 {
                    let hue_deg = if mx == r {
                        ((60 * (g - b)) / delta + 360) % 360
                    } else if mx == g {
                        (60 * (b - r)) / delta + 120
                    } else {
                        (60 * (r - g)) / delta + 240
                    };
                    let bin = ((hue_deg.clamp(0, 359)) / 10) as usize;
                    // Favor rich mid-to-bright saturated tones.
                    let luma_bonus = if mx > 90 && mn < 190 { 2u64 } else { 1u64 };
                    let weight = (delta as u64) * (delta as u64) * luma_bonus;
                    bin_w[bin] += weight;
                    bin_r[bin] += (r as u64) * weight;
                    bin_g[bin] += (g as u64) * weight;
                    bin_b[bin] += (b as u64) * weight;
                }
            }
            x += step_x;
        }
        y += step_y;
    }

    let mut best_bin = 0usize;
    let mut best_w = 0u64;
    for i in 0..36 {
        // Combine with immediate neighbors for smooth peak picking.
        let prev = if i == 0 { 35 } else { i - 1 };
        let next = if i == 35 { 0 } else { i + 1 };
        let score = bin_w[i] * 2 + bin_w[prev] + bin_w[next];
        if score > best_w {
            best_w = score;
            best_bin = i;
        }
    }

    if best_w == 0 || bin_w[best_bin] == 0 {
        return 0;
    }
    let wsum = bin_w[best_bin];
    let r = ((bin_r[best_bin] / wsum) as u32).clamp(0, 255);
    let g = ((bin_g[best_bin] / wsum) as u32).clamp(0, 255);
    let b = ((bin_b[best_bin] / wsum) as u32).clamp(0, 255);
    0xFF00_0000 | (r << 16) | (g << 8) | b
}

/// Fast alpha-weighted average color sampler for custom quote/bubble backgrounds.
#[no_mangle]
pub extern "C" fn xg_sample_average_argb32(
    rgba: *const u8,
    width: i32,
    height: i32,
    stride_bytes: i32,
) -> u32 {
    if rgba.is_null() || width <= 0 || height <= 0 || stride_bytes < width * 4 {
        return 0xFF18_181E;
    }
    let w = width as usize;
    let h = height as usize;
    let stride = stride_bytes as usize;
    let data = unsafe { slice::from_raw_parts(rgba, stride * h) };
    let step_x = (w / 24).max(1);
    let step_y = (h / 24).max(1);
    let mut sr = 0u64;
    let mut sg = 0u64;
    let mut sb = 0u64;
    let mut sw = 0u64;
    let mut y = 0;
    while y < h {
        let row = &data[y * stride..y * stride + w * 4];
        let mut x = 0;
        while x < w {
            let o = x * 4;
            let a = row[o + 3] as u64;
            if a > 12 {
                sb += row[o] as u64 * a;
                sg += row[o + 1] as u64 * a;
                sr += row[o + 2] as u64 * a;
                sw += a;
            }
            x += step_x;
        }
        y += step_y;
    }
    if sw == 0 {
        return 0xFF18_181E;
    }
    let r = ((sr / sw) as u32).min(255);
    let g = ((sg / sw) as u32).min(255);
    let b = ((sb / sw) as u32).min(255);
    0xFF00_0000 | (r << 16) | (g << 8) | b
}

#[inline]
fn rgb_to_hsl(r8: u8, g8: u8, b8: u8) -> (f32, f32, f32) {
    let r = r8 as f32 / 255.0;
    let g = g8 as f32 / 255.0;
    let b = b8 as f32 / 255.0;
    let mx = r.max(g).max(b);
    let mn = r.min(g).min(b);
    let l = 0.5 * (mx + mn);
    let d = mx - mn;
    if d < 1e-5 {
        return (-1.0, 0.0, l);
    }
    let s = if l > 0.5 { d / (2.0 - mx - mn) } else { d / (mx + mn) };
    let mut h = if (mx - r).abs() < 1e-6 {
        (g - b) / d + if g < b { 6.0 } else { 0.0 }
    } else if (mx - g).abs() < 1e-6 {
        (b - r) / d + 2.0
    } else {
        (r - g) / d + 4.0
    };
    h *= 60.0;
    (h, s, l)
}

#[inline]
fn hsl_to_argb(h: f32, s: f32, l: f32) -> u32 {
    let s = s.clamp(0.0, 1.0);
    let l = l.clamp(0.0, 1.0);
    let (r, g, b) = if s <= 1e-5 || h < 0.0 {
        (l, l, l)
    } else {
        let q = if l < 0.5 { l * (1.0 + s) } else { l + s - l * s };
        let p = 2.0 * l - q;
        let hk = (h.rem_euclid(360.0)) / 360.0;
        let hue2rgb = |mut t: f32| -> f32 {
            if t < 0.0 { t += 1.0; }
            if t > 1.0 { t -= 1.0; }
            if t < 1.0 / 6.0 { return p + (q - p) * 6.0 * t; }
            if t < 0.5 { return q; }
            if t < 2.0 / 3.0 { return p + (q - p) * (2.0 / 3.0 - t) * 6.0; }
            p
        };
        (hue2rgb(hk + 1.0 / 3.0), hue2rgb(hk), hue2rgb(hk - 1.0 / 3.0))
    };
    let r8 = (r * 255.0 + 0.5).clamp(0.0, 255.0) as u32;
    let g8 = (g * 255.0 + 0.5).clamp(0.0, 255.0) as u32;
    let b8 = (b * 255.0 + 0.5).clamp(0.0, 255.0) as u32;
    0xFF00_0000 | (r8 << 16) | (g8 << 8) | b8
}

/// Computes the 5-color Liquid Glass accent palette in Rust:
/// `out_5_argb` = [primary, bright, deep, hover, contrast_fg].
#[no_mangle]
pub extern "C" fn xg_build_accent_palette(base_argb: u32, out_5_argb: *mut u32) -> bool {
    if out_5_argb.is_null() {
        return false;
    }
    let base = if (base_argb >> 24) == 0 {
        0xFFD6_2240u32
    } else {
        0xFF00_0000u32 | (base_argb & 0x00FF_FFFFu32)
    };
    let r = ((base >> 16) & 0xFF) as u8;
    let g = ((base >> 8) & 0xFF) as u8;
    let b = (base & 0xFF) as u8;

    let (h, s, l) = rgb_to_hsl(r, g, b);
    let achromatic = h < 0.0 || s < (10.0 / 255.0);
    let safe_h = if achromatic { 0.0 } else { h };
    let safe_s = if achromatic { 0.0 } else { s };

    let bright = hsl_to_argb(
        safe_h,
        if achromatic { 0.0 } else { (safe_s + 26.0 / 255.0).min(1.0) },
        (l + 44.0 / 255.0).min(216.0 / 255.0),
    );
    let hover = hsl_to_argb(
        safe_h,
        if achromatic { 0.0 } else { (safe_s + 16.0 / 255.0).min(1.0) },
        (l + 20.0 / 255.0).min(196.0 / 255.0),
    );
    let deep = hsl_to_argb(
        safe_h,
        if achromatic { 0.0 } else { (safe_s + 12.0 / 255.0).min(1.0) },
        (l - 56.0 / 255.0).max(36.0 / 255.0),
    );
    let luma = (0.299 * (r as f32) + 0.587 * (g as f32) + 0.114 * (b as f32)) / 255.0;
    let contrast_fg = if luma > 0.67 { 0xFF0C_0C12u32 } else { 0xFFFF_FFFFu32 };

    let out = unsafe { slice::from_raw_parts_mut(out_5_argb, 5) };
    out[0] = base;
    out[1] = bright;
    out[2] = deep;
    out[3] = hover;
    out[4] = contrast_fg;
    true
}

/// Computes smooth harmonic equalizer bar heights (0..255) in Rust for the
/// Liquid Glass 2.0 Dynamic Island player pill.
#[no_mangle]
pub extern "C" fn xg_dynamic_island_eq_bars(
    time_ms: u64,
    playing: bool,
    bar_count: i32,
    out_heights: *mut u8,
) {
    if out_heights.is_null() || bar_count <= 0 || bar_count > 16 {
        return;
    }
    let n = bar_count as usize;
    let out = unsafe { slice::from_raw_parts_mut(out_heights, n) };
    if !playing {
        for h in out.iter_mut() {
            *h = 46;
        }
        return;
    }
    let t = (time_ms as f32) * 0.0062;
    const FREQS: [f32; 4] = [1.0, 1.47, 1.93, 1.21];
    const PHASES: [f32; 4] = [0.0, 1.65, 3.10, 4.75];
    for i in 0..n {
        let f = FREQS[i & 3];
        let ph = PHASES[i & 3] + (i as f32) * 0.65;
        let w1 = (t * f + ph).sin();
        let w2 = (t * (f * 1.73) - ph * 0.6).cos();
        let norm = (0.52 + 0.34 * w1 + 0.18 * w2).clamp(0.16, 1.0);
        out[i] = (norm * 255.0) as u8;
    }
}
