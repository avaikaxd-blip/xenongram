use std::sync::atomic::{AtomicU32, Ordering};

pub const CPU_FLAG_SSE41: u32 = 1 << 0;
pub const CPU_FLAG_SSE42: u32 = 1 << 1;
pub const CPU_FLAG_AVX: u32 = 1 << 2;
pub const CPU_FLAG_AVX2: u32 = 1 << 3;
pub const CPU_FLAG_FMA: u32 = 1 << 4;
pub const CPU_FLAG_BMI2: u32 = 1 << 5;
pub const CPU_FLAG_POPCNT: u32 = 1 << 6;
pub const CPU_FLAG_AES: u32 = 1 << 7;
const CPU_FLAG_INIT: u32 = 1 << 31;

static CACHED_FLAGS: AtomicU32 = AtomicU32::new(0);

#[inline]
pub fn detect_cpu_flags() -> u32 {
    let cached = CACHED_FLAGS.load(Ordering::Relaxed);
    if (cached & CPU_FLAG_INIT) != 0 {
        return cached & !CPU_FLAG_INIT;
    }
    let mut flags = 0u32;
    #[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
    {
        if std::is_x86_feature_detected!("sse4.1") {
            flags |= CPU_FLAG_SSE41;
        }
        if std::is_x86_feature_detected!("sse4.2") {
            flags |= CPU_FLAG_SSE42;
        }
        if std::is_x86_feature_detected!("avx") {
            flags |= CPU_FLAG_AVX;
        }
        if std::is_x86_feature_detected!("avx2") {
            flags |= CPU_FLAG_AVX2;
        }
        if std::is_x86_feature_detected!("fma") {
            flags |= CPU_FLAG_FMA;
        }
        if std::is_x86_feature_detected!("bmi2") {
            flags |= CPU_FLAG_BMI2;
        }
        if std::is_x86_feature_detected!("popcnt") {
            flags |= CPU_FLAG_POPCNT;
        }
        if std::is_x86_feature_detected!("aes") {
            flags |= CPU_FLAG_AES;
        }
    }
    CACHED_FLAGS.store(flags | CPU_FLAG_INIT, Ordering::Release);
    flags
}

#[inline(always)]
pub fn has_avx2() -> bool {
    (detect_cpu_flags() & CPU_FLAG_AVX2) != 0
}

#[inline(always)]
pub fn has_sse41() -> bool {
    (detect_cpu_flags() & CPU_FLAG_SSE41) != 0
}

#[no_mangle]
pub extern "C" fn xg_cpu_simd_flags() -> u32 {
    detect_cpu_flags()
}

#[no_mangle]
pub extern "C" fn xg_cpu_simd_summary(out_buf: *mut u8, out_cap: usize) -> usize {
    if out_buf.is_null() || out_cap == 0 {
        return 0;
    }
    let flags = detect_cpu_flags();
    let mut parts: Vec<&'static str> = Vec::with_capacity(8);
    if (flags & CPU_FLAG_AVX2) != 0 {
        parts.push("AVX2");
    } else if (flags & CPU_FLAG_AVX) != 0 {
        parts.push("AVX");
    }
    if (flags & CPU_FLAG_FMA) != 0 {
        parts.push("FMA");
    }
    if (flags & CPU_FLAG_BMI2) != 0 {
        parts.push("BMI2");
    }
    if (flags & CPU_FLAG_SSE42) != 0 {
        parts.push("SSE4.2");
    } else if (flags & CPU_FLAG_SSE41) != 0 {
        parts.push("SSE4.1");
    }
    if (flags & CPU_FLAG_POPCNT) != 0 {
        parts.push("POPCNT");
    }
    if (flags & CPU_FLAG_AES) != 0 {
        parts.push("AES-NI");
    }
    let summary = if parts.is_empty() {
        "Rust Fat-LTO · Scalar SIMD".to_string()
    } else {
        format!("Rust Fat-LTO · {}", parts.join(" + "))
    };
    let bytes = summary.as_bytes();
    let copy_len = bytes.len().min(out_cap.saturating_sub(1));
    unsafe {
        std::ptr::copy_nonoverlapping(bytes.as_ptr(), out_buf, copy_len);
        *out_buf.add(copy_len) = 0;
    }
    copy_len
}
