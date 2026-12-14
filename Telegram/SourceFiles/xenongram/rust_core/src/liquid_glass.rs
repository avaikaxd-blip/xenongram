/// True Optical Apple Liquid Glass Compositor in Rust (v0.4).
/// Performs in one cache-hot pipeline:
///   1) Multi-pass AVX2 Gaussian-approximating blur (via simd_blur)
///   2) Vibrancy chroma saturation boost + subtle micro-contrast lift (prevents muddy grey glass!)
///   3) Subtle optical curved-lens perimeter refraction along pill edges (real glass bend)
///   4) Adaptive frosted tint veil blending (Dark Obsidian / Crystal Light)
use crate::simd_blur::xg_box_blur_rgba;
use std::cell::RefCell;
use std::slice;

thread_local! {
    static GLASS_REFRACT_TMP: RefCell<Vec<u8>> = const { RefCell::new(Vec::new()) };
}

pub fn release_glass_scratch() {
    GLASS_REFRACT_TMP.with(|c| {
        let mut v = c.borrow_mut();
        v.clear();
        v.shrink_to_fit();
    });
}

#[inline(always)]
fn clamp_u8(v: i32) -> u8 {
    v.clamp(0, 255) as u8
}

/// Applies optical vibrancy saturation + micro-contrast + translucent glass tinting in-place.
/// `sat_q8`: 256 = 1.0x saturation, 358 = 1.40x Apple Vibrancy saturation.
/// `contrast_q8`: 256 = 1.0x contrast, 272 = 1.06x gentle crystal clarity.
/// `tint_bgra`: target veil color as 0xAARRGGBB (alpha controls veil blend weight 0..255).
/// `refract_px`: subtle curved-lens edge displacement in pixels (0..4).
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

    // Stage 1: Real silky multi-pass AVX2 optical blur.
    if blur_radius > 0 && blur_passes > 0 {
        let r = blur_radius.clamp(1, 48);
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

    // Stage 2: Subtle optical edge-lens refraction (bends edge band outward like curved crystal glass).
    let refr = refract_px.clamp(0, 4) as usize;
    if refr > 0 && w >= 12 && h >= 12 {
        let compact_len = w * h * 4;
        GLASS_REFRACT_TMP.with(|cell| {
            let mut tmp = cell.borrow_mut();
            if tmp.len() < compact_len {
                tmp.resize(compact_len, 0);
            }
            for y in 0..h {
                let s = &data[y * stride..y * stride + w * 4];
                let d = &mut tmp[y * w * 4..(y + 1) * w * 4];
                d.copy_from_slice(s);
            }
            let edge_band = (h.min(w) / 4).clamp(3, 14) as i32;
            let cx = (w as i32) / 2;
            let cy = (h as i32) / 2;
            let max_x = (w - 1) as i32;
            let max_y = (h - 1) as i32;
            let r_i32 = refr as i32;

            for y in 0..h {
                let yi = y as i32;
                let dy_edge = yi.min(max_y - yi);
                let drow = &mut data[y * stride..y * stride + w * 4];
                for x in 0..w {
                    let xi = x as i32;
                    let dx_edge = xi.min(max_x - xi);
                    let dist = dx_edge.min(dy_edge);
                    if dist >= edge_band {
                        continue;
                    }
                    // Smooth quadratic lens bend near border (0 at inner edge -> refr at rim).
                    let inv = edge_band - dist;
                    let strength = (inv * inv * r_i32) / (edge_band * edge_band).max(1);
                    if strength == 0 {
                        continue;
                    }
                    let sx = if dx_edge < edge_band {
                        if xi < cx { (xi + strength).min(max_x) } else { (xi - strength).max(0) }
                    } else {
                        xi
                    } as usize;
                    let sy = if dy_edge < edge_band {
                        if yi < cy { (yi + strength).min(max_y) } else { (yi - strength).max(0) }
                    } else {
                        yi
                    } as usize;
                    let src_off = (sy * w + sx) * 4;
                    let dst_off = x * 4;
                    // Subtle 1px RGB chromatic lens micro-dispersion on horizontal rim for authentic crystal feel.
                    let sx_r = (sx + 1).min(w - 1);
                    let sx_b = sx.saturating_sub(1);
                    drow[dst_off] = tmp[(sy * w + sx_b) * 4];
                    drow[dst_off + 1] = tmp[src_off + 1];
                    drow[dst_off + 2] = tmp[(sy * w + sx_r) * 4 + 2];
                    drow[dst_off + 3] = 255;
                }
            }
            if tmp.capacity() > 512 * 1024 {
                tmp.clear();
                tmp.shrink_to_fit();
            }
        });
    }

    // Stage 3: Optical Vibrancy saturation + micro-contrast + translucent glass tinting.
    let sat = sat_q8.clamp(128, 512);
    let con = contrast_q8.clamp(200, 340);
    let ta = ((tint_argb >> 24) & 0xFF) as i32;
    let tr = ((tint_argb >> 16) & 0xFF) as i32;
    let tg = ((tint_argb >> 8) & 0xFF) as i32;
    let tb = (tint_argb & 0xFF) as i32;
    let inv_ta = 255 - ta;

    for y in 0..h {
        let row = &mut data[y * stride..y * stride + w * 4];
        for px in row.chunks_exact_mut(4) {
            let b0 = px[0] as i32;
            let g0 = px[1] as i32;
            let r0 = px[2] as i32;

            // BT.709 integer luma (Q8 sum = 256: R=54, G=183, B=19)
            let luma = (54 * r0 + 183 * g0 + 19 * b0) >> 8;

            // Vibrancy saturation boost around luma
            let mut r = luma + (((r0 - luma) * sat) >> 8);
            let mut g = luma + (((g0 - luma) * sat) >> 8);
            let mut b = luma + (((b0 - luma) * sat) >> 8);

            // Gentle crystal micro-contrast around midpoint 128
            if con != 256 {
                r = 128 + (((r - 128) * con) >> 8);
                g = 128 + (((g - 128) * con) >> 8);
                b = 128 + (((b - 128) * con) >> 8);
            }

            r = r.clamp(0, 255);
            g = g.clamp(0, 255);
            b = b.clamp(0, 255);

            // Adaptive translucent glass veil blend
            if ta > 0 {
                r = (r * inv_ta + tr * ta + 127) / 255;
                g = (g * inv_ta + tg * ta + 127) / 255;
                b = (b * inv_ta + tb * ta + 127) / 255;
            }

            px[0] = clamp_u8(b);
            px[1] = clamp_u8(g);
            px[2] = clamp_u8(r);
            px[3] = 255;
        }
    }
    true
}
