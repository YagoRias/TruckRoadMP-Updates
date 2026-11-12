#pragma once

#include <string>

namespace TruckRoad {

/// Zeroes every wear / damage value of the truck and of the attached trailer inside a
/// plaintext SII save.
///
/// The vehicle condition lives in the `wear` / `damage` blocks of the truck and the trailer,
/// so clearing them and loading the save again (quickload) gives the driver an undamaged
/// vehicle. Returns the number of values that were set to 0 (0 = nothing was changed).
int ZeroVehicleWearInSii(std::string& content);

} // namespace TruckRoad
