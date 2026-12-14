/// Passive Always-On Anti-Doxx Privacy Shield in Pure Rust (ZERO UI settings).
///   1) Strips tracking query parameters (`?si=`, `utm_*`, `fbclid`, `igsh`, `yclid`, etc.)
///      from opened and sent URLs while preserving functional query parameters (`v=`, `t=`, etc.).
///   2) Losslessly strips EXIF / GPS / XMP / IPTC / Camera / Comment metadata from outgoing
///      JPEG, PNG, and WebP images before upload, without re-encoding image pixels.
use crate::XgByteBuffer;
use std::slice;

fn is_tracking_param(key_lower: &str, host_lower: &str) -> bool {
    if key_lower.starts_with("utm_") || key_lower.starts_with("hsa_") {
        return true;
    }
    if matches!(
        key_lower,
        "si"
            | "pp"
            | "fbclid"
            | "gclid"
            | "gbraid"
            | "wbraid"
            | "dclid"
            | "srsltid"
            | "yclid"
            | "ymclid"
            | "ysclid"
            | "rb_clickid"
            | "mc_cid"
            | "mc_eid"
            | "igshid"
            | "igsh"
            | "_ga"
            | "_gl"
            | "_gac"
            | "is_from_webapp"
            | "sender_device"
            | "sender_web_id"
            | "tt_from"
            | "u_code"
            | "sec_uid"
            | "sec_user_id"
            | "share_app_id"
            | "share_author_id"
            | "share_link_id"
            | "share_item_id"
            | "social_sharing"
            | "checksum"
            | "ref_src"
            | "ref_url"
            | "rdt_cid"
            | "share_id"
            | "spm"
            | "aff_fcid"
            | "aff_fsk"
            | "aff_platform"
            | "terminal_id"
            | "asb"
            | "asb2"
            | "ved"
            | "ei"
            | "oq"
            | "gs_lcrp"
            | "gs_lp"
            | "sca_esv"
            | "etext"
            | "feature"
    ) {
        return true;
    }
    // Domain-scoped short tracking keys (never strip `t=` on YouTube timestamps or `s=` on search!).
    if (host_lower == "x.com"
        || host_lower.ends_with(".x.com")
        || host_lower == "twitter.com"
        || host_lower.ends_with(".twitter.com"))
        && matches!(key_lower, "s" | "t")
    {
        return true;
    }
    if (host_lower == "open.spotify.com" || host_lower.ends_with(".spotify.com"))
        && matches!(key_lower, "nd" | "context" | "pt")
    {
        return true;
    }
    if (host_lower == "vk.com" || host_lower.ends_with(".vk.com"))
        && matches!(key_lower, "from" | "ref")
    {
        return true;
    }
    false
}

fn extract_host_lower(url: &str) -> String {
    let after_scheme = if let Some(pos) = url.find("://") {
        &url[pos + 3..]
    } else {
        url
    };
    let end = after_scheme
        .find(|c| matches!(c, '/' | '?' | '#' | ':'))
        .unwrap_or(after_scheme.len());
    after_scheme[..end].to_ascii_lowercase()
}

pub fn clean_single_url(url: &str) -> Option<String> {
    let q_pos = url.find('?')?;
    let base = &url[..q_pos];
    let rest = &url[q_pos + 1..];
    let (query, frag) = match rest.find('#') {
        Some(h) => (&rest[..h], &rest[h..]),
        None => (rest, ""),
    };
    if query.is_empty() {
        return None;
    }

    let host_lower = extract_host_lower(base);
    let mut kept: Vec<&str> = Vec::new();
    let mut stripped_any = false;

    for pair in query.split('&') {
        if pair.is_empty() {
            continue;
        }
        let key = pair.split('=').next().unwrap_or("");
        let key_lower = key.to_ascii_lowercase();
        if is_tracking_param(&key_lower, &host_lower) {
            stripped_any = true;
        } else {
            kept.push(pair);
        }
    }

    if !stripped_any {
        return None;
    }

    let mut out = String::with_capacity(url.len());
    out.push_str(base);
    if !kept.is_empty() {
        out.push('?');
        for (i, p) in kept.iter().enumerate() {
            if i > 0 {
                out.push('&');
            }
            out.push_str(p);
        }
    }
    out.push_str(frag);
    Some(out)
}

fn clean_urls_in_text(text: &str) -> Option<String> {
    if !text.contains('?') || (!text.contains("http://") && !text.contains("https://")) {
        return None;
    }
    let bytes = text.as_bytes();
    let mut out = String::with_capacity(text.len());
    let mut changed = false;
    let mut pos = 0usize;

    while pos < bytes.len() {
        let rem = &text[pos..];
        let next_http = rem.find("http://");
        let next_https = rem.find("https://");
        let rel = match (next_http, next_https) {
            (Some(a), Some(b)) => a.min(b),
            (Some(a), None) => a,
            (None, Some(b)) => b,
            (None, None) => {
                out.push_str(rem);
                break;
            }
        };
        let start = pos + rel;
        out.push_str(&text[pos..start]);

        let mut end = start;
        for (idx, ch) in text[start..].char_indices() {
            if ch.is_whitespace() || matches!(ch, '<' | '>' | '"' | '\'' | '`') {
                end = start + idx;
                break;
            }
            end = start + idx + ch.len_utf8();
        }
        // Trim trailing sentence punctuation that is not part of the URL.
        let mut clean_end = end;
        while clean_end > start {
            let last = text[start..clean_end].chars().next_back().unwrap();
            if matches!(last, '.' | ',' | ';' | '!' | ')' | ']') {
                clean_end -= last.len_utf8();
            } else {
                break;
            }
        }
        let candidate = &text[start..clean_end];
        if let Some(cleaned) = clean_single_url(candidate) {
            out.push_str(&cleaned);
            changed = true;
        } else {
            out.push_str(candidate);
        }
        out.push_str(&text[clean_end..end]);
        pos = end;
    }

    if changed { Some(out) } else { None }
}

/// Cleans tracking parameters from a single URL. Returns empty buffer if unchanged.
#[no_mangle]
pub extern "C" fn xg_antidoxx_clean_url_utf8(ptr: *const u8, len: usize) -> XgByteBuffer {
    if ptr.is_null() || len == 0 {
        return XgByteBuffer::empty();
    }
    let raw = unsafe { slice::from_raw_parts(ptr, len) };
    let Ok(s) = std::str::from_utf8(raw) else {
        return XgByteBuffer::empty();
    };
    match clean_single_url(s) {
        Some(cleaned) => XgByteBuffer::from_vec(cleaned.into_bytes()),
        None => XgByteBuffer::empty(),
    }
}

/// Cleans tracking parameters from all http(s) URLs inside arbitrary message text.
/// Returns empty buffer if nothing changed.
#[no_mangle]
pub extern "C" fn xg_antidoxx_clean_text_urls_utf8(ptr: *const u8, len: usize) -> XgByteBuffer {
    if ptr.is_null() || len == 0 {
        return XgByteBuffer::empty();
    }
    let raw = unsafe { slice::from_raw_parts(ptr, len) };
    let Ok(s) = std::str::from_utf8(raw) else {
        return XgByteBuffer::empty();
    };
    match clean_urls_in_text(s) {
        Some(cleaned) => XgByteBuffer::from_vec(cleaned.into_bytes()),
        None => XgByteBuffer::empty(),
    }
}

fn strip_jpeg_metadata(data: &[u8]) -> Option<Vec<u8>> {
    if data.len() < 4 || data[0] != 0xFF || data[1] != 0xD8 {
        return None;
    }
    let mut out = Vec::with_capacity(data.len());
    out.extend_from_slice(&data[0..2]); // SOI
    let mut i = 2usize;
    let mut stripped = false;

    while i + 1 < data.len() {
        // Skip any fill 0xFF bytes
        if data[i] != 0xFF {
            return None;
        }
        while i < data.len() && data[i] == 0xFF {
            i += 1;
        }
        if i >= data.len() {
            break;
        }
        let marker = data[i];
        i += 1;

        // Start of Scan (0xDA) or EOI (0xD9): copy rest verbatim!
        if marker == 0xDA {
            out.push(0xFF);
            out.push(marker);
            out.extend_from_slice(&data[i..]);
            return if stripped { Some(out) } else { None };
        }
        if marker == 0xD9 {
            out.push(0xFF);
            out.push(marker);
            return if stripped { Some(out) } else { None };
        }
        // Standalone markers (RST0..RST7, TEM)
        if (0xD0..=0xD7).contains(&marker) || marker == 0x01 {
            out.push(0xFF);
            out.push(marker);
            continue;
        }
        if i + 2 > data.len() {
            return None;
        }
        let seg_len = u16::from_be_bytes([data[i], data[i + 1]]) as usize;
        if seg_len < 2 || i + seg_len > data.len() {
            return None;
        }
        let payload = &data[i + 2..i + seg_len];

        // Strip APP1 (EXIF / GPS / XMP), APP3..APP15 (IPTC/Adobe/MakerNotes), COM (0xFE),
        // and non-ICC APP2 chunks. Keep APP0 (JFIF) and APP2 ICC_PROFILE so colors never shift!
        let drop_segment = if marker == 0xFE || marker == 0xE1 || (0xE3..=0xEF).contains(&marker) {
            true
        } else if marker == 0xE2 {
            !payload.starts_with(b"ICC_PROFILE\0")
        } else {
            false
        };

        if drop_segment {
            stripped = true;
        } else {
            out.push(0xFF);
            out.push(marker);
            out.extend_from_slice(&data[i..i + seg_len]);
        }
        i += seg_len;
    }

    if stripped { Some(out) } else { None }
}

fn strip_png_metadata(data: &[u8]) -> Option<Vec<u8>> {
    const PNG_SIG: &[u8; 8] = b"\x89PNG\r\n\x1a\n";
    if data.len() < 12 || &data[..8] != PNG_SIG {
        return None;
    }
    let mut out = Vec::with_capacity(data.len());
    out.extend_from_slice(PNG_SIG);
    let mut i = 8usize;
    let mut stripped = false;

    while i + 12 <= data.len() {
        let len = u32::from_be_bytes([data[i], data[i + 1], data[i + 2], data[i + 3]]) as usize;
        let total = 12usize.checked_add(len)?;
        if i.checked_add(total)? > data.len() {
            return None;
        }
        let ctype = &data[i + 4..i + 8];
        let drop_chunk = matches!(
            ctype,
            b"eXIf" | b"tEXt" | b"zTXt" | b"iTXt" | b"tIME"
        );
        if drop_chunk {
            stripped = true;
        } else {
            out.extend_from_slice(&data[i..i + total]);
        }
        i += total;
        if ctype == b"IEND" {
            break;
        }
    }

    if stripped { Some(out) } else { None }
}

fn strip_webp_metadata(data: &[u8]) -> Option<Vec<u8>> {
    if data.len() < 12 || &data[0..4] != b"RIFF" || &data[8..12] != b"WEBP" {
        return None;
    }
    let mut out = Vec::with_capacity(data.len());
    out.extend_from_slice(&data[0..12]);
    let mut i = 12usize;
    let mut stripped = false;
    let mut vp8x_flags_pos: Option<usize> = None;

    while i + 8 <= data.len() {
        let fourcc = &data[i..i + 4];
        let clen = u32::from_le_bytes([data[i + 4], data[i + 5], data[i + 6], data[i + 7]]) as usize;
        let padded = clen.checked_add(clen & 1)?;
        let total = 8usize.checked_add(padded)?;
        if i.checked_add(total)? > data.len() {
            return None;
        }
        if fourcc == b"EXIF" || fourcc == b"XMP " {
            stripped = true;
        } else {
            if fourcc == b"VP8X" && clen >= 10 {
                vp8x_flags_pos = Some(out.len() + 8);
            }
            out.extend_from_slice(&data[i..i + total]);
        }
        i += total;
    }

    if !stripped {
        return None;
    }
    if let Some(pos) = vp8x_flags_pos {
        // Clear VP8X EXIF (bit 3 = 0x08) and XMP (bit 2 = 0x04) metadata flags.
        out[pos] &= !(0x08 | 0x04);
    }
    let riff_size = (out.len().saturating_sub(8)) as u32;
    out[4..8].copy_from_slice(&riff_size.to_le_bytes());
    Some(out)
}

/// Losslessly strips EXIF / GPS / XMP / IPTC / Camera / Text metadata from JPEG, PNG, or WebP.
/// Returns empty `XgByteBuffer` if the data is not a supported image or has no metadata to strip.
#[no_mangle]
pub extern "C" fn xg_antidoxx_strip_image_metadata(
    data: *const u8,
    len: usize,
) -> XgByteBuffer {
    if data.is_null() || len < 12 {
        return XgByteBuffer::empty();
    }
    let bytes = unsafe { slice::from_raw_parts(data, len) };
    let cleaned = if bytes[0] == 0xFF && bytes[1] == 0xD8 {
        strip_jpeg_metadata(bytes)
    } else if bytes.starts_with(b"\x89PNG\r\n\x1a\n") {
        strip_png_metadata(bytes)
    } else if bytes.starts_with(b"RIFF") && &bytes[8..12] == b"WEBP" {
        strip_webp_metadata(bytes)
    } else {
        None
    };
    match cleaned {
        Some(v) => XgByteBuffer::from_vec(v),
        None => XgByteBuffer::empty(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn url_tracker_stripping_keeps_functional_params() {
        assert_eq!(
            clean_single_url("https://youtu.be/dQw4w9WgXcQ?si=abc123&t=42").as_deref(),
            Some("https://youtu.be/dQw4w9WgXcQ?t=42")
        );
        assert_eq!(
            clean_single_url("https://www.instagram.com/reel/XYZ/?igsh=secret123#top").as_deref(),
            Some("https://www.instagram.com/reel/XYZ/#top")
        );
        assert_eq!(
            clean_single_url("https://x.com/user/status/123?s=20&t=trackme").as_deref(),
            Some("https://x.com/user/status/123")
        );
        // Clean URL with no trackers returns None (zero allocation fast path).
        assert_eq!(clean_single_url("https://www.youtube.com/watch?v=abc&t=15"), None);
    }

    #[test]
    fn text_url_cleaning_handles_embedded_links() {
        let msg = "Смотри видео https://youtu.be/abc?si=tracker99&t=10 и фото https://example.com/?utm_source=tg&id=7!";
        let cleaned = clean_urls_in_text(msg).unwrap();
        assert_eq!(
            cleaned,
            "Смотри видео https://youtu.be/abc?t=10 и фото https://example.com/?id=7!"
        );
    }

    #[test]
    fn jpeg_png_webp_metadata_strip_is_lossless() {
        // Synthetic JPEG: SOI + APP0(JFIF) + APP1(Exif GPS) + APP2(ICC_PROFILE) + COM + SOS + data + EOI
        let mut jpg = vec![0xFF, 0xD8];
        jpg.extend_from_slice(&[0xFF, 0xE0, 0x00, 0x06, b'J', b'F', b'I', b'F']);
        jpg.extend_from_slice(&[0xFF, 0xE1, 0x00, 0x08, b'E', b'x', b'i', b'f', 0, 0]);
        jpg.extend_from_slice(&[0xFF, 0xE2, 0x00, 0x0F]);
        jpg.extend_from_slice(b"ICC_PROFILE\0X");
        jpg.extend_from_slice(&[0xFF, 0xFE, 0x00, 0x06, b'h', b'i', b'd', b'e']);
        jpg.extend_from_slice(&[0xFF, 0xDA, 0x00, 0x02, 0x11, 0x22, 0xFF, 0xD9]);
        let clean_jpg = strip_jpeg_metadata(&jpg).unwrap();
        assert!(clean_jpg.windows(4).any(|w| w == b"JFIF"));
        assert!(clean_jpg.windows(11).any(|w| w == b"ICC_PROFILE"));
        assert!(!clean_jpg.windows(4).any(|w| w == b"Exif"));
        assert!(!clean_jpg.windows(4).any(|w| w == b"hide"));

        // Synthetic PNG with IHDR + eXIf + tEXt + IDAT + IEND
        let mk_chunk = |tag: &[u8; 4], payload: &[u8]| -> Vec<u8> {
            let mut c = Vec::new();
            c.extend_from_slice(&(payload.len() as u32).to_be_bytes());
            c.extend_from_slice(tag);
            c.extend_from_slice(payload);
            c.extend_from_slice(&[0, 0, 0, 0]); // dummy CRC
            c
        };
        let mut png = b"\x89PNG\r\n\x1a\n".to_vec();
        png.extend_from_slice(&mk_chunk(b"IHDR", &[0; 13]));
        png.extend_from_slice(&mk_chunk(b"eXIf", b"GPS_SECRET"));
        png.extend_from_slice(&mk_chunk(b"tEXt", b"Author\0Leak"));
        png.extend_from_slice(&mk_chunk(b"IDAT", &[1, 2, 3]));
        png.extend_from_slice(&mk_chunk(b"IEND", &[]));
        let clean_png = strip_png_metadata(&png).unwrap();
        assert!(clean_png.windows(4).any(|w| w == b"IHDR"));
        assert!(clean_png.windows(4).any(|w| w == b"IDAT"));
        assert!(!clean_png.windows(4).any(|w| w == b"eXIf"));
        assert!(!clean_png.windows(4).any(|w| w == b"tEXt"));

        // Synthetic WebP with VP8X + EXIF + VP8
        let mut webp = Vec::new();
        webp.extend_from_slice(b"RIFF");
        webp.extend_from_slice(&0u32.to_le_bytes());
        webp.extend_from_slice(b"WEBP");
        webp.extend_from_slice(b"VP8X");
        webp.extend_from_slice(&10u32.to_le_bytes());
        webp.extend_from_slice(&[0x0C, 0, 0, 0, 0, 0, 0, 0, 0, 0]); // EXIF|XMP bits set
        webp.extend_from_slice(b"EXIF");
        webp.extend_from_slice(&4u32.to_le_bytes());
        webp.extend_from_slice(b"GPS!");
        webp.extend_from_slice(b"VP8 ");
        webp.extend_from_slice(&4u32.to_le_bytes());
        webp.extend_from_slice(&[9, 8, 7, 6]);
        let rlen = (webp.len() - 8) as u32;
        webp[4..8].copy_from_slice(&rlen.to_le_bytes());
        let clean_webp = strip_webp_metadata(&webp).unwrap();
        assert!(!clean_webp.windows(4).any(|w| w == b"EXIF"));
        assert!(clean_webp.windows(4).any(|w| w == b"VP8 "));
        assert_eq!(clean_webp[20] & 0x0C, 0);
    }
}
