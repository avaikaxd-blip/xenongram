use std::ffi::CStr;
use std::net::{IpAddr, SocketAddr, TcpStream};
use std::os::raw::c_char;
use std::thread;
use std::time::{Duration, Instant};

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct XgDcPingResult {
    pub dc_id: i32,
    pub min_us: i32,
    pub avg_us: i32,
    pub max_us: i32,
    pub jitter_us: i32,
    pub ok_count: i32,
    pub total_count: i32,
}

impl Default for XgDcPingResult {
    fn default() -> Self {
        Self {
            dc_id: 0,
            min_us: -1,
            avg_us: -1,
            max_us: -1,
            jitter_us: 0,
            ok_count: 0,
            total_count: 0,
        }
    }
}

const DEFAULT_DC_IPS: [(i32, &str, u16); 5] = [
    (1, "149.154.175.50", 443),
    (2, "149.154.167.51", 443),
    (3, "149.154.175.100", 443),
    (4, "149.154.167.91", 443),
    (5, "149.154.171.5", 443),
];

fn probe_single_dc(dc_id: i32, ip: &str, port: u16, samples: i32, timeout_ms: u64) -> XgDcPingResult {
    let mut res = XgDcPingResult {
        dc_id,
        total_count: samples.max(1),
        ..Default::default()
    };
    let parsed_ip: IpAddr = match ip.parse() {
        Ok(addr) => addr,
        Err(_) => return res,
    };
    let sock = SocketAddr::new(parsed_ip, if port == 0 { 443 } else { port });
    let timeout = Duration::from_millis(timeout_ms.clamp(250, 5000));

    let mut rtts: Vec<i64> = Vec::with_capacity(res.total_count as usize);
    for _ in 0..res.total_count {
        let start = Instant::now();
        if let Ok(stream) = TcpStream::connect_timeout(&sock, timeout) {
            let elapsed_us = start.elapsed().as_micros().min(i32::MAX as u128) as i64;
            drop(stream);
            rtts.push(elapsed_us.max(1));
        }
    }

    if rtts.is_empty() {
        return res;
    }

    let mut min_v = i64::MAX;
    let mut max_v = i64::MIN;
    let mut sum_v = 0i64;
    for &v in &rtts {
        if v < min_v {
            min_v = v;
        }
        if v > max_v {
            max_v = v;
        }
        sum_v += v;
    }
    let avg_v = sum_v / (rtts.len() as i64);
    let mut jitter_sum = 0i64;
    for i in 1..rtts.len() {
        jitter_sum += (rtts[i] - rtts[i - 1]).abs();
    }
    let jitter_v = if rtts.len() > 1 {
        jitter_sum / ((rtts.len() - 1) as i64)
    } else {
        0
    };

    res.min_us = min_v as i32;
    res.avg_us = avg_v as i32;
    res.max_us = max_v as i32;
    res.jitter_us = jitter_v as i32;
    res.ok_count = rtts.len() as i32;
    res
}

/// Concurrently probes Telegram DC1..DC5 via non-blocking TCP handshake RTT in microseconds.
/// `dc_ips` is optional (may be null or contain null entries to fall back to Telegram's built-in IPs).
#[no_mangle]
pub extern "C" fn xg_ping_telegram_dcs(
    dc_ips: *const *const c_char,
    dc_ports: *const u16,
    dc_count: usize,
    samples_per_dc: i32,
    timeout_ms: i32,
    out_results: *mut XgDcPingResult,
) -> usize {
    if out_results.is_null() || dc_count == 0 {
        return 0;
    }
    let count = dc_count.min(5);
    let samples = samples_per_dc.clamp(1, 5);
    let timeout = (timeout_ms.clamp(300, 4000)) as u64;

    let mut jobs: Vec<(i32, String, u16)> = Vec::with_capacity(count);
    for i in 0..count {
        let (def_id, def_ip, def_port) = DEFAULT_DC_IPS[i];
        let mut ip_str = def_ip.to_string();
        if !dc_ips.is_null() {
            let p = unsafe { *dc_ips.add(i) };
            if !p.is_null() {
                if let Ok(s) = unsafe { CStr::from_ptr(p) }.to_str() {
                    if !s.is_empty() {
                        ip_str = s.to_string();
                    }
                }
            }
        }
        let port = if !dc_ports.is_null() {
            let v = unsafe { *dc_ports.add(i) };
            if v > 0 { v } else { def_port }
        } else {
            def_port
        };
        jobs.push((def_id, ip_str, port));
    }

    let mut handles = Vec::with_capacity(count);
    for (dc_id, ip, port) in jobs {
        handles.push(thread::spawn(move || {
            probe_single_dc(dc_id, &ip, port, samples, timeout)
        }));
    }

    for (idx, h) in handles.into_iter().enumerate() {
        let r = h.join().unwrap_or(XgDcPingResult {
            dc_id: (idx as i32) + 1,
            total_count: samples,
            ..Default::default()
        });
        unsafe {
            *out_results.add(idx) = r;
        }
    }
    count
}
