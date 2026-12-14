/// Pure Rust Lottie/TGS Numeric & Color Pipeline Helpers for Emoji Studio (`xenongram_lottie_editor.cpp`).
use std::slice;

#[no_mangle]
pub extern "C" fn xg_lottie_is_gzip(data: *const u8, len: usize) -> bool {
    if data.is_null() || len < 2 {
        return false;
    }
    let b = unsafe { slice::from_raw_parts(data, 2) };
    b[0] == 0x1F && b[1] == 0x8B
}

#[no_mangle]
pub extern "C" fn xg_lottie_round3(v: f64) -> f64 {
    if !v.is_finite() {
        return 0.0;
    }
    let r = (v * 1000.0).round() / 1000.0;
    if r == 0.0 { 0.0 } else { r }
}

/// Converts 0xAARRGGBB into Lottie normalized RGB [0..1] rounded to 3 decimal places.
#[no_mangle]
pub extern "C" fn xg_lottie_argb_to_norm_rgb(argb: u32, out_rgb3: *mut f64) -> bool {
    if out_rgb3.is_null() {
        return false;
    }
    let r = (((argb >> 16) & 0xFF) as f64) / 255.0;
    let g = (((argb >> 8) & 0xFF) as f64) / 255.0;
    let b = ((argb & 0xFF) as f64) / 255.0;
    let out = unsafe { slice::from_raw_parts_mut(out_rgb3, 3) };
    out[0] = xg_lottie_round3(r);
    out[1] = xg_lottie_round3(g);
    out[2] = xg_lottie_round3(b);
    true
}

/// Converts Lottie color components (either 0..1 or 0..255 export quirk) to 0xFFRRGGBB.
#[no_mangle]
pub extern "C" fn xg_lottie_norm_rgb_to_argb(mut r: f64, mut g: f64, mut b: f64) -> u32 {
    if !r.is_finite() { r = 0.0; }
    if !g.is_finite() { g = 0.0; }
    if !b.is_finite() { b = 0.0; }
    if r > 1.001 || g > 1.001 || b > 1.001 {
        r /= 255.0;
        g /= 255.0;
        b /= 255.0;
    }
    let r8 = (r.clamp(0.0, 1.0) * 255.0 + 0.5) as u32;
    let g8 = (g.clamp(0.0, 1.0) * 255.0 + 0.5) as u32;
    let b8 = (b.clamp(0.0, 1.0) * 255.0 + 0.5) as u32;
    0xFF00_0000 | (r8 << 16) | (g8 << 8) | b8
}

/// Shifts or multiplies an array of Lottie keyframe float values in-place with 3-decimal rounding.
#[no_mangle]
pub extern "C" fn xg_lottie_transform_vec_f64(
    vals: *mut f64,
    count: usize,
    idx: usize,
    delta: f64,
    multiply: bool,
) -> bool {
    if vals.is_null() || idx >= count || !delta.is_finite() {
        return false;
    }
    let s = unsafe { slice::from_raw_parts_mut(vals, count) };
    let v = s[idx];
    let next = if multiply { v * delta } else { v + delta };
    s[idx] = xg_lottie_round3(next);
    true
}
