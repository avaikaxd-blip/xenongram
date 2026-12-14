use std::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering};

/// Shared lock-free telemetry across Lottie, CustomEmoji, and Liquid Glass subsystems.
static ACTIVE_LOTTIE_COUNT: AtomicU32 = AtomicU32::new(0);
static ACTIVE_EMOJI_BUNCHES: AtomicU32 = AtomicU32::new(0);
static WINDOW_INACTIVE: AtomicBool = AtomicBool::new(false);
static WINDOW_MINIMIZED: AtomicBool = AtomicBool::new(false);
static LAST_SCROLL_MS: AtomicU64 = AtomicU64::new(0);

#[no_mangle]
pub extern "C" fn xg_anim_set_window_inactive(inactive: bool) {
    WINDOW_INACTIVE.store(inactive, Ordering::Relaxed);
}

#[no_mangle]
pub extern "C" fn xg_anim_set_window_minimized(minimized: bool) {
    WINDOW_MINIMIZED.store(minimized, Ordering::Relaxed);
}

#[no_mangle]
pub extern "C" fn xg_anim_is_window_minimized() -> bool {
    WINDOW_MINIMIZED.load(Ordering::Relaxed)
}

#[no_mangle]
pub extern "C" fn xg_anim_notify_scroll(now_ms: u64) {
    LAST_SCROLL_MS.store(now_ms, Ordering::Relaxed);
}

#[no_mangle]
pub extern "C" fn xg_anim_current_pressure() -> u32 {
    let lottie = ACTIVE_LOTTIE_COUNT.load(Ordering::Relaxed);
    let emoji = ACTIVE_EMOJI_BUNCHES.load(Ordering::Relaxed);
    // Weighted pressure score (0..100+): each Lottie sticker is heavier than a custom emoji bunch.
    lottie.saturating_mul(3).saturating_add(emoji.saturating_mul(2))
}

/// Adaptive frame pacing floor (in ms) for `Lottie::MultiPlayer`.
/// Returns 0 when full native 60fps should run unobstructed, or a smooth interval (33/42/50/250ms)
/// under heavy simultaneous animations or inactive window state so UI scrolling stays locked at 0 lag.
#[no_mangle]
pub extern "C" fn xg_anim_is_scrolling(now_ms: u64) -> bool {
    let last = LAST_SCROLL_MS.load(Ordering::Relaxed);
    last != 0 && now_ms.saturating_sub(last) < 130
}

#[no_mangle]
pub extern "C" fn xg_anim_lottie_pace_ms(active_count: u32, now_ms: u64) -> u32 {
    ACTIVE_LOTTIE_COUNT.store(active_count, Ordering::Relaxed);

    if WINDOW_MINIMIZED.load(Ordering::Relaxed) {
        return 2000; // Window is minimized/hidden: timers should pause; hard floor prevents wakeups.
    }
    if WINDOW_INACTIVE.load(Ordering::Relaxed) {
        return 250; // ~4 fps while unfocused -> near-zero background CPU.
    }
    let last_scroll = LAST_SCROLL_MS.load(Ordering::Relaxed);
    let scrolling_recently = last_scroll != 0 && now_ms.saturating_sub(last_scroll) < 180;

    if scrolling_recently {
        // Prioritize silky 60fps scroll responsiveness when user is actively scrolling past stickers.
        if active_count >= 10 {
            return 60;
        }
        if active_count >= 3 {
            return 45;
        }
        return 33;
    }

    match active_count {
        0..=4 => 0,   // Full native 60fps for 1..4 stickers!
        5..=10 => 33, // Smooth 30fps for moderate sticker bursts
        11..=20 => 42, // Steady 24fps for heavy animated chats
        _ => 50,      // Solid 20fps floor for massive sticker walls -> zero main-thread stutter
    }
}

/// Coalesces scattered custom-emoji repaint timestamps (`16ms`, `17ms`, `33ms`, `34ms`, `40ms`...)
/// into synchronized vsync buckets so 50 animated emoji trigger ONE repaint instead of 15/frame.
/// Returns the quantized target repaint timestamp (`>= now_ms`).
#[no_mangle]
pub extern "C" fn xg_anim_quantize_emoji_ms(
    now_ms: u64,
    target_ms: u64,
    active_bunches: u32,
) -> u64 {
    ACTIVE_EMOJI_BUNCHES.store(active_bunches, Ordering::Relaxed);

    let bucket: u64 = if WINDOW_MINIMIZED.load(Ordering::Relaxed) {
        2000
    } else if WINDOW_INACTIVE.load(Ordering::Relaxed) {
        250
    } else {
        let pressure = xg_anim_current_pressure();
        let last_scroll = LAST_SCROLL_MS.load(Ordering::Relaxed);
        let scrolling = last_scroll != 0 && now_ms.saturating_sub(last_scroll) < 180;
        if scrolling && pressure >= 12 {
            50
        } else if pressure >= 36 || active_bunches >= 18 {
            42
        } else if pressure >= 18 || active_bunches >= 8 {
            33
        } else {
            16
        }
    };

    let base = target_ms.max(now_ms);
    let quantized = ((base + bucket - 1) / bucket) * bucket;
    quantized.max(now_ms + 4)
}

/// Computes how long (in ms) Liquid Glass live backdrop cache should wait before recapturing
/// `sourceInner->render(...)`. Dramatically cuts CPU load when animations run behind glass bars.
#[no_mangle]
pub extern "C" fn xg_anim_backdrop_interval_ms(is_geometry_moving: bool) -> u32 {
    if WINDOW_MINIMIZED.load(Ordering::Relaxed) {
        return 5000;
    }
    if WINDOW_INACTIVE.load(Ordering::Relaxed) {
        return 1000;
    }
    let pressure = xg_anim_current_pressure();
    if is_geometry_moving {
        if pressure >= 24 {
            180
        } else if pressure >= 12 {
            145
        } else {
            115
        }
    } else {
        // Stationary glass bar: animations behind the bar never need high-frequency full widget-tree renders.
        if pressure >= 24 {
            360
        } else if pressure >= 8 {
            260
        } else {
            220
        }
    }
}

/// Caps simultaneous new Lottie/WebM sticker/emoji decoder initializations within one paint pass
/// so opening huge animated sticker packs or scrolling fast never spikes the main thread.
#[no_mangle]
pub extern "C" fn xg_anim_max_sticker_inits_per_frame(now_ms: u64) -> u32 {
    if WINDOW_MINIMIZED.load(Ordering::Relaxed) {
        return 0;
    }
    let pressure = xg_anim_current_pressure();
    if WINDOW_INACTIVE.load(Ordering::Relaxed) {
        return if pressure >= 8 { 0 } else { 1 };
    }
    if xg_anim_is_scrolling(now_ms) {
        return if pressure >= 18 { 0 } else { 1 };
    }
    if pressure >= 30 {
        1
    } else if pressure >= 12 {
        2
    } else {
        3
    }
}

/// Gates heavy animated media decoder startup (Lottie/WebM players) while minimized or during
/// high-pressure active scroll bursts so list scrolling remains 60fps locked.
#[no_mangle]
pub extern "C" fn xg_anim_can_start_media_decode(now_ms: u64) -> bool {
    if WINDOW_MINIMIZED.load(Ordering::Relaxed) {
        return false;
    }
    if xg_anim_is_scrolling(now_ms) && xg_anim_current_pressure() >= 8 {
        return false;
    }
    true
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::Mutex;

    static TEST_GUARD: Mutex<()> = Mutex::new(());

    #[test]
    fn pacing_scales_under_pressure_and_inactive_state() {
        let _g = TEST_GUARD.lock().unwrap();
        xg_anim_set_window_minimized(false);
        xg_anim_set_window_inactive(false);
        xg_anim_notify_scroll(0);
        assert_eq!(xg_anim_lottie_pace_ms(2, 10_000), 0);
        assert!(xg_anim_lottie_pace_ms(16, 10_000) >= 42);
        assert_eq!(xg_anim_backdrop_interval_ms(true), 180);
        xg_anim_set_window_inactive(true);
        assert_eq!(xg_anim_lottie_pace_ms(1, 10_000), 250);
        assert_eq!(xg_anim_backdrop_interval_ms(false), 1000);
        xg_anim_set_window_minimized(true);
        assert!(xg_anim_is_window_minimized());
        assert_eq!(xg_anim_lottie_pace_ms(1, 10_000), 2000);
        assert_eq!(xg_anim_backdrop_interval_ms(false), 5000);
        xg_anim_set_window_minimized(false);
        assert!(!xg_anim_is_window_minimized());
        xg_anim_set_window_inactive(false);
    }

    #[test]
    fn emoji_quantization_snaps_to_bucket() {
        let _g = TEST_GUARD.lock().unwrap();
        xg_anim_set_window_minimized(false);
        xg_anim_set_window_inactive(false);
        xg_anim_lottie_pace_ms(0, 1_000);
        let q = xg_anim_quantize_emoji_ms(1_000, 1_003, 2);
        assert!(q >= 1_004);
        assert_eq!(q % 16, 0);
    }

    #[test]
    fn scroll_burst_window_expires_after_130ms() {
        let _g = TEST_GUARD.lock().unwrap();
        xg_anim_notify_scroll(0);
        assert!(!xg_anim_is_scrolling(5_000));
        xg_anim_notify_scroll(5_000);
        assert!(xg_anim_is_scrolling(5_050));
        assert!(xg_anim_is_scrolling(5_129));
        assert!(!xg_anim_is_scrolling(5_130));
        xg_anim_notify_scroll(0);
    }

    #[test]
    fn sticker_init_and_media_decode_gates_respect_scroll_and_minimize() {
        let _g = TEST_GUARD.lock().unwrap();
        xg_anim_set_window_minimized(false);
        xg_anim_set_window_inactive(false);
        xg_anim_notify_scroll(0);

        xg_anim_lottie_pace_ms(1, 10_000);
        xg_anim_quantize_emoji_ms(10_000, 10_016, 1);
        assert_eq!(xg_anim_max_sticker_inits_per_frame(10_000), 3);
        assert!(xg_anim_can_start_media_decode(10_000));

        // High animation pressure throttles simultaneous inits and defers decode on scroll.
        xg_anim_lottie_pace_ms(12, 10_000);
        assert_eq!(xg_anim_max_sticker_inits_per_frame(10_000), 1);
        xg_anim_notify_scroll(10_000);
        assert_eq!(xg_anim_max_sticker_inits_per_frame(10_040), 0);
        assert!(!xg_anim_can_start_media_decode(10_040));

        // Minimized completely blocks new decoder startup.
        xg_anim_set_window_minimized(true);
        assert_eq!(xg_anim_max_sticker_inits_per_frame(10_500), 0);
        assert!(!xg_anim_can_start_media_decode(10_500));

        xg_anim_set_window_minimized(false);
        xg_anim_notify_scroll(0);
        xg_anim_lottie_pace_ms(0, 11_000);
        xg_anim_quantize_emoji_ms(11_000, 11_016, 0);
    }
}
