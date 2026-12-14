mod animation_governor;
mod anti_doxx;
mod cpu_features;
mod dc_ping;
mod deleted_archive;
mod emoji_overrides;
mod image_pipeline;
mod liquid_glass;
mod lottie_ops;
mod ms_store;
mod paint_engine;
mod pixel_ops;
mod profile_utils;
mod ram_governor;
mod reg_date;
mod settings_store;
mod simd_blur;
mod simd_x86;
mod styles_store;
mod text_search;
mod ton;

use std::ptr;
use std::slice;

pub use animation_governor::*;
pub use anti_doxx::*;
pub use cpu_features::*;
pub use dc_ping::*;
pub use deleted_archive::*;
pub use emoji_overrides::*;
pub use image_pipeline::*;
pub use liquid_glass::*;
pub use lottie_ops::*;
pub use ms_store::*;
pub use paint_engine::*;
pub use pixel_ops::*;
pub use profile_utils::*;
pub use ram_governor::*;
pub use reg_date::*;
pub use settings_store::*;
pub use simd_blur::*;
pub use simd_x86::*;
pub use styles_store::*;
pub use text_search::*;
pub use ton::*;

#[repr(C)]
pub struct XgByteBuffer {
    pub ptr: *mut u8,
    pub len: usize,
    pub cap: usize,
}

impl XgByteBuffer {
    pub(crate) fn empty() -> Self {
        Self {
            ptr: ptr::null_mut(),
            len: 0,
            cap: 0,
        }
    }

    pub(crate) fn from_vec(mut v: Vec<u8>) -> Self {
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
// Upgraded to u32 word comparisons for ~3-4x faster Paint Undo & animation buffer compression.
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

    #[inline(always)]
    fn read_px(src: &[u8], idx: usize) -> u32 {
        let o = idx * 4;
        u32::from_ne_bytes([src[o], src[o + 1], src[o + 2], src[o + 3]])
    }

    let mut i = 0usize;
    while i < px_count {
        let cur = read_px(src, i);
        let max_run = (px_count - i).min(129);
        let run = crate::simd_x86::find_equal_u32_run(src, i, max_run, cur).max(1);
        if run >= 2 {
            out.push(0x80 | ((run - 2) as u8));
            out.extend_from_slice(&cur.to_ne_bytes());
            i += run;
            continue;
        }

        let lit_start = i;
        i += 1;
        while i < px_count && (i - lit_start) < 128 {
            if i + 1 < px_count && read_px(src, i) == read_px(src, i + 1) {
                break;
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
    fn blur_works_and_preserves_solid_edges() {
        let mut img = vec![255u8; 48 * 36 * 4];
        assert!(xg_box_blur_rgba(img.as_mut_ptr(), 48, 36, 48 * 4, 9, 3));
        assert_eq!(&img[..4], &[255, 255, 255, 255]);
        assert_eq!(&img[img.len() - 4..], &[255, 255, 255, 255]);

        let mut img_r3 = vec![200u8; 32 * 32 * 4];
        assert!(xg_fast_blur_r3_rgba(img_r3.as_mut_ptr(), 32, 32, 32 * 4));
        assert_eq!(&img_r3[..4], &[200, 200, 200, 200]);
        assert_eq!(&img_r3[img_r3.len() - 4..], &[200, 200, 200, 200]);

        xg_release_thread_scratch();
        assert!(xg_process_rss_kb() > 0);
        assert!(xg_process_anon_kb() > 0);
    }

    #[test]
    fn luminance_is_normalized_unit_range() {
        let white_premul = vec![128u8; 16 * 16 * 4];
        let lum = xg_measure_luminance_rgba(white_premul.as_ptr(), 16, 16, 16 * 4);
        assert!(lum > 0.97 && lum <= 1.0, "unexpected lum={lum}");

        let mut mid = Vec::with_capacity(16 * 16 * 4);
        for _ in 0..(16 * 16) {
            mid.extend_from_slice(&[64, 64, 64, 255]);
        }
        let lum_mid = xg_measure_luminance_rgba(mid.as_ptr(), 16, 16, 16 * 4);
        assert!(lum_mid > 0.20 && lum_mid < 0.30, "unexpected lum_mid={lum_mid}");
    }

    #[test]
    fn premul_unpremul_and_lottie_alpha_roundtrip() {
        let orig: Vec<u8> = vec![
            100, 150, 200, 255,
            80, 120, 240, 128,
            255, 64, 32, 0,
            200, 100, 50, 204,
        ];
        let mut premul = orig.clone();
        assert!(xg_premultiply_argb32_inplace(premul.as_mut_ptr(), 4, 1, 16));
        assert_eq!(&premul[0..4], &[100, 150, 200, 255]);
        assert_eq!(&premul[8..12], &[0, 0, 0, 0]);
        assert!((premul[4] as i32 - 40).abs() <= 1);
        assert!((premul[5] as i32 - 60).abs() <= 1);
        assert!((premul[6] as i32 - 120).abs() <= 1);

        let mut restored = vec![0u8; 16];
        assert!(xg_unpremultiply_argb32(
            restored.as_mut_ptr(),
            16,
            premul.as_ptr(),
            16,
            4,
            1
        ));
        assert_eq!(&restored[0..4], &[100, 150, 200, 255]);
        assert!((restored[4] as i32 - 80).abs() <= 2);
        assert!((restored[6] as i32 - 240).abs() <= 2);

        // Fused Lottie 4-bit alpha encode + decode+premul
        let mut a4 = vec![0u8; 2];
        assert!(xg_lottie_encode_alpha(orig.as_ptr(), 4, 1, 16, a4.as_mut_ptr()));
        assert_eq!(a4[0], 0xF8); // 255 -> 0xF, 128 -> 0x8
        let mut frame = vec![
            100, 150, 200, 0,
            80, 120, 240, 0,
            255, 64, 32, 0,
            200, 100, 50, 0,
        ];
        assert!(xg_lottie_decode_alpha_premul(
            frame.as_mut_ptr(),
            4,
            1,
            16,
            a4.as_ptr()
        ));
        assert_eq!(&frame[0..4], &[100, 150, 200, 255]);
        assert_eq!(frame[7], 0x88);
        assert_eq!(&frame[8..12], &[0, 0, 0, 0]);
    }

    #[test]
    fn colorize_mask_and_wallpaper_and_xor() {
        let mask: [u8; 4] = [0, 128, 255, 64];
        let mut dst = [0u8; 16];
        // Solid red 0xFFFF0000 -> BGRA premul
        assert!(xg_colorize_mask_argb32(
            mask.as_ptr(),
            4,
            1,
            false,
            dst.as_mut_ptr(),
            16,
            4,
            1,
            0xFFFF0000
        ));
        assert_eq!(&dst[0..4], &[0, 0, 0, 0]);
        assert_eq!(&dst[8..12], &[0, 0, 255, 255]);
        assert!((dst[6] as i32 - 128).abs() <= 1);

        // In-place aliasing test (same buffer for src and dst with use_alpha=true, matching CustomEmoji).
        let mut inplace: [u8; 8] = [10, 20, 30, 255, 40, 50, 60, 128];
        let ptr = inplace.as_mut_ptr();
        assert!(xg_colorize_mask_argb32(ptr, 8, 4, true, ptr, 8, 2, 1, 0xFF00FF00));
        assert_eq!(&inplace[0..4], &[0, 255, 0, 255]);
        assert!((inplace[5] as i32 - 128).abs() <= 1);
        assert!((inplace[7] as i32 - 128).abs() <= 1);

        let mut wp = vec![30u8, 40, 210, 255, 10, 10, 10, 255];
        assert!(xg_colorize_wallpaper_bgra(
            wp.as_mut_ptr(),
            2,
            1,
            8,
            355,
            220,
            210,
            210,
            210,
            210,
            24
        ));
        // Red pixel should shift strongly toward blue (B > R), gray pixel unchanged.
        assert!(wp[0] > wp[2], "expected blue shift: {:?}", &wp[0..4]);
        assert_eq!(&wp[4..8], &[10, 10, 10, 255]);

        let mut a = vec![0xAAu8; 70];
        let b = vec![0x55u8; 70];
        xg_xor_bytes(a.as_mut_ptr(), b.as_ptr(), a.len());
        assert!(a.iter().all(|&x| x == 0xFF));
    }

    #[test]
    fn ton_sha256_index_and_boc_rent_parser() {
        // Real Fragment +888 0768 4929 NFT index verification!
        let mut idx_buf = [0u8; 70];
        let num = b"88807684929";
        assert!(xg_ton_nft_index_hex(
            num.as_ptr(),
            num.len(),
            idx_buf.as_mut_ptr(),
            idx_buf.len()
        ));
        let idx_str = std::str::from_utf8(&idx_buf[..66]).unwrap();
        assert_eq!(
            idx_str,
            "0x00000164411a4986b31b71625c49675285069bb709061c0df5c2ff26b87bf7f8"
        );

        // Synthetic Marketapp BOC test (4 refs from root, identity + rental cells)
        // Build identity cell (534 bits = 67 bytes, d2 = 133 -> odd padded)
        let mut id_bits = Vec::new();
        // owner: 100 + 8-bit wc(0) + 256-bit hash(0x11..) = 267 bits
        id_bits.extend_from_slice(&[1, 0, 0]);
        id_bits.extend_from_slice(&[0; 8]);
        for _ in 0..256 {
            id_bits.push(0);
        }
        // nft: 100 + 8-bit wc(0) + 256-bit hash(0xab * 32) = 267 bits
        id_bits.extend_from_slice(&[1, 0, 0]);
        id_bits.extend_from_slice(&[0; 8]);
        for _ in 0..32 {
            for b in (0..8).rev() {
                id_bits.push((0xabu8 >> b) & 1);
            }
        }
        let pack_bits = |bits: &[u8]| -> (u8, Vec<u8>) {
            let mut v = Vec::new();
            let mut cur = 0u8;
            let mut cnt = 0;
            for &bit in bits {
                cur = (cur << 1) | bit;
                cnt += 1;
                if cnt == 8 {
                    v.push(cur);
                    cur = 0;
                    cnt = 0;
                }
            }
            if cnt > 0 {
                cur = (cur << 1) | 1;
                cur <<= 7 - cnt;
                v.push(cur);
                ((v.len() * 2 - 1) as u8, v)
            } else {
                ((v.len() * 2) as u8, v)
            }
        };
        let (id_d2, id_bytes) = pack_bits(&id_bits);

        // Build rental cell: state_flag(1: 3 bits) + duration(86400: 32 bits) + end(1800000000: 64 bits)
        let mut rent_bits = Vec::new();
        rent_bits.extend_from_slice(&[0, 0, 1]); // state_flag = 1
        let dur: u32 = 86_400;
        for b in (0..32).rev() {
            rent_bits.push(((dur >> b) & 1) as u8);
        }
        let end_ts: u64 = 1_800_000_000;
        for b in (0..64).rev() {
            rent_bits.push(((end_ts >> b) & 1) as u8);
        }
        let (rent_d2, rent_bytes) = pack_bits(&rent_bits);

        // Assemble 5-cell BOC: root(0) -> refs [1, 2, 3, 4], cell1=id, cell2=rent, cell3=empty, cell4=empty
        let mut payload = Vec::new();
        // cell 0: d1=4 refs, d2=0 data, refs=[1,2,3,4]
        payload.extend_from_slice(&[4, 0, 1, 2, 3, 4]);
        // cell 1: identity
        payload.extend_from_slice(&[0, id_d2]);
        payload.extend_from_slice(&id_bytes);
        // cell 2: rental
        payload.extend_from_slice(&[0, rent_d2]);
        payload.extend_from_slice(&rent_bytes);
        // cell 3 & 4: empty
        payload.extend_from_slice(&[0, 0, 0, 0]);

        let mut boc = Vec::new();
        boc.extend_from_slice(&[0xb5, 0xee, 0x9c, 0x72]); // magic
        boc.push(0x01); // width=1, no idx, no crc
        boc.push(0x02); // offset_width=2
        boc.push(5); // count=5
        boc.push(1); // roots=1
        boc.push(0); // absent=0
        boc.extend_from_slice(&(payload.len() as u16).to_be_bytes());
        boc.push(0); // root=0
        boc.extend_from_slice(&payload);

        let mut hex = vec![0u8; boc.len() * 2];
        const H: &[u8; 16] = b"0123456789abcdef";
        for (i, &b) in boc.iter().enumerate() {
            hex[i * 2] = H[(b >> 4) as usize];
            hex[i * 2 + 1] = H[(b & 0xF) as usize];
        }
        let nft_addr = format!("0:{}", "ab".repeat(32));
        let mut start_out = 0i64;
        let mut end_out = 0i64;
        assert!(xg_ton_parse_marketapp_rent_boc(
            hex.as_ptr(),
            hex.len(),
            nft_addr.as_ptr(),
            nft_addr.len(),
            &mut start_out,
            &mut end_out
        ));
        assert_eq!(start_out, 1_800_000_000 - 86_400);
        assert_eq!(end_out, 1_800_000_000);
    }

    #[test]
    fn animation_governor_pacing_scales_smoothly() {
        xg_anim_set_window_inactive(false);
        assert_eq!(xg_anim_lottie_pace_ms(2, 10_000), 0);
        assert_eq!(xg_anim_lottie_pace_ms(8, 10_000), 33);
        assert_eq!(xg_anim_lottie_pace_ms(16, 10_000), 42);
        assert_eq!(xg_anim_lottie_pace_ms(30, 10_000), 50);

        let q1 = xg_anim_quantize_emoji_ms(1000, 1017, 4);
        let q2 = xg_anim_quantize_emoji_ms(1000, 1020, 4);
        assert_eq!(q1, q2); // Synchronized onto same vsync bucket!

        xg_anim_set_window_inactive(true);
        assert_eq!(xg_anim_lottie_pace_ms(2, 10_000), 250);
        assert_eq!(xg_anim_backdrop_interval_ms(false), 1000);
        xg_anim_set_window_inactive(false);
    }

    #[test]
    fn colored_and_opaque_argb32_work() {
        let mut img = vec![
            0, 0, 0, 255, // opaque black
            0, 0, 0, 0,   // transparent
            50, 100, 150, 128, // half-alpha premul
        ];
        assert!(xg_colored_overlay_argb32(
            img.as_mut_ptr(),
            3,
            1,
            12,
            0x80FF0000 // 50% red overlay
        ));
        assert!(img[2] >= 120 && img[2] <= 132); // black tinted toward red
        assert_eq!(img[4..8], [0, 0, 0, 0]);     // transparent untouched

        let mut op = vec![
            10, 20, 30, 255,
            0, 0, 0, 0,
            64, 64, 64, 128,
        ];
        assert!(xg_opaque_argb32(op.as_mut_ptr(), 3, 1, 12));
        assert_eq!(&op[0..4], &[10, 20, 30, 255]);
        assert_eq!(&op[4..8], &[255, 255, 255, 255]);
        assert_eq!(op[11], 255);
        assert!(op[8] >= 188 && op[8] <= 194);
    }

    #[test]
    fn avx2_wide_buffers_and_new_engines_work() {
        // Test wide buffers (>= 32 bytes) to exercise AVX2 code paths directly!
        let mut a = vec![0x5Au8; 259];
        let b = vec![0xA5u8; 259];
        xg_xor_bytes(a.as_mut_ptr(), b.as_ptr(), a.len());
        assert!(a.iter().all(|&v| v == 0xFF));

        let mut premul = vec![0u8; 32 * 4];
        for i in 0..32usize {
            premul[i * 4] = 200;
            premul[i * 4 + 1] = 100;
            premul[i * 4 + 2] = 50;
            premul[i * 4 + 3] = if i % 3 == 0 { 128 } else if i % 3 == 1 { 255 } else { 0 };
        }
        assert!(xg_premultiply_argb32_inplace(premul.as_mut_ptr(), 32, 1, 128));
        assert!((premul[0] as i32 - 100).abs() <= 1);
        assert_eq!(premul[3], 128);
        assert_eq!(&premul[4..8], &[200, 100, 50, 255]);
        assert_eq!(&premul[8..12], &[0, 0, 0, 0]);

        let mut opq = premul.clone();
        assert!(xg_opaque_argb32(opq.as_mut_ptr(), 32, 1, 128));
        assert_eq!(opq[3], 255);
        assert_eq!(&opq[8..12], &[255, 255, 255, 255]);

        // HSV square
        let mut hsv = vec![0u8; 16 * 16 * 4];
        assert!(xg_render_hsv_square_argb32(hsv.as_mut_ptr(), 16, 16, 64, 0));
        // Top-left (s=0, v=255) -> white; Top-right (s=255, v=255, hue=0) -> pure red (BGRA: 0,0,255,255)
        assert_eq!(&hsv[0..4], &[255, 255, 255, 255]);
        assert_eq!(&hsv[15 * 4..16 * 4], &[0, 0, 255, 255]);
        // Bottom row (v=0) -> black
        assert_eq!(&hsv[15 * 64..15 * 64 + 4], &[0, 0, 0, 255]);

        // Complex gradient
        let colors = [0xFFFF0000u32, 0xFF00FF00, 0xFF0000FF, 0xFFFFFF00];
        let pts = [0.1f32, 0.1, 0.9, 0.1, 0.1, 0.9, 0.9, 0.9];
        let mut grad = vec![0u8; 16 * 16 * 4];
        assert!(xg_generate_complex_gradient_argb32(
            grad.as_mut_ptr(), 16, 16, 64, colors.as_ptr(), pts.as_ptr(), 4
        ));
        assert_eq!(grad[3], 255);

        // CPU summary
        let mut summary = vec![0u8; 128];
        let slen = xg_cpu_simd_summary(summary.as_mut_ptr(), summary.len());
        assert!(slen > 5);

        // Registration date estimation
        let est_id = xg_estimate_reg_date(1_100_000_000, 0, 0, 0, 1_800_000_000);
        assert_eq!(est_id.year, 2020);
        assert_eq!(est_id.month, 1);
        assert_eq!(est_id.source_kind, 2);

        let est_off = xg_estimate_reg_date(5_500_000_000, 2022, 8, 0, 1_800_000_000);
        assert_eq!(est_off.year, 2022);
        assert_eq!(est_off.month, 8);
        assert_eq!(est_off.source_kind, 0);
        assert!(!est_off.is_approximate);

        // Millisecond store
        xg_ms_store_put(12345, 99, 417);
        assert_eq!(xg_ms_store_get(12345, 99), 417);
        xg_ms_store_rekey(12345, 99, 500);
        assert_eq!(xg_ms_store_get(12345, 99), -1);
        assert_eq!(xg_ms_store_get(12345, 500), 417);
    }

    #[test]
    fn v04_liquid_glass_image_paint_archive_and_search_work() {
        // 1. Optical Liquid Glass pipeline (blur + refraction + vibrancy + tint)
        let mut glass = vec![0u8; 40 * 24 * 4];
        for y in 0..24 {
            for x in 0..40 {
                let o = (y * 40 + x) * 4;
                glass[o] = if x < 20 { 220 } else { 40 };
                glass[o + 1] = 110;
                glass[o + 2] = if x < 20 { 30 } else { 230 };
                glass[o + 3] = 255;
            }
        }
        assert!(xg_liquid_glass_process_rgba(
            glass.as_mut_ptr(), 40, 24, 40 * 4, 5, 2, 358, 270, 0x38101420, 2
        ));
        assert_eq!(glass[3], 255);

        // 2. Swirled 64x64 gradient + 4-corner mask rounding + Bayer dither
        let mut grad = vec![0u8; 64 * 64 * 4];
        let cols = [0xFFD62240u32, 0xFF1A2A6C, 0xFF00C6FF, 0xFF0B0B14];
        assert!(xg_generate_swirled_gradient_argb32(
            grad.as_mut_ptr(), 64 * 4, cols.as_ptr(), 4, 45, 0.5
        ));
        assert_eq!(grad[3], 255);
        assert!(xg_dither_argb32(grad.as_mut_ptr(), 64, 64, 64 * 4));

        let mask1 = vec![0u8, 128, 255, 64];
        let mut corner = vec![200u8; 2 * 2 * 4];
        assert!(xg_apply_corner_mask_argb32(
            corner.as_mut_ptr(), 8, mask1.as_ptr(), 2, 1, 2, 2
        ));
        assert_eq!(&corner[0..4], &[0, 0, 0, 0]);
        assert_eq!(&corner[8..12], &[200, 200, 200, 200]);

        // 3. Rust scanline flood fill
        let mut canvas = vec![0xFFu8; 16 * 16 * 4];
        // Draw black vertical divider at x = 8
        for y in 0..16 {
            let o = (y * 16 + 8) * 4;
            canvas[o] = 0; canvas[o + 1] = 0; canvas[o + 2] = 0; canvas[o + 3] = 255;
        }
        let filled = xg_paint_flood_fill_argb32(
            canvas.as_mut_ptr(), 16, 16, 16 * 4, 2, 2, 0xFFFF0000, 12
        );
        assert_eq!(filled, 1);
        assert_eq!(&canvas[0..4], &[0, 0, 255, 255]); // filled red on left side
        assert_eq!(&canvas[12 * 4..12 * 4 + 4], &[255, 255, 255, 255]); // untouched right side

        // 4. Rust UTF-8 Cyrillic + Latin fuzzy search scorer
        let hay = "Авайка Тест".as_bytes();
        let ned = "авайк".as_bytes();
        let score_prefix = xg_utf8_search_score(hay.as_ptr(), hay.len(), ned.as_ptr(), ned.len());
        assert!(score_prefix >= 800, "expected prefix >=800 got {score_prefix}");
        let miss = "zzzz".as_bytes();
        assert_eq!(xg_utf8_search_score(hay.as_ptr(), hay.len(), miss.as_ptr(), miss.len()), 0);

        // 5. Rust deleted archive store roundtrip
        xg_deleted_archive_clear();
        let txt = b"hello rust archive";
        let author = b"Tester";
        let snap = XgDeletedSnapshotFFI {
            owner_user_id: 777,
            peer_id: 888,
            source_msg_id: 42,
            from_id: 999,
            outgoing: false,
            date: 1_700_000_000,
            edited_date: 0,
            reply_to_msg_id: 0,
            author_ptr: author.as_ptr(),
            author_len: author.len(),
            text_ptr: txt.as_ptr(),
            text_len: txt.len(),
            reply_author_ptr: std::ptr::null(),
            reply_author_len: 0,
            reply_text_ptr: std::ptr::null(),
            reply_text_len: 0,
        };
        assert!(xg_deleted_archive_upsert(&snap));
        assert_eq!(xg_deleted_archive_count(), 1);
        assert!(xg_deleted_archive_remove(777, 888, 42));
        assert_eq!(xg_deleted_archive_count(), 0);
    }

    #[test]
    fn v05_design20_settings_emoji_styles_profile_and_lottie_work() {
        // 1. Dominant accent extraction + HSL accent palette + Dynamic Island EQ
        let mut cyan_img = vec![0u8; 32 * 32 * 4];
        for px in cyan_img.chunks_exact_mut(4) {
            px[0] = 240; // B
            px[1] = 210; // G
            px[2] = 20;  // R
            px[3] = 255;
        }
        let dom = xg_extract_dominant_accent_argb32(cyan_img.as_ptr(), 32, 32, 32 * 4);
        assert_ne!(dom, 0);
        assert!((dom & 0xFF) > 200);

        let mut pal = [0u32; 5];
        assert!(xg_build_accent_palette(0xFFD6_2240, pal.as_mut_ptr()));
        assert_eq!(pal[0], 0xFFD6_2240);
        assert_eq!(pal[4], 0xFFFF_FFFF);

        let mut eq = [0u8; 4];
        xg_dynamic_island_eq_bars(1234, true, 4, eq.as_mut_ptr());
        assert!(eq.iter().any(|&v| v > 50));

        // 2. Settings & Liquid Glass 2.0 Optics store roundtrip
        let tmp_cfg = std::env::temp_dir().join("xg_test_v05_settings.bin");
        let tmp_cstr = std::ffi::CString::new(tmp_cfg.to_string_lossy().as_bytes()).unwrap();
        xg_cfg_set_glass_blur(125);
        xg_cfg_set_glass_vibrancy(150);
        xg_cfg_set_glass_refract(3);
        xg_cfg_set_adaptive_chat_tint(false);
        assert!(xg_settings_save(tmp_cstr.as_ptr()));
        xg_cfg_reset_design_defaults();
        assert_eq!(xg_cfg_glass_blur(), 100);
        assert!(xg_settings_load(tmp_cstr.as_ptr()));
        assert_eq!(xg_cfg_glass_blur(), 125);
        assert_eq!(xg_cfg_glass_vibrancy(), 150);
        assert_eq!(xg_cfg_glass_refract(), 3);
        assert!(!xg_cfg_adaptive_chat_tint());
        let _ = std::fs::remove_file(&tmp_cfg);

        // 3. Emoji override store + bloom filter
        let tgs = [0x1Fu8, 0x8B, 0x08, 0x00, 0x42];
        assert!(xg_lottie_is_gzip(tgs.as_ptr(), tgs.len()));
        assert!(xg_emoji_ov_set(555_111, tgs.as_ptr(), tgs.len(), b"star".as_ptr(), 4, 1700, false));
        assert!(xg_emoji_ov_has(555_111));
        let got = xg_emoji_ov_get(555_111);
        assert_eq!(got.len, tgs.len());
        xg_buffer_free(got);
        assert!(xg_emoji_ov_remove(555_111));
        assert!(!xg_emoji_ov_has(555_111));

        // 4. Styles validator & profile normalizers
        assert!(xg_style_is_safe_custom_id(b"custom_abc123".as_ptr(), 13));
        assert!(!xg_style_is_safe_custom_id(b"xenon".as_ptr(), 5));
        assert!(xg_style_is_safe_png_name(b"custom_1.png".as_ptr(), 12));
        assert!(!xg_style_is_safe_png_name(b"../evil.png".as_ptr(), 11));

        let mut out = [0u8; 64];
        let h_in = b"https://t.me/@avaika_test?start=1";
        let n = xg_normalize_handle(h_in.as_ptr(), h_in.len(), out.as_mut_ptr(), out.len());
        assert_eq!(&out[..n], b"avaika_test");
        let p_in = b"+7 (999) 123-45-67";
        let pn = xg_normalize_phone_digits(p_in.as_ptr(), p_in.len(), out.as_mut_ptr(), out.len());
        assert_eq!(&out[..pn], b"79991234567");

        // 5. Profile Bloom filter & Lottie color math
        let ids = [1001u64, 2002u64];
        xg_profile_bloom_rebuild(ids.as_ptr(), ids.len());
        assert!(xg_profile_bloom_maybe_has(1001));
        let mut rgb3 = [0.0f64; 3];
        assert!(xg_lottie_argb_to_norm_rgb(0xFFFF_8000, rgb3.as_mut_ptr()));
        assert_eq!(xg_lottie_norm_rgb_to_argb(rgb3[0], rgb3[1], rgb3[2]), 0xFFFF_8000);
    }

    #[test]
    fn avx2_vibrancy_never_overflows_white_or_bright_colors() {
        // Regression test for the red-corruption bug caused by signed i16 overflow in AVX2!
        let w = 24i32;
        let h = 16i32;
        let stride = w * 4;
        // Pure white image (255, 255, 255, 255) under max vibrancy + contrast + refraction
        let mut white = vec![255u8; (w * h * 4) as usize];
        assert!(xg_liquid_glass_process_rgba(
            white.as_mut_ptr(), w, h, stride, 4, 2, 448, 284, 0, 4
        ));
        for px in white.chunks_exact(4) {
            assert_eq!(px, &[255, 255, 255, 255], "White corrupted to {:?}", px);
        }
        // Bright green (B=0, G=255, R=0) where 183*255=46665 used to overflow i16 into negative -> red!
        let mut green = vec![0u8; (w * h * 4) as usize];
        for px in green.chunks_exact_mut(4) {
            px[1] = 255;
            px[3] = 255;
        }
        assert!(xg_liquid_glass_process_rgba(
            green.as_mut_ptr(), w, h, stride, 3, 2, 420, 276, 0, 2
        ));
        for px in green.chunks_exact(4) {
            assert!(px[1] >= 240 && px[2] <= 20, "Green corrupted to {:?}", px);
        }
        // Bright light-blue Telegram bubble (B=255, G=200, R=100) must stay cool blue, NEVER red!
        let mut blue = vec![0u8; (w * h * 4) as usize];
        for px in blue.chunks_exact_mut(4) {
            px[0] = 255;
            px[1] = 200;
            px[2] = 100;
            px[3] = 255;
        }
        assert!(xg_liquid_glass_process_rgba(
            blue.as_mut_ptr(), w, h, stride, 3, 2, 380, 272, 0, 2
        ));
        for px in blue.chunks_exact(4) {
            assert!(px[0] > px[2] + 80, "Blue corrupted to {:?}", px);
        }
    }
}
