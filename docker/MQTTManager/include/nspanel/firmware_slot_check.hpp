#ifndef MQTT_MANAGER_FIRMWARE_SLOT_CHECK
#define MQTT_MANAGER_FIRMWARE_SLOT_CHECK

#include "nspanel/nspanel_model.hpp"
#include <cstdint>
#include <fmt/format.h>
#include <optional>
#include <string>

/**
 * The size gate for firmware updates. A panel writes the image to the OTA slot that is not running and refuses, before it
 * erases anything, one that does not fit. The manager does the same check first, so that the user is told why nothing
 * happens, in the log and in the web UI, instead of finding a failed update in the panel's log.
 */
namespace firmware_slot {

// Each OTA slot of an original_sonoff panel on the v1 partition table (partitions.csv: ota_0 and ota_1 are 0x1B0000).
// Firmware that predates the BuildInfo field update_slot_size does not report its slot, and every sonoff panel that does
// not report one is on this table. The other models have other partition tables (the ESP32-P4's slots are 4 MB), so for
// them an unreported size means no check.
inline constexpr uint64_t SONOFF_V1_UPDATE_SLOT_SIZE = 0x1B0000;

/**
 * The size of the slot the next firmware update goes to, or nullopt when it is unknown and no check should be made.
 * @param model: The model the panel registered as (an unrecognised id is registered as sonoff).
 * @param chip: BuildInfo.chip, empty when unreported. A sonoff panel is an ESP32: another chip means the model id is
 *   not to be trusted, so its slot is not guessed either.
 * @param reported: BuildInfo.update_slot_size, 0 when unreported.
 */
inline std::optional<uint64_t> update_slot_size(MQTT_MANAGER_NSPANEL_MODEL model, const std::string &chip, uint32_t reported) {
  if (reported != 0) {
    return reported;
  }
  if (model == MQTT_MANAGER_NSPANEL_MODEL::SONOFF && (chip.empty() || chip == "esp32")) {
    return SONOFF_V1_UPDATE_SLOT_SIZE;
  }
  return std::nullopt;
}

/**
 * Whether an image of `image_size` bytes fits a slot of `slot_size`. An unknown size on either side fits: a check
 * that cannot be made never blocks an update.
 */
inline bool fits(std::optional<uint64_t> image_size, std::optional<uint64_t> slot_size) {
  return !image_size || !slot_size || *image_size <= *slot_size;
}

inline std::string too_large_message(const std::string &panel_name, uint64_t image_size, uint64_t slot_size, bool slot_reported) {
  return fmt::format("Firmware update not sent to NSPanel '{}': the staged firmware is {} bytes ({:.1f} KB) but the panel's update slot is {} bytes ({:.1f} KB){}. "
                     "Stage a smaller firmware image to update this panel.",
                     panel_name, image_size, image_size / 1024.0, slot_size, slot_size / 1024.0, slot_reported ? "" : " (assumed, the panel does not report it)");
}

} // namespace firmware_slot

#endif
