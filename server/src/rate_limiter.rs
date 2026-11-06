use std::collections::HashMap;
use std::net::IpAddr;
use std::time::{Duration, Instant};

#[derive(Debug)]
struct IpTrafficRecord {
    packet_count: u32,
    handshake_count: u32,
    window_start: Instant,
    last_seen: Instant,
}

pub struct IpRateLimiter {
    pub max_packets_per_sec: u32,
    pub max_handshakes_per_sec: u32,
    records: HashMap<IpAddr, IpTrafficRecord>,
    last_cleanup: Instant,
}

impl IpRateLimiter {
    pub fn new(max_packets_per_sec: u32, max_handshakes_per_sec: u32) -> Self {
        Self {
            max_packets_per_sec,
            max_handshakes_per_sec,
            records: HashMap::with_capacity(256),
            last_cleanup: Instant::now(),
        }
    }

    /// Check if incoming packet from `ip` is within allowed rate limits.
    /// Returns `true` if accepted, `false` if rate limit exceeded (drop packet).
    pub fn check_packet(&mut self, ip: IpAddr, is_handshake: bool, now: Instant) -> bool {
        // Periodic cleanup of idle IPs every 15 seconds
        if now.duration_since(self.last_cleanup) >= Duration::from_secs(15) {
            self.last_cleanup = now;
            self.records.retain(|_, rec| now.duration_since(rec.last_seen) < Duration::from_secs(30));
        }

        let rec = self.records.entry(ip).or_insert_with(|| IpTrafficRecord {
            packet_count: 0,
            handshake_count: 0,
            window_start: now,
            last_seen: now,
        });

        rec.last_seen = now;

        // Reset 1-second sliding window
        if now.duration_since(rec.window_start) >= Duration::from_secs(1) {
            rec.packet_count = 0;
            rec.handshake_count = 0;
            rec.window_start = now;
        }

        rec.packet_count += 1;
        if is_handshake {
            rec.handshake_count += 1;
        }

        if rec.packet_count > self.max_packets_per_sec {
            return false;
        }

        if is_handshake && rec.handshake_count > self.max_handshakes_per_sec {
            return false;
        }

        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::Ipv4Addr;

    #[test]
    fn test_handshake_rate_limiting() {
        let mut limiter = IpRateLimiter::new(100, 3);
        let ip = IpAddr::V4(Ipv4Addr::new(192, 168, 1, 10));
        let now = Instant::now();

        // First 3 handshakes should be accepted
        assert!(limiter.check_packet(ip, true, now));
        assert!(limiter.check_packet(ip, true, now));
        assert!(limiter.check_packet(ip, true, now));

        // 4th handshake in same second should be rejected (flood blocked!)
        assert!(!limiter.check_packet(ip, true, now));
        assert!(!limiter.check_packet(ip, true, now));

        // After 1 second window resets, handshakes allowed again
        let next_sec = now + Duration::from_millis(1100);
        assert!(limiter.check_packet(ip, true, next_sec));
    }

    #[test]
    fn test_overall_packet_rate_limiting() {
        let mut limiter = IpRateLimiter::new(5, 5);
        let ip = IpAddr::V4(Ipv4Addr::new(10, 0, 0, 1));
        let now = Instant::now();

        for _ in 0..5 {
            assert!(limiter.check_packet(ip, false, now));
        }

        // 6th packet exceeds max_packets_per_sec
        assert!(!limiter.check_packet(ip, false, now));
    }
}
