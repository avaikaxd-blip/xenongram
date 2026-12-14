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

// v0.4 True Optical Liquid Glass Compositor (AVX2 blur + vibrancy + edge refraction + veil).
bool xg_liquid_glass_process_rgba(
	uint8_t *rgba,
	int32_t width,
	int32_t height,
	int32_t stride_bytes,
	int32_t blur_radius,
	int32_t blur_passes,
	int32_t sat_q8,
	int32_t contrast_q8,
	uint32_t tint_argb,
	int32_t refract_px);

// v0.4 Rust rewrites of Telegram lib_ui image pipeline & Paint flood-fill.
bool xg_generate_swirled_gradient_argb32(
	uint8_t *dst,
	int32_t stride_bytes,
	const uint32_t *colors_argb,
	int32_t color_count,
	int32_t rotation,
	float progress);
bool xg_apply_corner_mask_argb32(
	uint8_t *dst,
	int32_t dst_stride,
	const uint8_t *mask,
	int32_t mask_stride,
	int32_t mask_bpp,
	int32_t width,
	int32_t height);
bool xg_dither_argb32(
	uint8_t *rgba,
	int32_t width,
	int32_t height,
	int32_t stride_bytes);
int32_t xg_paint_flood_fill_argb32(
	uint8_t *bits,
	int32_t width,
	int32_t height,
	int32_t stride_bytes,
	int32_t seed_x,
	int32_t seed_y,
	uint32_t repl_premul_argb,
	int32_t tolerance);

// v0.4 Rust UTF-8 Cyrillic+Latin fuzzy/prefix search scorer.
int32_t xg_utf8_search_score(
	const uint8_t *haystack_ptr,
	size_t haystack_len,
	const uint8_t *needle_ptr,
	size_t needle_len);

// v0.4 Rust O(1)-indexed binary Anti-Delete archive store (`XGD1`).
struct XgDeletedSnapshotFFI {
	uint64_t owner_user_id;
	uint64_t peer_id;
	int64_t source_msg_id;
	uint64_t from_id;
	bool outgoing;
	int64_t date;
	int64_t edited_date;
	int64_t reply_to_msg_id;
	const uint8_t *author_ptr;
	size_t author_len;
	const uint8_t *text_ptr;
	size_t text_len;
	const uint8_t *reply_author_ptr;
	size_t reply_author_len;
	const uint8_t *reply_text_ptr;
	size_t reply_text_len;
};
bool xg_deleted_archive_load(const char *path_utf8);
bool xg_deleted_archive_save(const char *path_utf8, bool force);
bool xg_deleted_archive_upsert(const XgDeletedSnapshotFFI *snap);
bool xg_deleted_archive_remove(uint64_t owner_user_id, uint64_t peer_id, int64_t source_msg_id);
bool xg_deleted_archive_remove_peer(uint64_t owner_user_id, uint64_t peer_id);
void xg_deleted_archive_clear();
int32_t xg_deleted_archive_count();
size_t xg_deleted_archive_for_each(
	uint64_t owner_user_id,
	uint64_t peer_id,
	void (*cb)(const XgDeletedSnapshotFFI *, void *),
	void *user_data);

// v0.5 Liquid Glass 2.0 Color / Adaptive Tint / Dynamic Island EQ helpers.
uint32_t xg_extract_dominant_accent_argb32(
	const uint8_t *rgba,
	int32_t width,
	int32_t height,
	int32_t stride_bytes);
uint32_t xg_sample_average_argb32(
	const uint8_t *rgba,
	int32_t width,
	int32_t height,
	int32_t stride_bytes);
bool xg_build_accent_palette(uint32_t base_argb, uint32_t *out_5_argb);
void xg_dynamic_island_eq_bars(
	uint64_t time_ms,
	bool playing,
	int32_t bar_count,
	uint8_t *out_heights);

// v0.5 Pure Rust Settings & Liquid Glass 2.0 Optics Store (`XGS1`).
bool xg_settings_load(const char *path_utf8);
bool xg_settings_save(const char *path_utf8);
bool xg_cfg_ghost_dont_read();
bool xg_cfg_set_ghost_dont_read(bool v);
bool xg_cfg_ghost_always_offline();
bool xg_cfg_set_ghost_always_offline(bool v);
bool xg_cfg_ghost_hide_typing();
bool xg_cfg_set_ghost_hide_typing(bool v);
bool xg_cfg_save_self_destruct();
bool xg_cfg_set_save_self_destruct(bool v);
bool xg_cfg_bypass_no_forwards();
bool xg_cfg_set_bypass_no_forwards(bool v);
int32_t xg_cfg_time_mode();
bool xg_cfg_set_time_mode(int32_t v);
bool xg_cfg_antidelete_enabled();
bool xg_cfg_set_antidelete_enabled(bool v);
bool xg_cfg_antidelete_self();
bool xg_cfg_set_antidelete_self(bool v);
int32_t xg_cfg_antidelete_transparency();
bool xg_cfg_set_antidelete_transparency(int32_t v);
uint32_t xg_cfg_accent_argb();
bool xg_cfg_has_explicit_accent();
void xg_cfg_set_accent_argb(uint32_t argb, bool explicit_flag);
int32_t xg_cfg_glass_transparency();
bool xg_cfg_set_glass_transparency(int32_t v);
int32_t xg_cfg_glass_blur();
bool xg_cfg_set_glass_blur(int32_t v);
int32_t xg_cfg_glass_vibrancy();
bool xg_cfg_set_glass_vibrancy(int32_t v);
int32_t xg_cfg_glass_refract();
bool xg_cfg_set_glass_refract(int32_t v);
int32_t xg_cfg_glass_glow();
bool xg_cfg_set_glass_glow(int32_t v);
bool xg_cfg_adaptive_chat_tint();
bool xg_cfg_set_adaptive_chat_tint(bool v);
void xg_cfg_reset_design_defaults();

// v0.5 Pure Rust Emoji Overrides Store + Bloom Filter (`XGE1`).
bool xg_emoji_ov_init_dir(const char *dir_utf8);
bool xg_emoji_ov_has(uint64_t doc_id);
XgByteBuffer xg_emoji_ov_get(uint64_t doc_id);
bool xg_emoji_ov_set(
	uint64_t doc_id,
	const uint8_t *tgs_ptr,
	size_t tgs_len,
	const uint8_t *label_ptr,
	size_t label_len,
	int64_t updated_at,
	bool persist_to_disk);
bool xg_emoji_ov_remove(uint64_t doc_id);
int32_t xg_emoji_ov_count();
size_t xg_emoji_ov_for_each(
	void (*cb)(uint64_t, const uint8_t *, size_t, int64_t, int32_t, void *),
	void *user_data);

// v0.5 Pure Rust Quote Styles Engine (`XGY1`).
struct XgQuoteStyleFFI {
	const uint8_t *id_ptr;
	size_t id_len;
	const uint8_t *name_ptr;
	size_t name_len;
	const uint8_t *png_ptr;
	size_t png_len;
	bool is_builtin;
	bool animated_theme;
	uint32_t bg_color;
	uint32_t bg_color_end;
	uint32_t border_color;
	uint32_t text_color;
	uint32_t name_color;
	uint32_t glow_color;
	uint32_t reply_accent;
	uint32_t reply_bg;
};
bool xg_style_is_safe_custom_id(const uint8_t *ptr, size_t len);
bool xg_style_is_safe_png_name(const uint8_t *ptr, size_t len);
size_t xg_styles_for_each_builtin(
	void (*cb)(const XgQuoteStyleFFI *, void *),
	void *user_data);
size_t xg_styles_read_custom_bin(
	const char *path_utf8,
	void (*cb)(const XgQuoteStyleFFI *, void *),
	void *user_data);
bool xg_styles_write_custom_bin(
	const char *path_utf8,
	const XgQuoteStyleFFI *items_ptr,
	size_t count);

// v0.5 Pure Rust Profile Override Bloom Filter & Normalizers.
void xg_profile_bloom_rebuild(const uint64_t *peer_ids, size_t count);
bool xg_profile_bloom_maybe_has(uint64_t raw_peer_id);
size_t xg_normalize_handle(
	const uint8_t *in_ptr,
	size_t in_len,
	uint8_t *out_buf,
	size_t out_cap);
size_t xg_normalize_gift_slug(
	const uint8_t *in_ptr,
	size_t in_len,
	uint8_t *out_buf,
	size_t out_cap);
size_t xg_normalize_phone_digits(
	const uint8_t *in_ptr,
	size_t in_len,
	uint8_t *out_buf,
	size_t out_cap);
size_t xg_sanitize_file_id(
	const uint8_t *in_ptr,
	size_t in_len,
	uint8_t *out_buf,
	size_t out_cap);

// v0.5 Pure Rust Lottie / TGS Helpers.
bool xg_lottie_is_gzip(const uint8_t *data, size_t len);
double xg_lottie_round3(double v);
bool xg_lottie_argb_to_norm_rgb(uint32_t argb, double *out_rgb3);
uint32_t xg_lottie_norm_rgb_to_argb(double r, double g, double b);
bool xg_lottie_transform_vec_f64(
	double *vals,
	size_t count,
	size_t idx,
	double delta,
	bool multiply);

// v0.6 Passive Always-On Anti-Doxx Privacy Shield (URL tracker & EXIF/GPS/PNG/WebP stripper).
XgByteBuffer xg_antidoxx_clean_url_utf8(const uint8_t *ptr, size_t len);
XgByteBuffer xg_antidoxx_clean_text_urls_utf8(const uint8_t *ptr, size_t len);
XgByteBuffer xg_antidoxx_strip_image_metadata(const uint8_t *data, size_t len);

} // extern "C"
