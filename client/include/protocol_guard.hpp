#pragma once

/// Guards for the UNTRUSTED length / index fields of the chunked transfers
/// (vehicle customization blob and vehicle definition file).
///
/// Both packets carry a wire `uint16_t payload_len` and a wire `uint8_t`
/// chunk_index / chunk_count. The payload array itself only holds
/// `VEHICLE_*_CHUNK_SIZE` bytes, so an unvalidated `payload_len` (0..65535)
/// makes the receiver read far past the end of the packet buffer and write
/// the leaked memory into a .sii file on disk. A hostile chunk_index forces
/// a huge allocation as well (offset = chunk_index * chunk_size).
///
/// The helpers below are header only and free of any game/Windows dependency
/// so that they can be unit tested standalone (see
/// tools/test_interpolation_and_payload_guard.cpp).

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace TruckRoad {
namespace guard {

/// Clamps the untrusted wire payload length to the real capacity of the
/// payload array.
inline size_t clamp_payload_len(uint16_t wire_len, size_t capacity) {
    const size_t len = static_cast<size_t>(wire_len);
    return (std::min)(len, capacity);
}

/// Validates the chunk index / chunk count pair of a chunked transfer.
/// A chunk is only accepted when the announced count is within the protocol
/// maximum and the index lies inside the announced range.
inline bool validate_chunk_range(uint8_t chunk_index, uint8_t chunk_count, uint8_t max_chunks) {
    if (chunk_count == 0 || chunk_count > max_chunks) return false;
    if (chunk_index >= chunk_count) return false;
    return true;
}

/// Maximum number of bytes a chunked transfer may occupy (protocol maximum).
inline size_t max_blob_size(uint16_t chunk_size, uint8_t max_chunks) {
    return static_cast<size_t>(chunk_size) * static_cast<size_t>(max_chunks);
}

} // namespace guard
} // namespace TruckRoad
