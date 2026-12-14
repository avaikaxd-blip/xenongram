use std::fs::{self, File};
use std::io::Read;
use std::sync::atomic::{AtomicU64, Ordering};

use crate::simd_blur;

static CACHED_MEM_TOTAL_KB: AtomicU64 = AtomicU64::new(0);

fn read_total_ram_kb() -> u64 {
    let cached = CACHED_MEM_TOTAL_KB.load(Ordering::Relaxed);
    if cached != 0 {
        return cached;
    }
    let detected = fs::read_to_string("/proc/meminfo")
        .ok()
        .and_then(|s| {
            s.lines()
                .find_map(|line| line.strip_prefix("MemTotal:"))
                .and_then(|rest| rest.split_whitespace().next())
                .and_then(|n| n.parse::<u64>().ok())
        })
        .unwrap_or(3_200 * 1024);
    let _ = CACHED_MEM_TOTAL_KB.compare_exchange(
        0,
        detected.max(512 * 1024),
        Ordering::Relaxed,
        Ordering::Relaxed,
    );
    CACHED_MEM_TOTAL_KB.load(Ordering::Relaxed)
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct TierThresholds {
    trim_anon_kb: u64,
    trim_rss_kb: u64,
    unload_anon_kb: u64,
    unload_rss_kb: u64,
    heavy_anon_kb: u64,
    heavy_rss_kb: u64,
    deep_anon_kb: u64,
    deep_rss_kb: u64,
}

fn compute_tier_thresholds(total_ram_kb: u64, window_minimized: bool) -> TierThresholds {
    // Scale gently between constrained (<= 4 GiB) and roomy (>= 8 GiB) machines
    // while keeping active thresholds well above normal idle Qt + Telegram RSS (~220-340 MB),
    // preventing continuous cache thrashing and chat unloads during normal usage.
    let low_ram = total_ram_kb <= 4_500 * 1024;
    if window_minimized {
        if low_ram {
            TierThresholds {
                trim_anon_kb: 110 * 1024,
                trim_rss_kb: 200 * 1024,
                unload_anon_kb: 150 * 1024,
                unload_rss_kb: 250 * 1024,
                heavy_anon_kb: 175 * 1024,
                heavy_rss_kb: 280 * 1024,
                deep_anon_kb: 210 * 1024,
                deep_rss_kb: 330 * 1024,
            }
        } else {
            TierThresholds {
                trim_anon_kb: 140 * 1024,
                trim_rss_kb: 240 * 1024,
                unload_anon_kb: 190 * 1024,
                unload_rss_kb: 320 * 1024,
                heavy_anon_kb: 225 * 1024,
                heavy_rss_kb: 370 * 1024,
                deep_anon_kb: 270 * 1024,
                deep_rss_kb: 430 * 1024,
            }
        }
    } else if low_ram {
        TierThresholds {
            trim_anon_kb: 240 * 1024,
            trim_rss_kb: 390 * 1024,
            unload_anon_kb: 320 * 1024,
            unload_rss_kb: 490 * 1024,
            heavy_anon_kb: 380 * 1024,
            heavy_rss_kb: 560 * 1024,
            deep_anon_kb: 450 * 1024,
            deep_rss_kb: 640 * 1024,
        }
    } else {
        TierThresholds {
            trim_anon_kb: 320 * 1024,
            trim_rss_kb: 520 * 1024,
            unload_anon_kb: 440 * 1024,
            unload_rss_kb: 680 * 1024,
            heavy_anon_kb: 520 * 1024,
            heavy_rss_kb: 790 * 1024,
            deep_anon_kb: 620 * 1024,
            deep_rss_kb: 920 * 1024,
        }
    }
}

fn read_proc_stack(path: &str, buf: &mut [u8]) -> usize {
    let Ok(mut file) = File::open(path) else {
        return 0;
    };
    let mut total = 0usize;
    while total < buf.len() {
        match file.read(&mut buf[total..]) {
            Ok(0) | Err(_) => break,
            Ok(n) => total += n,
        }
    }
    total
}

fn parse_u64_ascii(bytes: &[u8]) -> Option<u64> {
    if bytes.is_empty() {
        return None;
    }
    let mut val: u64 = 0;
    for &b in bytes {
        if !b.is_ascii_digit() {
            return None;
        }
        val = val.checked_mul(10)?.checked_add((b - b'0') as u64)?;
    }
    Some(val)
}

#[no_mangle]
pub extern "C" fn xg_process_rss_kb() -> u64 {
    let mut buf = [0u8; 128];
    let n = read_proc_stack("/proc/self/statm", &mut buf);
    if n == 0 {
        return 0;
    }
    let slice = &buf[..n];
    let Some(resident_bytes) = slice
        .split(|b| b.is_ascii_whitespace())
        .filter(|tok| !tok.is_empty())
        .nth(1)
    else {
        return 0;
    };
    parse_u64_ascii(resident_bytes)
        .unwrap_or(0)
        .saturating_mul(4)
}

/// Reads real private anonymous heap memory (`RssAnon` in KiB) from `/proc/self/status`.
/// Unlike total RSS, this excludes read-only shared `.so` text/executable mappings (~120 MB).
#[no_mangle]
pub extern "C" fn xg_process_anon_kb() -> u64 {
    let mut buf = [0u8; 4096];
    let n = read_proc_stack("/proc/self/status", &mut buf);
    if n == 0 {
        return xg_process_rss_kb();
    }
    for line in buf[..n].split(|&b| b == b'\n') {
        if let Some(rest) = line.strip_prefix(b"RssAnon:") {
            if let Some(num_bytes) = rest
                .split(|b| b.is_ascii_whitespace())
                .find(|tok| !tok.is_empty())
            {
                if let Some(kb) = parse_u64_ascii(num_bytes) {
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
    crate::liquid_glass::release_glass_scratch();
}

static LAST_TRIM_MS: AtomicU64 = AtomicU64::new(u64::MAX);
static LAST_UNLOAD_MS: AtomicU64 = AtomicU64::new(u64::MAX);
static LAST_DEEP_MS: AtomicU64 = AtomicU64::new(u64::MAX);
static LAST_HEAVY_MS: AtomicU64 = AtomicU64::new(u64::MAX);

#[inline]
fn cooldown_elapsed(now_ms: u64, last_ms: u64, cooldown_ms: u64) -> bool {
    last_ms == u64::MAX || now_ms.saturating_sub(last_ms) >= cooldown_ms
}

fn evaluate_governor_actions(
    now_ms: u64,
    anon_kb: u64,
    rss_kb: u64,
    total_ram_kb: u64,
    window_minimized: bool,
    force_check: bool,
) -> u32 {
    let t = compute_tier_thresholds(total_ram_kb, window_minimized);

    let trim_hit = anon_kb >= t.trim_anon_kb || rss_kb >= t.trim_rss_kb;
    let unload_hit = anon_kb >= t.unload_anon_kb || rss_kb >= t.unload_rss_kb;
    let heavy_hit = anon_kb >= t.heavy_anon_kb || rss_kb >= t.heavy_rss_kb;
    let deep_hit = anon_kb >= t.deep_anon_kb || rss_kb >= t.deep_rss_kb;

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
                if window_minimized { 8_000 } else { 20_000 },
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
                if window_minimized { 15_000 } else { 35_000 },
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
                if window_minimized { 25_000 } else { 45_000 },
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
                if window_minimized { 15_000 } else { 30_000 },
            ))
    {
        LAST_HEAVY_MS.store(now_ms, Ordering::Relaxed);
        actions |= 8;
    }
    actions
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
    let total_ram_kb = read_total_ram_kb();
    evaluate_governor_actions(
        now_ms,
        anon_kb,
        rss_kb,
        total_ram_kb,
        window_minimized,
        force_check,
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    fn reset_timers() {
        LAST_TRIM_MS.store(u64::MAX, Ordering::Relaxed);
        LAST_UNLOAD_MS.store(u64::MAX, Ordering::Relaxed);
        LAST_DEEP_MS.store(u64::MAX, Ordering::Relaxed);
        LAST_HEAVY_MS.store(u64::MAX, Ordering::Relaxed);
    }

    #[test]
    fn normal_active_usage_does_not_thrash_caches() {
        reset_timers();
        // Typical Qt + Xenongram idle desktop usage (~180 MB anon / 310 MB RSS) on 3.2 GiB RAM.
        let actions = evaluate_governor_actions(10_000, 180 * 1024, 310 * 1024, 3_200 * 1024, false, false);
        assert_eq!(actions, 0);
    }

    #[test]
    fn pressure_triggers_and_respects_cooldowns() {
        reset_timers();
        let a1 = evaluate_governor_actions(10_000, 500 * 1024, 700 * 1024, 3_200 * 1024, false, false);
        assert_eq!(a1, 1 | 2 | 4 | 8);

        // Immediately afterwards, cooldown blocks repeated thrashing.
        let a2 = evaluate_governor_actions(15_000, 500 * 1024, 700 * 1024, 3_200 * 1024, false, false);
        assert_eq!(a2, 0);

        // After 25s (>20s trim cooldown, <35s unload), only trim triggers.
        let a3 = evaluate_governor_actions(35_000, 500 * 1024, 700 * 1024, 3_200 * 1024, false, false);
        assert_eq!(a3, 1);
    }

    #[test]
    fn minimized_uses_tighter_thresholds() {
        reset_timers();
        let actions = evaluate_governor_actions(10_000, 230 * 1024, 350 * 1024, 3_200 * 1024, true, false);
        assert_eq!(actions, 1 | 2 | 4 | 8);
    }

    #[test]
    fn high_ram_tier_triggers_much_earlier_than_legacy_gigabyte_cap() {
        reset_timers();
        let active = evaluate_governor_actions(10_000, 640 * 1024, 940 * 1024, 16_000 * 1024, false, false);
        assert_eq!(active, 1 | 2 | 4 | 8);

        reset_timers();
        let minimized = evaluate_governor_actions(20_000, 280 * 1024, 440 * 1024, 16_000 * 1024, true, false);
        assert_eq!(minimized, 1 | 2 | 4 | 8);
    }
}
