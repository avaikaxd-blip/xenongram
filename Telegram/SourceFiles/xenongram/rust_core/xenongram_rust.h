/*
This file is part of Xenongram (based on Telegram Desktop).
C FFI bindings to the native Rust core (xenongram_core v0.2).
*/
#pragma once

#include <cstddef>
#include <cstdint>

extern "C" {

struct XgByteBuffer {
	uint8_t *ptr;
	size_t len;
	size_t cap;
};

void xg_buffer_free(XgByteBuffer buf);

// Lossless RGBA pixel-stream RLE compressor (u32 word-accelerated) for Paint Undo & caches.
XgByteBuffer xg_blob_compress_rgba(const uint8_t *rgba, size_t len);
XgByteBuffer xg_blob_decompress_rgba(const uint8_t *compressed, size_t len, size_t expected_len);

// Row-major SIMD-vectorized fixed-point box blur & exact radius-3 triangular blur.
bool xg_box_blur_rgba(
	uint8_t *rgba,
	int32_t width,
	int32_t height,
	int32_t stride_bytes,
	int32_t radius,
	int32_t passes);
bool xg_fast_blur_r3_rgba(
	uint8_t *rgba,
	int32_t width,
	int32_t height,
	int32_t stride_bytes);

// Fast Rust pixel & color pipelines (used by lib_ui, lib_lottie, FFmpeg, Xenongram).
double xg_measure_luminance_rgba(
	const uint8_t *rgba,
	int32_t width,
	int32_t height,
	int32_t stride_bytes);
bool xg_colorize_mask_argb32(
	const uint8_t *src,
	int32_t src_stride,
	int32_t src_bpp,
	bool use_alpha,
	uint8_t *dst,
	int32_t dst_stride,
	int32_t width,
	int32_t height,
	uint32_t argb_color);
bool xg_colorize_wallpaper_bgra(
	uint8_t *bgra,
	int32_t width,
	int32_t height,
	int32_t stride_bytes,
	int32_t was_hue,
	int32_t was_sat,
	int32_t was_val,
	int32_t now_hue,
	int32_t now_sat,
	int32_t now_val,
	int32_t hue_threshold);
bool xg_premultiply_argb32_inplace(
	uint8_t *rgba,
	int32_t width,
	int32_t height,
	int32_t stride_bytes);
bool xg_unpremultiply_argb32(
	uint8_t *dst,
	int32_t dst_stride,
	const uint8_t *src,
	int32_t src_stride,
	int32_t width,
	int32_t height);
bool xg_lottie_decode_alpha_premul(
	uint8_t *rgba,
	int32_t width,
	int32_t height,
	int32_t stride_bytes,
	const uint8_t *alpha_packed);
bool xg_lottie_encode_alpha(
	const uint8_t *rgba,
	int32_t width,
	int32_t height,
	int32_t stride_bytes,
	uint8_t *out_alpha_packed);
void xg_xor_bytes(uint8_t *dst, const uint8_t *src, size_t len);
bool xg_colored_overlay_argb32(
	uint8_t *rgba,
	int32_t width,
	int32_t height,
	int32_t stride_bytes,
	uint32_t argb_color);
bool xg_opaque_argb32(
	uint8_t *rgba,
	int32_t width,
	int32_t height,
	int32_t stride_bytes);

bool xg_is_banned_nick_rgb(uint8_t r, uint8_t g, uint8_t b);
uint32_t xg_fnv1a64_step(uint32_t seed, const uint8_t *data, size_t len);

// Adaptive animation & Liquid Glass frame-pacing governor.
void xg_anim_set_window_inactive(bool inactive);
void xg_anim_set_window_minimized(bool minimized);
bool xg_anim_is_window_minimized();
void xg_anim_notify_scroll(uint64_t now_ms);
bool xg_anim_is_scrolling(uint64_t now_ms);
uint32_t xg_anim_current_pressure();
uint32_t xg_anim_lottie_pace_ms(uint32_t active_count, uint64_t now_ms);
uint64_t xg_anim_quantize_emoji_ms(uint64_t now_ms, uint64_t target_ms, uint32_t active_bunches);
uint32_t xg_anim_backdrop_interval_ms(bool is_geometry_moving);
uint32_t xg_anim_max_sticker_inits_per_frame(uint64_t now_ms);
bool xg_anim_can_start_media_decode(uint64_t now_ms);

// Linux multi-tier RAM governor & thread scratch reclaimer.
uint64_t xg_process_rss_kb();
uint64_t xg_process_anon_kb();
void xg_release_thread_scratch();
uint32_t xg_ram_governor_tick(
	uint64_t now_ms,
	bool window_minimized,
	bool force_check);

// Native Rust TON crypto & Marketapp BOC rental verifier.
bool xg_ton_nft_index_hex(
	const uint8_t *input,
	size_t input_len,
	uint8_t *out_buf,
	size_t out_cap);
bool xg_ton_is_marketapp_code_hex(const uint8_t *code_hex, size_t code_hex_len);
bool xg_ton_parse_marketapp_rent_boc(
	const uint8_t *data_hex,
	size_t data_hex_len,
	const uint8_t *nft_addr,
	size_t nft_addr_len,
	int64_t *out_start_unix,
	int64_t *out_end_unix);

// CPU SIMD capability telemetry & AVX2/fixed-point rendering helpers (v0.3).
uint32_t xg_cpu_simd_flags();
size_t xg_cpu_simd_summary(uint8_t *out_buf, size_t out_cap);
uint64_t xg_fast_hash64(uint64_t x);
bool xg_render_hsv_square_argb32(
	uint8_t *dst,
	int32_t width,
	int32_t height,
	int32_t stride_bytes,
	int32_t hue_deg);
bool xg_generate_complex_gradient_argb32(
	uint8_t *dst,
	int32_t width,
	int32_t height,
	int32_t stride_bytes,
	const uint32_t *colors_argb,
	const float *points_xy,
	int32_t color_count);

// Parallel Rust non-blocking Telegram DC1..DC5 TCP RTT prober (microseconds).
struct XgDcPingResult {
	int32_t dc_id;
	int32_t min_us;
	int32_t avg_us;
	int32_t max_us;
	int32_t jitter_us;
	int32_t ok_count;
	int32_t total_count;
};
size_t xg_ping_telegram_dcs(
	const char *const *dc_ips,
	const uint16_t *dc_ports,
	size_t dc_count,
	int32_t samples_per_dc,
	int32_t timeout_ms,
	XgDcPingResult *out_results);

// High-precision Telegram User ID + PeerSettings + oldest photo registration date estimator.
struct XgRegDateEstimate {
	int64_t unix_ts;
	int32_t year;
	int32_t month;
	int32_t day;
	int32_t source_kind;
	bool is_approximate;
};
XgRegDateEstimate xg_estimate_reg_date(
	uint64_t user_id,
	int32_t official_year,
	int32_t official_month,
	int64_t oldest_photo_unix,
	int64_t now_unix);

// Compact bounded Rust sub-second message millisecond store.
void xg_ms_store_put(uint64_t peer_id, int64_t msg_id, uint16_t ms);
int32_t xg_ms_store_get(uint64_t peer_id, int64_t msg_id);
void xg_ms_store_rekey(uint64_t peer_id, int64_t old_msg_id, int64_t new_msg_id);
bool xg_ms_store_load(const char *path_utf8);
bool xg_ms_store_save(const char *path_utf8);

} // extern "C"
