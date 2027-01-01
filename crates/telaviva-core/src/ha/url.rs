//! Home Assistant addresses: the normalized form that the settings hold, the rule that turns what
//! the user types into it, and the WebSocket address that a session opens. The rules are in
//! specs/archived/home-assistant-sensors/contracts.md (Normalized address).

use std::net::{Ipv4Addr, Ipv6Addr};

/// Longest normalized address, in bytes. This is the settings limit.
pub(crate) const MAX_URL_BYTES: usize = 300;
// Longest host name, in bytes, and longest label of one.
const MAX_HOST_BYTES: usize = 253;
const MAX_LABEL_BYTES: usize = 63;
// Port of an address typed without a scheme.
const SCHEMELESS_PORT: u16 = 8123;
const WEBSOCKET_PATH: &str = "/api/websocket";

/// Turns what the user typed into the normalized address, or None when the input is refused.
/// Surrounding spaces and one trailing `/` are ignored. Without a scheme the scheme is `http` and
/// the port is 8123 unless given. A port equal to the scheme's default (80 or 443) is left out.
pub(crate) fn normalize(input: &str) -> Option<String> {
    let trimmed = input.trim();
    let text = trimmed.strip_suffix('/').unwrap_or(trimmed);
    let (scheme, authority, scheme_given) = match text.split_once("://") {
        Some((scheme, rest)) => (scheme.to_ascii_lowercase(), rest, true),
        None => ("http".to_owned(), text, false),
    };
    let scheme_port = match scheme.as_str() {
        "http" => 80,
        "https" => 443,
        _ => return None,
    };
    let (host, port) = split_authority(authority)?;
    let port = match port {
        Some(port) => port,
        None if scheme_given => scheme_port,
        None => SCHEMELESS_PORT,
    };
    let host = normalize_host(host)?;
    let url = if port == scheme_port {
        format!("{scheme}://{host}")
    } else {
        format!("{scheme}://{host}:{port}")
    };
    (url.len() <= MAX_URL_BYTES).then_some(url)
}

/// True when `text` is already in the normalized form, so the settings may hold it as it is.
pub(crate) fn is_normalized(text: &str) -> bool {
    normalize(text).as_deref() == Some(text)
}

/// The WebSocket address of a normalized address: the scheme becomes `ws` or `wss`, and the API
/// path is added.
pub(crate) fn websocket_address(url: &str) -> String {
    let address = match url.strip_prefix("https://") {
        Some(rest) => format!("wss://{rest}"),
        None => format!("ws://{}", url.strip_prefix("http://").unwrap_or(url)),
    };
    format!("{address}{WEBSOCKET_PATH}")
}

/// Splits `host[:port]` or `[ipv6][:port]`. The port is None when absent; it is never 0.
fn split_authority(authority: &str) -> Option<(&str, Option<u16>)> {
    let refused =
        |c: char| c.is_whitespace() || c.is_control() || matches!(c, '@' | '/' | '?' | '#');
    if authority.chars().any(refused) {
        return None;
    }
    let (host, rest) = if authority.starts_with('[') {
        let end = authority.find(']')?;
        authority.split_at(end + 1)
    } else {
        match authority.find(':') {
            Some(colon) => authority.split_at(colon),
            None => (authority, ""),
        }
    };
    if host.is_empty() {
        return None;
    }
    let port = if rest.is_empty() {
        None
    } else {
        let digits = rest.strip_prefix(':')?;
        if digits.is_empty() || !digits.bytes().all(|b| b.is_ascii_digit()) {
            return None;
        }
        match digits.parse::<u16>().ok()? {
            0 => return None,
            port => Some(port),
        }
    };
    Some((host, port))
}

/// Lower-cases a host name, or writes an IP address in its canonical form. A bracketed IPv6
/// address is written in brackets.
fn normalize_host(host: &str) -> Option<String> {
    if let Some(inner) = host.strip_prefix('[') {
        let literal = inner.strip_suffix(']')?;
        let address: Ipv6Addr = literal.parse().ok()?;
        return Some(format!("[{address}]"));
    }
    if host.len() > MAX_HOST_BYTES {
        return None;
    }
    let lower = host.to_ascii_lowercase();
    if let Ok(address) = lower.parse::<Ipv4Addr>() {
        return Some(address.to_string());
    }
    let valid = lower.split('.').all(valid_label);
    valid.then_some(lower)
}

/// One label of a host name: letters, digits, `-` and `_`, not starting or ending with `-`.
fn valid_label(label: &str) -> bool {
    (1..=MAX_LABEL_BYTES).contains(&label.len())
        && !label.starts_with('-')
        && !label.ends_with('-')
        && label
            .bytes()
            .all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || matches!(b, b'-' | b'_'))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn text_without_a_scheme_is_http_on_port_8123() {
        assert_eq!(
            normalize("homeassistant.local").as_deref(),
            Some("http://homeassistant.local:8123")
        );
        assert_eq!(
            normalize("192.168.1.10").as_deref(),
            Some("http://192.168.1.10:8123")
        );
    }

    #[test]
    fn a_port_typed_without_a_scheme_is_kept_and_80_is_left_out() {
        assert_eq!(
            normalize("homeassistant.local:8124").as_deref(),
            Some("http://homeassistant.local:8124")
        );
        assert_eq!(normalize("host:80").as_deref(), Some("http://host"));
    }

    #[test]
    fn a_scheme_without_a_port_uses_the_schemes_default_port() {
        assert_eq!(normalize("http://host").as_deref(), Some("http://host"));
        assert_eq!(normalize("https://host").as_deref(), Some("https://host"));
        assert_eq!(
            normalize("https://host:443").as_deref(),
            Some("https://host")
        );
        assert_eq!(
            normalize("http://host:443").as_deref(),
            Some("http://host:443")
        );
        assert_eq!(
            normalize("https://host:80").as_deref(),
            Some("https://host:80")
        );
        assert_eq!(
            normalize("http://host:8123").as_deref(),
            Some("http://host:8123")
        );
    }

    #[test]
    fn scheme_and_host_are_lower_case_and_one_trailing_slash_is_ignored() {
        assert_eq!(
            normalize("  HTTP://HomeAssistant.Local:8123/  ").as_deref(),
            Some("http://homeassistant.local:8123")
        );
        assert_eq!(normalize("http://host/").as_deref(), Some("http://host"));
        assert_eq!(normalize("http://host//"), None);
    }

    #[test]
    fn ipv6_hosts_are_bracketed_and_written_in_canonical_form() {
        assert_eq!(normalize("[::1]").as_deref(), Some("http://[::1]:8123"));
        assert_eq!(
            normalize("http://[0:0:0:0:0:0:0:1]:8123").as_deref(),
            Some("http://[::1]:8123")
        );
        assert_eq!(
            normalize("https://[FE80::1]").as_deref(),
            Some("https://[fe80::1]")
        );
        // An IPv6 address needs its brackets, because the colon is also the port separator.
        assert_eq!(normalize("::1"), None);
        assert_eq!(normalize("fe80::1"), None);
    }

    #[test]
    fn ipv4_addresses_are_kept() {
        assert_eq!(
            normalize("http://10.0.0.5:8123").as_deref(),
            Some("http://10.0.0.5:8123")
        );
    }

    #[test]
    fn refused_inputs_are_none() {
        let refused = [
            "",
            "   ",
            "/",
            "ws://host",
            "wss://host",
            "ftp://host",
            "http://",
            "http://host/path",
            "http://host?x=1",
            "http://host#fragment",
            "http://user@host",
            "http://user:secret@host",
            "http://host:0",
            "http://host:65536",
            "http://host:",
            "http://host:abc",
            "http://host:-1",
            "http://host:8123:9000",
            "http://[::1",
            "http://[::1]x",
            "http://[zz]",
            "http://bad host",
            "http://exa%mple.com",
            "http://host.",
            "http://-host",
            "http://host-",
            "http://a..b",
            "http://ünïcode.example",
            "host:8123:9000",
        ];
        for input in refused {
            assert_eq!(normalize(input), None, "{input:?}");
        }
    }

    #[test]
    fn host_labels_and_the_host_length_are_limited() {
        let label_of_63 = "a".repeat(63);
        assert!(normalize(&format!("http://{label_of_63}.example")).is_some());
        let label_of_64 = "a".repeat(64);
        assert_eq!(normalize(&format!("http://{label_of_64}.example")), None);
        let long_host = vec!["abcdefghi"; 30].join(".");
        assert_eq!(normalize(&format!("http://{long_host}")), None);
    }

    #[test]
    fn normalized_addresses_are_fixed_points_within_the_limit() {
        let inputs = [
            "homeassistant.local",
            "HTTPS://[::FFFF:1.2.3.4]:443/",
            "http://192.168.1.10:8123",
            "https://ha.example.com:8443",
        ];
        for input in inputs {
            let once = normalize(input).expect("the input is accepted");
            assert_eq!(normalize(&once).as_deref(), Some(once.as_str()), "{input}");
            assert!(is_normalized(&once));
            assert!(once.len() <= MAX_URL_BYTES);
        }
    }

    #[test]
    fn is_normalized_needs_the_exact_normal_form() {
        assert!(is_normalized("http://host"));
        assert!(is_normalized("http://host:8123"));
        assert!(!is_normalized(" http://host"));
        assert!(!is_normalized("http://host/"));
        assert!(!is_normalized("http://HOST"));
        assert!(!is_normalized("http://host:80"));
        assert!(!is_normalized("host"));
        assert!(!is_normalized(""));
    }

    #[test]
    fn websocket_address_swaps_the_scheme_and_adds_the_api_path() {
        assert_eq!(
            websocket_address("http://homeassistant.local:8123"),
            "ws://homeassistant.local:8123/api/websocket"
        );
        assert_eq!(
            websocket_address("https://ha.example.com"),
            "wss://ha.example.com/api/websocket"
        );
        assert_eq!(
            websocket_address("http://[::1]:8123"),
            "ws://[::1]:8123/api/websocket"
        );
    }
}
