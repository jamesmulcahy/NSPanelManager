#ifndef MQTT_MANAGER_ENTITY_LOAD_ERROR
#define MQTT_MANAGER_ENTITY_LOAD_ERROR

#include <boost/stacktrace.hpp>
#include <cstdint>
#include <exception>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>
#include <string>

namespace entity_load_error {

// "22::Downstairs", or just "22" when the row could not be read and the name is not known.
inline std::string describe(uint32_t id, const std::string &friendly_name) {
  return friendly_name.empty() ? std::to_string(id) : std::to_string(id) + "::" + friendly_name;
}

/**
 * Log that an entity could not be loaded, naming it so the row can be found from the log alone.
 * `type_name` is how the entity type reads in a sentence, e.g. "thermostat".
 */
inline void log_failure(const std::string &type_name, uint32_t id, const std::string &friendly_name, const std::exception &e) {
  SPDLOG_ERROR("Failed to load {} {}: {}. Skipping it.", type_name, describe(id, friendly_name), e.what());
  SPDLOG_DEBUG("Stacktrace: {}", boost::stacktrace::to_string(boost::stacktrace::stacktrace()));
}

/**
 * True if entity_data has no "controller" or it is a string. Otherwise logs the bad value, naming the entity, and returns false.
 * `type_name` starts a sentence, e.g. "Thermostat". `consequence` ends the message, e.g. "Skipping it."
 */
inline bool controller_is_string_or_absent(const nlohmann::json &entity_data, const std::string &type_name, uint32_t id, const std::string &friendly_name, const std::string &consequence) {
  if (!entity_data.contains("controller") || entity_data["controller"].is_string()) {
    return true;
  }
  SPDLOG_ERROR("{} {} has controller {}, expected a string. {}", type_name, describe(id, friendly_name), entity_data["controller"].dump(), consequence);
  return false;
}

} // namespace entity_load_error

#endif
