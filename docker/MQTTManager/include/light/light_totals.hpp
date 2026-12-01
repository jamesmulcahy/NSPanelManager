#ifndef MQTT_MANAGER_LIGHT_TOTALS_H
#define MQTT_MANAGER_LIGHT_TOTALS_H

#include "light/light.hpp"
#include "mqtt_manager_config/mqtt_manager_config.hpp"
#include <algorithm>
#include <cstdint>

// What the lights of one group (or of all the room's lights) add up to in the room status.
struct LightTotals {
  uint16_t num_lights = 0;
  uint16_t num_lights_on = 0;
  // Of the lights that are on:
  uint64_t brightness = 0;
  uint64_t color_temperature = 0;
  uint16_t num_color_temperature_lights = 0;

  void add(Light &light) {
    this->num_lights++;
    if (light.get_state()) {
      this->num_lights_on++;
      this->brightness += light.get_brightness();
      if (light.can_color_temperature()) {
        this->color_temperature += light.get_color_temperature();
        this->num_color_temperature_lights++;
      }
    }
  }

  // The average brightness of the lights that are on, 0 when none is.
  int32_t average_brightness() const {
    return this->num_lights_on > 0 ? this->brightness / this->num_lights_on : 0;
  }

  // The average colour temperature of the lights that are on, in percent from warm to cool (or the
  // reverse if the setting says so). 0 when no light that is on has one.
  int32_t average_color_temperature_percent() const {
    if (this->num_lights_on == 0 || this->num_color_temperature_lights == 0) {
      return 0;
    }
    uint32_t min_kelvin = MqttManagerConfig::get_setting_with_default<uint32_t>(MQTT_MANAGER_SETTING::COLOR_TEMP_MIN);
    uint32_t max_kelvin = MqttManagerConfig::get_setting_with_default<uint32_t>(MQTT_MANAGER_SETTING::COLOR_TEMP_MAX);
    float average_kelvin = (float)this->color_temperature / this->num_color_temperature_lights;
    average_kelvin -= min_kelvin;
    average_kelvin = std::max(average_kelvin, 0.0f);
    uint8_t kelvin_pct = std::min((average_kelvin / (max_kelvin - min_kelvin)) * 100, 100.0f);
    if (MqttManagerConfig::get_setting_with_default<bool>(MQTT_MANAGER_SETTING::REVERSE_COLOR_TEMP)) {
      kelvin_pct = 100 - kelvin_pct;
    }
    return kelvin_pct;
  }
};

#endif // !MQTT_MANAGER_LIGHT_TOTALS_H
