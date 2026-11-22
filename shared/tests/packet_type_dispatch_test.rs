// Regression tests for the `PacketType::from(u8)` dispatch table.
//
// The dedicated server dispatches incoming packets with `PacketType::from(data[4])`
// (server/src/main.rs). Every packet type that has a matching arm on the server
// side must therefore be reachable through the conversion, otherwise the packet
// silently lands in the `Unknown` bucket and is never relayed.

use truckroad_shared::packet::PacketType;

#[test]
fn test_vehicle_customization_is_dispatchable() {
    assert_eq!(PacketType::from(0x10), PacketType::VehicleCustomization);
}

#[test]
fn test_server_notice_is_dispatchable() {
    assert_eq!(PacketType::from(0x11), PacketType::ServerNotice);
}

#[test]
fn test_vehicle_definition_is_dispatchable() {
    assert_eq!(PacketType::from(0x12), PacketType::VehicleDefinition);
}

#[test]
fn test_ticket_request_is_dispatchable() {
    // 0x13: istemci sunucudan imzalı session ticket ister.
    assert_eq!(PacketType::from(0x13), PacketType::TicketRequest);
}

#[test]
fn test_world_events_and_regional_weather_are_dispatchable() {
    assert_eq!(PacketType::from(0x14), PacketType::RoadEventSync);
    assert_eq!(PacketType::from(0x15), PacketType::RoadEventDespawn);
    assert_eq!(PacketType::from(0x16), PacketType::RegionalWeatherSync);
}

#[test]
fn test_live_directory_packets_are_dispatchable() {
    assert_eq!(PacketType::from(0x17), PacketType::LiveDirectoryQuery);
    assert_eq!(PacketType::from(0x18), PacketType::LiveDirectoryResponse);
}

#[test]
fn test_undefined_values_stay_unknown() {
    // 0x13..=0x18 artık tanımlı; 0x19 ve üzeri hâlâ bilinmiyor.
    assert_eq!(PacketType::from(0x19), PacketType::Unknown);
    assert_eq!(PacketType::from(0x7F), PacketType::Unknown);
    assert_eq!(PacketType::from(0xFF), PacketType::Unknown);
}

#[test]
fn test_zero_is_unknown() {
    assert_eq!(PacketType::from(0x00), PacketType::Unknown);
}

#[test]
fn test_every_defined_packet_type_round_trips() {
    let expected = [
        (0x01u8, PacketType::HandshakeRequest),
        (0x02, PacketType::HandshakeResponse),
        (0x03, PacketType::Ping),
        (0x04, PacketType::Pong),
        (0x05, PacketType::PlayerSync),
        (0x06, PacketType::PlayerSpawn),
        (0x07, PacketType::PlayerDespawn),
        (0x08, PacketType::ChatMessage),
        (0x09, PacketType::Disconnect),
        (0x0A, PacketType::VoiceData),
        (0x0B, PacketType::AdminCommand),
        (0x0C, PacketType::WorldStateSync),
        (0x0D, PacketType::AiTrafficSync),
        (0x0E, PacketType::PlayerTuning),
        (0x0F, PacketType::WorldStateQuery),
        (0x10, PacketType::VehicleCustomization),
        (0x11, PacketType::ServerNotice),
        (0x12, PacketType::VehicleDefinition),
        (0x13, PacketType::TicketRequest),
        (0x14, PacketType::RoadEventSync),
        (0x15, PacketType::RoadEventDespawn),
        (0x16, PacketType::RegionalWeatherSync),
        (0x17, PacketType::LiveDirectoryQuery),
        (0x18, PacketType::LiveDirectoryResponse),
    ];

    let mut seen: Vec<PacketType> = Vec::new();

    for (raw, variant) in expected.iter() {
        let decoded = PacketType::from(*raw);
        assert_eq!(decoded, *variant, "0x{:02X} decoded to the wrong variant", raw);
        assert_ne!(
            decoded,
            PacketType::Unknown,
            "0x{:02X} must not fall into the Unknown bucket",
            raw
        );
        assert_eq!(
            *variant as u8, *raw,
            "the wire value of the variant must match the raw byte"
        );

        assert!(
            !seen.contains(&decoded),
            "0x{:02X} maps onto a variant that is already used",
            raw
        );
        seen.push(decoded);
    }

    // 24 distinct, non unknown packet types.
    assert_eq!(seen.len(), 24);
}
