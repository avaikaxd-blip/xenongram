/// Pure Rust scanline flood fill (exact parity replacement for `FloodFillImage` in `xenongram_paint_box.cpp`).
/// Zero Qt allocations, flat Vec queue, fast division-free unpremultiply LUT.
use std::slice;

const fn build_unpremul_lut() -> [u32; 256] {
    let mut lut = [0u32; 256];
    let mut a = 1usize;
    while a < 256 {
        lut[a] = ((255u64 * 65536u64 + (a as u64 / 2)) / a as u64) as u32;
        a += 1;
    }
    lut
}
static UNPREMUL: [u32; 256] = build_unpremul_lut();

#[inline(always)]
fn unpremul_argb(px: u32) -> (i32, i32, i32, i32) {
    let a = ((px >> 24) & 0xFF) as usize;
    if a == 255 {
        return (
            ((px >> 16) & 0xFF) as i32,
            ((px >> 8) & 0xFF) as i32,
            (px & 0xFF) as i32,
            255,
        );
    }
    if a == 0 {
        return (0, 0, 0, 0);
    }
    let recip = UNPREMUL[a];
    let r = ((((px >> 16) & 0xFF) * recip + 32768) >> 16).min(255) as i32;
    let g = ((((px >> 8) & 0xFF) * recip + 32768) >> 16).min(255) as i32;
    let b = (((px & 0xFF) * recip + 32768) >> 16).min(255) as i32;
    (r, g, b, a as i32)
}

/// Returns: -1 on invalid args, 0 if unchanged, 1 if pixels were modified.
#[no_mangle]
pub extern "C" fn xg_paint_flood_fill_argb32(
    bits: *mut u8,
    width: i32,
    height: i32,
    stride_bytes: i32,
    seed_x: i32,
    seed_y: i32,
    repl_premul_argb: u32,
    tolerance: i32,
) -> i32 {
    if bits.is_null()
        || width <= 0
        || height <= 0
        || stride_bytes < width * 4
        || seed_x < 0
        || seed_x >= width
        || seed_y < 0
        || seed_y >= height
    {
        return -1;
    }
    let w = width as usize;
    let h = height as usize;
    let stride = stride_bytes as usize;
    let data = unsafe { slice::from_raw_parts_mut(bits, stride * h) };

    #[inline(always)]
    fn get_px(data: &[u8], stride: usize, x: usize, y: usize) -> u32 {
        let o = y * stride + x * 4;
        u32::from_ne_bytes([data[o], data[o + 1], data[o + 2], data[o + 3]])
    }
    #[inline(always)]
    fn set_px(data: &mut [u8], stride: usize, x: usize, y: usize, val: u32) {
        let o = y * stride + x * 4;
        data[o..o + 4].copy_from_slice(&val.to_ne_bytes());
    }

    let sx = seed_x as usize;
    let sy = seed_y as usize;
    let seed_premul = get_px(data, stride, sx, sy);
    if seed_premul == repl_premul_argb {
        return 0;
    }

    let tol = tolerance.clamp(0, 255);
    let (sr, sg, sb, sa) = unpremul_argb(seed_premul);

    let matches = |px: u32| -> bool {
        if px == seed_premul {
            return true;
        }
        if tol <= 0 {
            return false;
        }
        let (r, g, b, a) = unpremul_argb(px);
        if sa == 0 && a == 0 {
            return true;
        }
        if (a - sa).abs() > tol {
            return false;
        }
        if sa == 0 || a == 0 {
            return sa <= 8 && a <= 8;
        }
        (r - sr).abs() <= tol && (g - sg).abs() <= tol && (b - sb).abs() <= tol
    };

    let mut visited = vec![0u8; w * h];
    let mut stack: Vec<(usize, usize)> = Vec::with_capacity(256);
    stack.push((sx, sy));
    let mut changed = false;

    while let Some((x0, y)) = stack.pop() {
        let row_vis = y * w;
        if visited[row_vis + x0] != 0 || !matches(get_px(data, stride, x0, y)) {
            continue;
        }
        let mut left = x0;
        while left > 0 && visited[row_vis + left - 1] == 0 && matches(get_px(data, stride, left - 1, y)) {
            left -= 1;
        }
        let mut right = x0;
        while right + 1 < w && visited[row_vis + right + 1] == 0 && matches(get_px(data, stride, right + 1, y)) {
            right += 1;
        }

        let mut in_above = false;
        let mut in_below = false;
        for x in left..=right {
            visited[row_vis + x] = 1;
            let cur = get_px(data, stride, x, y);
            if cur != repl_premul_argb {
                set_px(data, stride, x, y, repl_premul_argb);
                changed = true;
            }
            if y > 0 {
                let ny = y - 1;
                let ok = visited[ny * w + x] == 0 && matches(get_px(data, stride, x, ny));
                if ok && !in_above {
                    stack.push((x, ny));
                    in_above = true;
                } else if !ok {
                    in_above = false;
                }
            }
            if y + 1 < h {
                let ny = y + 1;
                let ok = visited[ny * w + x] == 0 && matches(get_px(data, stride, x, ny));
                if ok && !in_below {
                    stack.push((x, ny));
                    in_below = true;
                } else if !ok {
                    in_below = false;
                }
            }
        }
    }

    if changed { 1 } else { 0 }
}
