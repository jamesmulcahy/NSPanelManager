#include "todo/todo.hpp"
#include "entity/entity_load_error.hpp"
#include "command_manager/command_manager.hpp"
#include "database_manager/database_manager.hpp"
#include "entity/entity_icons.hpp"
#include "entity_manager/entity_manager.hpp"
#include "home_assistant_manager/home_assistant_manager.hpp"
#include "mqtt_manager/mqtt_manager.hpp"
#include "mqtt_manager_config/mqtt_manager_config.hpp"
#include "nspanel/nspanel.hpp"
#include "room/room.hpp"
#include <algorithm>
#include <boost/bind.hpp>
#include <cctype>
#include <utility>
#include <ctime>
#include <fmt/format.h>
#include <google/protobuf/util/message_differencer.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace {

// Days since 1970-01-01 of a civil date (proleptic Gregorian).
int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

bool read_digits(const std::string &text, size_t &pos, size_t count, int &value) {
  if (pos + count > text.size()) {
    return false;
  }
  value = 0;
  for (size_t i = 0; i < count; i++) {
    if (!std::isdigit(static_cast<unsigned char>(text[pos + i]))) {
      return false;
    }
    value = value * 10 + (text[pos + i] - '0');
  }
  pos += count;
  return true;
}

bool expect_char(const std::string &text, size_t &pos, char c) {
  if (pos < text.size() && text[pos] == c) {
    pos++;
    return true;
  }
  return false;
}

} // namespace

TodoEntity::TodoEntity(uint32_t todo_id) {
  this->_id = todo_id;
  auto row = database_manager::database.get<database_manager::Entity>(this->_id);
  this->_name = row.friendly_name;
  this->_room_id = row.room_id;
  this->_controller = MQTT_MANAGER_ENTITY_CONTROLLER::HOME_ASSISTANT;
  this->_load_sound_settings();

  CommandManager::attach_callback(boost::bind(&TodoEntity::command_callback, this, _1));

  if (this->_load_home_assistant_config()) {
    SPDLOG_DEBUG("Loaded to-do list {}::{}, home assistant entity ID: {}", this->_id, this->_name, this->_home_assistant_name);
    this->_subscribe();
  }
  this->send_state_update_to_nspanel();
}

TodoEntity::~TodoEntity() {
  SPDLOG_DEBUG("Destructor for to-do list {}::{} called.", this->_id, this->_name);
  this->_unsubscribe();
  this->_signal_entity_destroyed();
  CommandManager::detach_callback(boost::bind(&TodoEntity::command_callback, this, _1));
}

void TodoEntity::_load_sound_settings() {
  nlohmann::json entity_data;
  try {
    entity_data = database_manager::database.get<database_manager::Entity>(this->_id).get_entity_data_json();
  } catch (const std::exception &e) {
    SPDLOG_WARN("To-do list {}::{} has unreadable entity data, using default sounds: {}", this->_id, this->_name, e.what());
    entity_data = nlohmann::json::object();
  }
  auto read_string = [&](const char *key) -> std::string {
    if (!entity_data.is_object() || !entity_data.contains(key)) {
      return "";
    }
    if (!entity_data[key].is_string()) {
      SPDLOG_WARN("To-do list {}::{} has a '{}' that is not a string. Using no sound.", this->_id, this->_name, key);
      return "";
    }
    return entity_data[key].get<std::string>();
  };
  auto read_int = [&](const char *key, int32_t default_value, int32_t min, int32_t max) -> int32_t {
    if (!entity_data.is_object() || !entity_data.contains(key)) {
      return default_value;
    }
    const auto &value = entity_data[key];
    if (!value.is_number_integer()) {
      SPDLOG_WARN("To-do list {}::{} has a '{}' that is not an integer. Using {}.", this->_id, this->_name, key, default_value);
      return default_value;
    }
    int64_t number = value.get<int64_t>();
    if (number < min || number > max) {
      int32_t clamped = static_cast<int32_t>(std::clamp<int64_t>(number, min, max));
      SPDLOG_WARN("To-do list {}::{} has a '{}' of {}, outside {}-{}. Using {}.", this->_id, this->_name, key, number, min, max, clamped);
      return clamped;
    }
    return static_cast<int32_t>(number);
  };
  std::string added_sound = read_string("added_sound");
  std::string reminder_sound = read_string("reminder_sound");
  int32_t interval = read_int("reminder_interval_minutes", 15, 1, 240);
  int32_t pin = read_int("pin_seconds", 60, 0, 600);

  std::lock_guard<std::mutex> lock_guard(this->_mutex);
  this->_added_sound = std::move(added_sound);
  this->_reminder_sound = std::move(reminder_sound);
  this->_reminder_interval_minutes = interval;
  this->_pin_seconds = pin;
}

bool TodoEntity::_load_home_assistant_config() {
  auto row = database_manager::database.get<database_manager::Entity>(this->_id);
  nlohmann::json entity_data = row.get_entity_data_json();

  if (!entity_load_error::controller_is_string_or_absent(entity_data, "To-do list", this->_id, this->_name, "It will not be available.")) {
    this->_home_assistant_name.clear();
    return false;
  }
  if (entity_data.contains("controller") && entity_data["controller"].get<std::string>() != "home_assistant") {
    SPDLOG_ERROR("To-do list {}::{} is not controlled by Home Assistant, which is the only supported controller.", this->_id, this->_name);
    this->_home_assistant_name.clear();
    return false;
  }
  if (!entity_data.contains("home_assistant_name") || !entity_data["home_assistant_name"].is_string()) {
    SPDLOG_ERROR("No Home Assistant name defined for to-do list {}::{}", this->_id, this->_name);
    this->_home_assistant_name.clear();
    return false;
  }
  this->_home_assistant_name = entity_data["home_assistant_name"];
  if (this->_home_assistant_name.rfind("todo.", 0) != 0) {
    SPDLOG_ERROR("Unknown type of Home Assistant entity '{}' for to-do list {}::{}. Expected todo.*.", this->_home_assistant_name, this->_id, this->_name);
    this->_home_assistant_name.clear();
    return false;
  }
  return true;
}

void TodoEntity::_subscribe() {
  std::string entity_id = this->_home_assistant_name;
  long handle = HomeAssistantManager::subscribe({{"type", "todo/item/subscribe"}, {"entity_id", entity_id}},
                                                [this](bool success, const nlohmann::json &event) { this->_on_subscription_event(success, event); });
  std::lock_guard<std::mutex> lock_guard(this->_mutex);
  this->_subscription_handle = handle;
}

void TodoEntity::_unsubscribe() {
  long handle;
  {
    std::lock_guard<std::mutex> lock_guard(this->_mutex);
    handle = std::exchange(this->_subscription_handle, 0);
  }
  if (handle != 0) {
    HomeAssistantManager::unsubscribe(handle);
  }
}

void TodoEntity::reload_config() {
  auto row = database_manager::database.get<database_manager::Entity>(this->_id);
  this->_name = row.friendly_name;
  this->_room_id = row.room_id;
  this->_load_sound_settings();

  std::string previous_name = this->_home_assistant_name;
  bool loaded = this->_load_home_assistant_config();
  bool unavailable;
  {
    std::lock_guard<std::mutex> lock_guard(this->_mutex);
    unavailable = !this->_available;
  }
  // An unavailable list is subscribed again so that saving the config recovers it without waiting for the retry.
  if (!loaded || previous_name != this->_home_assistant_name || unavailable) {
    this->_unsubscribe();
    {
      std::lock_guard<std::mutex> lock_guard(this->_mutex);
      this->_available = false;
      this->_items.clear();
      this->_open_count = 0;
    }
    if (loaded) {
      this->_subscribe();
    }
  }
  this->send_state_update_to_nspanel();
}

std::string TodoEntity::cut_utf8(const std::string &text, size_t max_bytes) {
  if (text.size() <= max_bytes) {
    return text;
  }
  size_t end = max_bytes;
  // Step back off a continuation byte (10xxxxxx) so the cut is before a whole character.
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
    end--;
  }
  return text.substr(0, end);
}

std::string TodoEntity::parse_icon(const std::string &description) {
  size_t start = description.find_first_not_of(" \t\r\n");
  if (start == std::string::npos) {
    return "";
  }
  size_t end = description.find_first_of(" \t\r\n", start);
  std::string token = description.substr(start, end == std::string::npos ? std::string::npos : end - start);
  if (token.size() <= 4 || token.compare(0, 4, "mdi:") != 0) {
    return "";
  }
  for (size_t i = 4; i < token.size(); i++) {
    char c = token[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
      return "";
    }
  }
  return token.substr(4);
}

bool TodoEntity::parse_due(const std::string &due, int64_t &unix_seconds, bool &is_date) {
  size_t pos = 0;
  int year, month, day;
  if (!read_digits(due, pos, 4, year) || !expect_char(due, pos, '-') || !read_digits(due, pos, 2, month) || !expect_char(due, pos, '-') || !read_digits(due, pos, 2, day)) {
    return false;
  }
  if (month < 1 || month > 12 || day < 1 || day > 31) {
    return false;
  }

  if (pos == due.size()) {
    // A date: local midnight of that date.
    std::tm tm = {};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_isdst = -1;
    time_t t = std::mktime(&tm);
    if (t == static_cast<time_t>(-1)) {
      return false;
    }
    unix_seconds = static_cast<int64_t>(t);
    is_date = true;
    return true;
  }

  int hour, minute, second = 0;
  if (!(expect_char(due, pos, 'T') || expect_char(due, pos, ' ')) || !read_digits(due, pos, 2, hour) || !expect_char(due, pos, ':') || !read_digits(due, pos, 2, minute)) {
    return false;
  }
  if (expect_char(due, pos, ':')) {
    if (!read_digits(due, pos, 2, second)) {
      return false;
    }
    if (pos < due.size() && due[pos] == '.') { // Fraction of a second
      pos++;
      while (pos < due.size() && std::isdigit(static_cast<unsigned char>(due[pos]))) {
        pos++;
      }
    }
  }
  if (hour > 23 || minute > 59 || second > 60) {
    return false;
  }

  is_date = false;
  if (pos == due.size()) {
    // No offset: the time is local.
    std::tm tm = {};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = second;
    tm.tm_isdst = -1;
    time_t t = std::mktime(&tm);
    if (t == static_cast<time_t>(-1)) {
      return false;
    }
    unix_seconds = static_cast<int64_t>(t);
    return true;
  }

  int64_t offset_seconds = 0;
  if (due[pos] == 'Z' || due[pos] == 'z') {
    pos++;
  } else if (due[pos] == '+' || due[pos] == '-') {
    int sign = due[pos] == '-' ? -1 : 1;
    pos++;
    int offset_hours, offset_minutes = 0;
    if (!read_digits(due, pos, 2, offset_hours)) {
      return false;
    }
    expect_char(due, pos, ':');
    if (pos < due.size() && !read_digits(due, pos, 2, offset_minutes)) {
      return false;
    }
    offset_seconds = sign * (offset_hours * 3600 + offset_minutes * 60);
  } else {
    return false;
  }
  if (pos != due.size()) {
    return false;
  }

  unix_seconds = days_from_civil(year, month, day) * 86400 + hour * 3600 + minute * 60 + second - offset_seconds;
  return true;
}

void TodoEntity::_on_subscription_event(bool success, const nlohmann::json &event) {
  {
    std::lock_guard<std::mutex> lock_guard(this->_mutex);
    if (!success) {
      // HomeAssistantManager logs the refusal and tries again until Home Assistant accepts it.
      SPDLOG_DEBUG("Subscription to Home Assistant to-do list {} for {}::{} failed: {}", this->_home_assistant_name, this->_id, this->_name, event.dump());
      this->_available = false;
      this->_items.clear();
      this->_open_count = 0;
    } else if (!event.is_object() || !event.contains("items") || !event["items"].is_array()) {
      SPDLOG_WARN("To-do list {}::{} got an event without items from Home Assistant: {}", this->_id, this->_name, event.dump());
      return;
    } else {
      std::vector<Item> items;
      int32_t open_count = 0;
      for (const auto &json_item : event["items"]) {
        if (!json_item.is_object()) {
          continue;
        }
        bool completed = json_item.value("status", "") == "completed";
        if (!completed) {
          open_count++;
        }
        if (items.size() >= max_items) {
          continue; // Still counted as open above.
        }
        Item item;
        if (json_item.contains("uid") && json_item["uid"].is_string()) {
          item.uid = json_item["uid"];
        }
        if (json_item.contains("summary") && json_item["summary"].is_string()) {
          item.summary = cut_utf8(json_item["summary"].get<std::string>(), max_summary_bytes);
        }
        item.completed = completed;
        if (json_item.contains("description") && json_item["description"].is_string()) {
          item.icon = parse_icon(json_item["description"].get<std::string>());
        }
        if (json_item.contains("due") && json_item["due"].is_string()) {
          int64_t due = 0;
          bool is_date = false;
          if (parse_due(json_item["due"].get<std::string>(), due, is_date)) {
            item.due = due;
            item.due_is_date = is_date;
          } else {
            SPDLOG_WARN("To-do list {}::{} got an item with an unparsable due '{}'.", this->_id, this->_name, json_item["due"].get<std::string>());
          }
        }
        items.push_back(std::move(item));
      }
      this->_items = std::move(items);
      this->_open_count = open_count;
      this->_available = true;
    }
  }
  this->send_state_update_to_nspanel();
}

void TodoEntity::send_state_update_to_nspanel() {
  NSPanelEntityState state;
  {
    std::lock_guard<std::mutex> lock_guard(this->_mutex);
    NSPanelEntityState_Todo *todo = state.mutable_todo();
    todo->set_todo_id(this->_id);
    todo->set_name(this->_name);
    todo->set_available(this->_available);
    todo->set_open_count(this->_open_count);
    todo->set_added_sound(this->_added_sound);
    todo->set_reminder_sound(this->_reminder_sound);
    todo->set_reminder_interval_seconds(static_cast<uint32_t>(this->_reminder_interval_minutes) * 60);
    todo->set_pin_seconds(static_cast<uint32_t>(this->_pin_seconds));
    for (const Item &item : this->_items) {
      NSPanelEntityState_Todo_Item *proto_item = todo->add_items();
      proto_item->set_uid(item.uid);
      proto_item->set_summary(item.summary);
      proto_item->set_completed(item.completed);
      proto_item->set_icon(item.icon);
      proto_item->set_due(item.due);
      proto_item->set_due_is_date(item.due_is_date);
    }
    google::protobuf::util::MessageDifferencer differencer;
    if (this->_has_published && differencer.Equals(this->_last_state, state)) {
      SPDLOG_TRACE("Did not send state update for to-do list {}::{} as there were no changes.", this->_id, this->_name);
      return;
    }
    this->_last_state = state;
    this->_has_published = true;
  }
  SPDLOG_DEBUG("Sending updated state for to-do list {}::{} over MQTT.", this->_id, this->_name);
  MQTT_Manager::publish_protobuf(this->get_mqtt_state_topic(), state, true);
}

void TodoEntity::command_callback(NSPanelMQTTManagerCommand &command) {
  if (!command.has_todo_item_command() || static_cast<uint32_t>(command.todo_item_command().todo_id()) != this->_id) {
    return;
  }
  const auto &item_command = command.todo_item_command();
  const std::string uid = item_command.uid();
  const bool completed = item_command.completed();

  std::string summary;
  {
    std::lock_guard<std::mutex> lock_guard(this->_mutex);
    for (const Item &item : this->_items) {
      if (item.uid == uid) {
        summary = item.summary;
        break;
      }
    }
  }
  if (this->_home_assistant_name.empty()) {
    SPDLOG_WARN("Got item command for to-do list {}::{} but it has no Home Assistant entity.", this->_id, this->_name);
    return;
  }
  SPDLOG_DEBUG("Received command from NSPanel to set item '{}' of to-do list {}::{} to {}.", uid, this->_id, this->_name, completed ? "completed" : "needs_action");

  // The panel that sent it, and the room of this list. Looked up now, the callback may run on another thread.
  nlohmann::json event_data = {
      {"panel_id", command.nspanel_id()},
      {"panel_name", ""},
      {"panel_mac", ""},
      {"room_id", this->_room_id},
      {"room_name", ""},
      {"entity_id", this->_home_assistant_name},
      {"todo_id", this->_id},
      {"uid", uid},
      {"summary", summary},
      {"completed", completed},
  };
  if (auto panel = EntityManager::get_nspanel_by_id(command.nspanel_id())) {
    event_data["panel_name"] = (*panel)->get_name();
    event_data["panel_mac"] = (*panel)->get_mac();
  }
  if (auto room = EntityManager::get_room(this->_room_id)) {
    event_data["room_name"] = (*room)->get_name();
  }

  // todo.update_item returns no response, so the call is sent without return_response.
  nlohmann::json service_call = {
      {"type", "call_service"},
      {"domain", "todo"},
      {"service", "update_item"},
      {"target", {{"entity_id", this->_home_assistant_name}}},
      {"service_data", {{"item", uid}, {"status", completed ? "completed" : "needs_action"}}},
  };
  const uint32_t id = this->_id;
  HomeAssistantManager::send_command_with_response(service_call, [id, event_data](bool success, const nlohmann::json &result) {
    if (!success) {
      SPDLOG_WARN("Home Assistant failed todo.update_item for to-do list {}: {}", id, result.dump());
      return;
    }
    nlohmann::json event = {
        {"type", "fire_event"},
        {"event_type", "nspanel_todo_item_toggled"},
        {"event_data", event_data},
    };
    HomeAssistantManager::send_json(event);
  });
}

uint16_t TodoEntity::get_room_id() {
  return this->_room_id;
}

std::string TodoEntity::get_name() {
  return this->_name;
}

std::string TodoEntity::get_home_assistant_name() {
  return this->_home_assistant_name;
}

uint16_t TodoEntity::get_id() {
  return this->_id;
}

MQTT_MANAGER_ENTITY_TYPE TodoEntity::get_type() {
  return MQTT_MANAGER_ENTITY_TYPE::TODO;
}

MQTT_MANAGER_ENTITY_CONTROLLER TodoEntity::get_controller() {
  return this->_controller;
}

bool TodoEntity::can_toggle() {
  return false;
}

void TodoEntity::toggle() {
}

std::string_view TodoEntity::get_icon() {
  return "";
}

uint16_t TodoEntity::get_icon_color() {
  return GUI_Colors::icon_color_off;
}

uint16_t TodoEntity::get_icon_active_color() {
  return GUI_Colors::icon_color_off;
}

std::string TodoEntity::get_mqtt_state_topic() {
  std::string manager_address = MqttManagerConfig::get_setting_with_default<std::string>(MQTT_MANAGER_SETTING::MANAGER_ADDRESS);
  return fmt::format("nspanel/mqttmanager_{}/entities/todos/{}/state", manager_address, this->get_id());
}

long TodoEntity::get_subscription_handle() {
  std::lock_guard<std::mutex> lock_guard(this->_mutex);
  return this->_subscription_handle;
}
