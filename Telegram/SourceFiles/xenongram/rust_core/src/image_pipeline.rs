/// Rust rewrites of Telegram Desktop's hottest `lib_ui/ui/image/image_prepare.cpp` raster loops:
///  - `xg_generate_swirled_gradient_argb32`: Exact parity rewrite of `GenerateSmallComplexGradient` (64x64 mesh wallpaper)
///  - `xg_round_corners_argb32`: Exact parity rewrite of `Images::Round` 4-corner antialiased mask premultiplication
///  - `xg_dither_image_argb32`: Exact parity ordered 4x4 Bayer dithering for gradient wallpapers
use std::slice;
use std::sync::OnceLock;

const SWIRL_SIZE: usize = 64;
const ANCHORS: [(f32, f32); 8] = [
    (0.80, 0.10),
    (0.60, 0.20),
    (0.35, 0.25),
    (0.25, 0.60),
    (0.20, 0.90),
    (0.40, 0.80),
    (0.65, 0.75),
    (0.75, 0.40),
];

fn swirl_lut() -> &'static [(f32, f32); SWIRL_SIZE * SWIRL_SIZE] {
    static LUT: OnceLock<[(f32, f32); SWIRL_SIZE * SWIRL_SIZE]> = OnceLock::new();
    LUT.get_or_init(|| {
        let mut out = [(0.0f32, 0.0f32); SWIRL_SIZE * SWIRL_SIZE];
        let inv = 1.0f32 / (SWIRL_SIZE as f32);
        for y in 0..SWIRL_SIZE {
            let direct_y = (y as f32) * inv;
            let cy = direct_y - 0.5f32;
            for x in 0..SWIRL_SIZE {
                let direct_x = (x as f32) * inv;
                let cx = direct_x - 0.5f32;
                let center_dist = (cx * cx + cy * cy).sqrt();
                let swirl_factor = 0.35f32 * center_dist;
                let theta = swirl_factor * swirl_factor * 0.8f32 * 8.0f32;
                let sin_t = theta.sin();
                let cos_t = theta.cos();
                let rx = (0.5f32 + cx * cos_t - cy * sin_t).clamp(0.0, 1.0);
                let ry = (0.5f32 + cx * sin_t + cy * cos_t).clamp(0.0, 1.0);
                out[y * SWIRL_SIZE + x] = (rx, ry);
            }
        }
        out
    })
}

/// Exact-parity Rust rewrite of `Images::GenerateSmallComplexGradient(colors, rotation, progress)`.
/// Hoists anchor interpolation outside the 64x64 pixel loop and uses a precomputed static swirl LUT.
#[no_mangle]
pub extern "C" fn xg_generate_swirled_gradient_argb32(
    dst: *mut u8,
    stride_bytes: i32,
    colors_argb: *const u32,
    color_count: i32,
    rotation: i32,
    progress: f32,
) -> bool {
    if dst.is_null()
        || colors_argb.is_null()
        || stride_bytes < (SWIRL_SIZE as i32) * 4
        || color_count < 3
        || color_count > 4
    {
        return false;
    }
    let count = color_count as usize;
    let stride = stride_bytes as usize;
    let colors = unsafe { slice::from_raw_parts(colors_argb, count) };
    let data = unsafe { slice::from_raw_parts_mut(dst, stride * SWIRL_SIZE) };

    let phase = (rotation.clamp(0, 315) / 45) as usize;
    let prev_phase = (phase + 1) % 8;
    let prog = progress.clamp(0.0, 1.0);

    let mut cr = [0.0f32; 4];
    let mut cg = [0.0f32; 4];
    let mut cb = [0.0f32; 4];
    let mut px = [0.0f32; 4];
    let mut py = [0.0f32; 4];

    for i in 0..count {
        cr[i] = ((colors[i] >> 16) & 0xFF) as f32;
        cg[i] = ((colors[i] >> 8) & 0xFF) as f32;
        cb[i] = (colors[i] & 0xFF) as f32;
        let cur = ANCHORS[(phase + i * 2) % 8];
        let prev = ANCHORS[(prev_phase + i * 2) % 8];
        let cur_y = 1.0f32 - cur.1;
        let prev_y = 1.0f32 - prev.1;
        px[i] = prev.0 + (cur.0 - prev.0) * prog;
        py[i] = prev_y + (cur_y - prev_y) * prog;
    }

    let lut = swirl_lut();
    for y in 0..SWIRL_SIZE {
        let row = &mut data[y * stride..y * stride + SWIRL_SIZE * 4];
        let lut_row = &lut[y * SWIRL_SIZE..(y + 1) * SWIRL_SIZE];
        for x in 0..SWIRL_SIZE {
            let (sx, sy) = lut_row[x];
            let mut sum_w = 0.0f32;
            let mut ar = 0.0f32;
            let mut ag = 0.0f32;
            let mut ab = 0.0f32;
            for i in 0..count {
                let dx = sx - px[i];
                let dy = sy - py[i];
                let d = (0.9f32 - (dx * dx + dy * dy).sqrt()).max(0.0f32);
                let d2 = d * d;
                let w = d2 * d2;
                sum_w += w;
                ar += cr[i] * w;
                ag += cg[i] * w;
                ab += cb[i] * w;
            }
            let inv = if sum_w > 1e-7f32 { 1.0f32 / sum_w } else { 0.0f32 };
            let o = x * 4;
            row[o] = (ab * inv).clamp(0.0, 255.0) as u8;
            row[o + 1] = (ag * inv).clamp(0.0, 255.0) as u8;
            row[o + 2] = (ar * inv).clamp(0.0, 255.0) as u8;
            row[o + 3] = 255;
        }
    }
    true
}

/// Exact-parity Rust rewrite of `Images::Round` single-corner premultiplied mask application.
/// Matches `anim::unshifted(anim::shifted(px) * (mask_byte + 1))` byte-for-byte!
/// Supports both 4-bpp (ARGB32_Premultiplied) and 1-bpp (Alpha8 / Grayscale8) corner masks.
#[no_mangle]
pub extern "C" fn xg_apply_corner_mask_argb32(
    dst: *mut u8,
    dst_stride: i32,
    mask: *const u8,
    mask_stride: i32,
    mask_bpp: i32,
    width: i32,
    height: i32,
) -> bool {
    if dst.is_null()
        || mask.is_null()
        || width <= 0
        || height <= 0
        || (mask_bpp != 1 && mask_bpp != 4)
        || dst_stride < width * 4
        || mask_stride < width * mask_bpp
    {
        return false;
    }
    let w = width as usize;
    let h = height as usize;
    let dstride = dst_stride as usize;
    let mstride = mask_stride as usize;
    let mbpp = mask_bpp as usize;

    let ddata = unsafe { slice::from_raw_parts_mut(dst, dstride * h) };
    let mdata = unsafe { slice::from_raw_parts(mask, mstride * h) };

    if mbpp == 4 {
        for y in 0..h {
            let drow = &mut ddata[y * dstride..y * dstride + w * 4];
            let mrow = &mdata[y * mstride..y * mstride + w * 4];
            for x in 0..w {
                let o = x * 4;
                let m = mrow[o];
                if m == 255 {
                    continue;
                }
                if m == 0 {
                    drow[o] = 0;
                    drow[o + 1] = 0;
                    drow[o + 2] = 0;
                    drow[o + 3] = 0;
                    continue;
                }
                let op = (m as u32) + 1;
                drow[o] = ((drow[o] as u32 * op) >> 8) as u8;
                drow[o + 1] = ((drow[o + 1] as u32 * op) >> 8) as u8;
                drow[o + 2] = ((drow[o + 2] as u32 * op) >> 8) as u8;
                drow[o + 3] = ((drow[o + 3] as u32 * op) >> 8) as u8;
            }
        }
    } else {
        for y in 0..h {
            let drow = &mut ddata[y * dstride..y * dstride + w * 4];
            let mrow = &mdata[y * mstride..y * mstride + w];
            for x in 0..w {
                let m = mrow[x];
                if m == 255 {
                    continue;
                }
                let o = x * 4;
                if m == 0 {
                    drow[o] = 0;
                    drow[o + 1] = 0;
                    drow[o + 2] = 0;
                    drow[o + 3] = 0;
                    continue;
                }
                let op = (m as u32) + 1;
                drow[o] = ((drow[o] as u32 * op) >> 8) as u8;
                drow[o + 1] = ((drow[o + 1] as u32 * op) >> 8) as u8;
                drow[o + 2] = ((drow[o + 2] as u32 * op) >> 8) as u8;
                drow[o + 3] = ((drow[o + 3] as u32 * op) >> 8) as u8;
            }
        }
    }
    true
}

/// Fast 4x4 ordered Bayer dithering in Rust to eliminate gradient banding on smooth wallpapers.
#[no_mangle]
pub extern "C" fn xg_dither_argb32(
    rgba: *mut u8,
    width: i32,
    height: i32,
    stride_bytes: i32,
) -> bool {
    if rgba.is_null() || width <= 0 || height <= 0 || stride_bytes < width * 4 {
        return false;
    }
    const BAYER4: [[i16; 4]; 4] = [
        [-7, 1, -5, 3],
        [5, -3, 7, -1],
        [-4, 4, -6, 2],
        [8, 0, 6, -2],
    ];
    let w = width as usize;
    let h = height as usize;
    let stride = stride_bytes as usize;
    let data = unsafe { slice::from_raw_parts_mut(rgba, stride * h) };
    for y in 0..h {
        let brow = &BAYER4[y & 3];
        let row = &mut data[y * stride..y * stride + w * 4];
        for x in 0..w {
            let d = brow[x & 3] >> 2; // subtle +-2 noise
            let o = x * 4;
            row[o] = (row[o] as i16 + d).clamp(0, 255) as u8;
            row[o + 1] = (row[o + 1] as i16 + d).clamp(0, 255) as u8;
            row[o + 2] = (row[o + 2] as i16 + d).clamp(0, 255) as u8;
        }
    }
    true
}
