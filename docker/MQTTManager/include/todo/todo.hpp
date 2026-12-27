#ifndef MQTT_MANAGER_TODO_HPP
#define MQTT_MANAGER_TODO_HPP

#include "protobuf_nspanel.pb.h"
#include <cstdint>
#include <entity/entity.hpp>
#include <mutex>
#include <nlohmann/json.hpp>
#include <protobuf_nspanel_entity.pb.h>
#include <string>
#include <string_view>
#include <vector>

/**
 * A Home Assistant to-do list. It follows the list through a todo/item/subscribe subscription and publishes the
 * items as NSPanelEntityState.todo. Only Home Assistant controls to-do lists.
 */
class TodoEntity : public MqttManagerEntity {
public:
  static constexpr size_t max_items = 40;
  static constexpr size_t max_summary_bytes = 120;

  TodoEntity(uint32_t todo_id);
  ~TodoEntity();

  void reload_config();

  uint16_t get_room_id();
  std::string get_name();
  std::string get_home_assistant_name();

  uint16_t get_id();
  MQTT_MANAGER_ENTITY_TYPE get_type();
  MQTT_MANAGER_ENTITY_CONTROLLER get_controller();
  bool can_toggle();
  void toggle();
  std::string_view get_icon();
  uint16_t get_icon_color();
  uint16_t get_icon_active_color();
  std::string get_mqtt_state_topic();

  /**
   * Callback for NSPanelMQTTManagerCommand protobuf received from MQTT.
   */
  void command_callback(NSPanelMQTTManagerCommand &command);

  /**
   * Publish the current state retained on the state topic.
   */
  void send_state_update_to_nspanel();

  // The handle of the Home Assistant subscription, 0 if there is none. For tests.
  long get_subscription_handle();

  // Pure helpers, public for tests.
  static std::string cut_utf8(const std::string &text, size_t max_bytes);
  static std::string parse_icon(const std::string &description);
  // Parses a due value. Returns false if it is not a date or a datetime.
  static bool parse_due(const std::string &due, int64_t &unix_seconds, bool &is_date);

private:
  struct Item {
    std::string uid;
    std::string summary; // Already cut
    bool completed = false;
    std::string icon;
    int64_t due = 0;
    bool due_is_date = false;
  };

  bool _load_home_assistant_config();
  // Reads the settings of _home_assistant_name, so call it after _load_home_assistant_config().
  void _load_sound_settings();
  void _subscribe();
  void _unsubscribe();
  void _on_subscription_event(bool success, const nlohmann::json &event);

  uint32_t _id;
  std::string _name;
  uint16_t _room_id = 0;
  MQTT_MANAGER_ENTITY_CONTROLLER _controller = MQTT_MANAGER_ENTITY_CONTROLLER::HOME_ASSISTANT;
  std::string _home_assistant_name;

  // The list's sound settings (web_todolist), the same in every room, guarded by _mutex. Defaults apply without a row.
  std::string _added_sound;
  std::string _reminder_sound;
  int32_t _reminder_interval_minutes = 15;
  int32_t _pin_seconds = 60;

  std::mutex _mutex; // Guards everything below, the subscription callback runs on the websocket thread.
  long _subscription_handle = 0;
  bool _available = false;
  std::vector<Item> _items;
  int32_t _open_count = 0;
  NSPanelEntityState _last_state;
  bool _has_published = false;
};

#endif // !MQTT_MANAGER_TODO_HPP
