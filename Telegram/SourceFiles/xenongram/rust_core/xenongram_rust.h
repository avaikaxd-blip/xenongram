/*
This file is part of Xenongram (based on Telegram Desktop).
C FFI bindings to the native Rust core (xenongram_core).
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

// Lossless RGBA pixel-stream RLE+delta compressor for Paint Undo & animation frames.
XgByteBuffer xg_blob_compress_rgba(const uint8_t *rgba, size_t len);
XgByteBuffer xg_blob_decompress_rgba(const uint8_t *compressed, size_t len, size_t expected_len);

// Fast in-place 2-pass RGBA box blur using Rust thread-local scratch buffer.
bool xg_box_blur_rgba(
	uint8_t *rgba,
	int32_t width,
	int32_t height,
	int32_t stride_bytes,
	int32_t radius,
	int32_t passes);

// Pixel & color math helpers.
double xg_measure_luminance_rgba(
	const uint8_t *rgba,
	int32_t width,
	int32_t height,
	int32_t stride_bytes);
bool xg_is_banned_nick_rgb(uint8_t r, uint8_t g, uint8_t b);
uint32_t xg_fnv1a64_step(uint32_t seed, const uint8_t *data, size_t len);

// Linux memory governor: reads /proc/self/statm RSS and decides trim/unload actions.
// Returns bitmask: bit 0 = trim malloc/pixmap, bit 1 = unload inactive chat histories.
uint64_t xg_process_rss_kb();
uint32_t xg_ram_governor_tick(
	uint64_t now_ms,
	bool window_minimized,
	bool force_check);

} // extern "C"
