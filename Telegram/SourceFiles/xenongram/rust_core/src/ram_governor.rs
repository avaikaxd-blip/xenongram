use std::fs;
use std::sync::atomic::{AtomicU64, Ordering};

use crate::simd_blur;

#[no_mangle]
pub extern "C" fn xg_process_rss_kb() -> u64 {
    let Ok(statm) = fs::read_to_string("/proc/self/statm") else {
        return 0;
    };
    let mut parts = statm.split_whitespace();
    let _total = parts.next();
    let Some(resident_pages_str) = parts.next() else {
        return 0;
    };
    let Ok(resident_pages) = resident_pages_str.parse::<u64>() else {
        return 0;
    };
    resident_pages.saturating_mul(4)
}

/// Reads real private anonymous heap memory (`RssAnon` in KiB) from `/proc/self/status`.
/// Unlike total RSS, this excludes read-only shared `.so` text/executable mappings (~120 MB).
#[no_mangle]
pub extern "C" fn xg_process_anon_kb() -> u64 {
    let Ok(status) = fs::read_to_string("/proc/self/status") else {
        return xg_process_rss_kb();
    };
    for line in status.lines() {
        if let Some(rest) = line.strip_prefix("RssAnon:") {
            if let Some(num_str) = rest.split_whitespace().next() {
                if let Ok(kb) = num_str.parse::<u64>() {
                    return kb;
                }
            }
        }
    }
    xg_process_rss_kb()
}

#[no_mangle]
pub extern "C" fn xg_release_thread_scratch() {
    simd_blur::release_blur_scratch();
}

static LAST_TRIM_MS: AtomicU64 = AtomicU64::new(u64::MAX);
static LAST_UNLOAD_MS: AtomicU64 = AtomicU64::new(u64::MAX);
static LAST_DEEP_MS: AtomicU64 = AtomicU64::new(u64::MAX);
static LAST_HEAVY_MS: AtomicU64 = AtomicU64::new(u64::MAX);

#[inline]
fn cooldown_elapsed(now_ms: u64, last_ms: u64, cooldown_ms: u64) -> bool {
    last_ms == u64::MAX || now_ms.saturating_sub(last_ms) >= cooldown_ms
}

/// Multi-tier Linux RAM governor.
/// Bitmask return:
///   bit 0 (1): trim pixmap cache, release Rust thread scratch, `malloc_trim(0)`
///   bit 1 (2): unload inactive chat histories & cached chat themes, trim backdrop cache
///   bit 2 (4): deep cleanup (aggressive backdrop/avatar/wallpaper cache clear + deferred delete)
///   bit 3 (8): unload off-screen heavy view parts in active session
#[no_mangle]
pub extern "C" fn xg_ram_governor_tick(
    now_ms: u64,
    window_minimized: bool,
    force_check: bool,
) -> u32 {
    let anon_kb = xg_process_anon_kb();
    let rss_kb = xg_process_rss_kb();

    // Dual metric: trigger if private heap (`anon_kb`) OR total RSS crosses tight low-RAM budgets.
    let trim_hit = if window_minimized {
        anon_kb >= 64 * 1024 || rss_kb >= 140 * 1024
    } else {
        anon_kb >= 110 * 1024 || rss_kb >= 210 * 1024
    };
    let unload_hit = if window_minimized {
        anon_kb >= 80 * 1024 || rss_kb >= 165 * 1024
    } else {
        anon_kb >= 145 * 1024 || rss_kb >= 250 * 1024
    };
    let deep_hit = if window_minimized {
        anon_kb >= 96 * 1024 || rss_kb >= 190 * 1024
    } else {
        anon_kb >= 180 * 1024 || rss_kb >= 290 * 1024
    };
    let heavy_hit = if window_minimized {
        anon_kb >= 72 * 1024 || rss_kb >= 155 * 1024
    } else {
        anon_kb >= 160 * 1024 || rss_kb >= 270 * 1024
    };

    let last_trim = LAST_TRIM_MS.load(Ordering::Relaxed);
    let last_unload = LAST_UNLOAD_MS.load(Ordering::Relaxed);
    let last_deep = LAST_DEEP_MS.load(Ordering::Relaxed);
    let last_heavy = LAST_HEAVY_MS.load(Ordering::Relaxed);

    let mut actions = 0u32;
    if force_check
        || (trim_hit
            && cooldown_elapsed(
                now_ms,
                last_trim,
                if window_minimized { 6_000 } else { 9_000 },
            ))
    {
        LAST_TRIM_MS.store(now_ms, Ordering::Relaxed);
        actions |= 1;
    }
    if (force_check && window_minimized)
        || (unload_hit
            && cooldown_elapsed(
                now_ms,
                last_unload,
                if window_minimized { 12_000 } else { 20_000 },
            ))
    {
        LAST_UNLOAD_MS.store(now_ms, Ordering::Relaxed);
        actions |= 2;
    }
    if (force_check && window_minimized)
        || (deep_hit
            && cooldown_elapsed(
                now_ms,
                last_deep,
                if window_minimized { 20_000 } else { 32_000 },
            ))
    {
        LAST_DEEP_MS.store(now_ms, Ordering::Relaxed);
        actions |= 4;
    }
    if (force_check && window_minimized)
        || (heavy_hit
            && cooldown_elapsed(
                now_ms,
                last_heavy,
                if window_minimized { 15_000 } else { 28_000 },
            ))
    {
        LAST_HEAVY_MS.store(now_ms, Ordering::Relaxed);
        actions |= 8;
    }
    actions
}
