#include "command_manager/command_manager.hpp"
#include "entity/entity.hpp"
#include "entity_manager/entity_manager.hpp"
#include "home_assistant_manager/home_assistant_manager.hpp"
#include "light/light.hpp"
#include "media_player/media_player.hpp"
#include "mqtt_manager/mqtt_manager.hpp"
#include "mqtt_manager_config/mqtt_manager_config.hpp"
#include "openhab_manager/openhab_manager.hpp"
#include "protobuf/protobuf_nspanel.pb.h"
#include "room/room_entities_page.hpp"
#include "scenes/scene.hpp"
#include <algorithm>
#include <boost/algorithm/string/classification.hpp>
#include <boost/algorithm/string/erase.hpp>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/bind.hpp>
#include <boost/bind/bind.hpp>
#include <boost/exception/exception.hpp>
#include <boost/range/algorithm_ext.hpp>
#include <boost/stacktrace.hpp>
#include <cstdint>
#include <database_manager/database_manager.hpp>
#include <google/protobuf/util/message_differencer.h>
#include <memory>
#include <mutex>
#include <netdb.h>
#include <nlohmann/json.hpp>
#include <optional>
#include <room/room.hpp>
#include <spdlog/spdlog.h>
#include <sqlite_orm/sqlite_orm.h>
#include <string>
#include <system_error>

namespace {

// The entity type a layout tile of the given kind refers to.
MQTT_MANAGER_ENTITY_TYPE entity_type_for_tile_kind(NSPanelRoomLayout_Tile_Kind kind) {
  switch (kind) {
  case NSPanelRoomLayout_Tile_Kind_LIGHT:
    return MQTT_MANAGER_ENTITY_TYPE::LIGHT;
  case NSPanelRoomLayout_Tile_Kind_SWITCH:
    return MQTT_MANAGER_ENTITY_TYPE::SWITCH_ENTITY;
  case NSPanelRoomLayout_Tile_Kind_BUTTON:
    return MQTT_MANAGER_ENTITY_TYPE::BUTTON;
  case NSPanelRoomLayout_Tile_Kind_MEDIA_PLAYER:
    return MQTT_MANAGER_ENTITY_TYPE::MEDIA_PLAYER;
  case NSPanelRoomLayout_Tile_Kind_COVER:
    return MQTT_MANAGER_ENTITY_TYPE::COVER;
  case NSPanelRoomLayout_Tile_Kind_THERMOSTAT:
    return MQTT_MANAGER_ENTITY_TYPE::THERMOSTAT;
  case NSPanelRoomLayout_Tile_Kind_SCENE:
    return MQTT_MANAGER_ENTITY_TYPE::SCENE;
  default:
    return MQTT_MANAGER_ENTITY_TYPE::ANY;
  }
}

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

} // namespace

Room::Room(uint32_t room_id) {
  SPDLOG_INFO("Initializing room with ID {}.", room_id);
  this->_id = room_id;
  this->reload_config();
  this->_send_status_updates = true;
  CommandManager::attach_callback(boost::bind(&Room::command_callback, this, _1));

  SPDLOG_INFO("No thread to handle room status updates for room {}::{} starting...", this->_id, this->_name);
  // Through a lambda: std::jthread only passes its stop_token to a callable that takes it first.
  this->_update_room_state_thread = std::jthread([this](std::stop_token stop_token) {
    this->_update_room_state(stop_token);
  });
}

Room::~Room() {
  // Stop the status update thread first, while everything it uses still exists. Stopping wakes it
  // from either of its waits, so this only waits for an update already being sent.
  {
    std::lock_guard<std::mutex> lock_guard(this->_tiles_mutex);
    for (boost::signals2::connection &connection : this->_entity_connections) {
      connection.disconnect();
    }
    this->_entity_connections.clear();
  }
  this->_update_room_state_thread.request_stop();
  if (this->_update_room_state_thread.get_id() == std::this_thread::get_id()) {
    // Nothing on the thread holds a reference to its own Room, so this should not happen. Joining
    // would throw, so leave the thread to finish by itself.
    SPDLOG_ERROR("Room {}::{} destroyed from its own status update thread, cannot wait for the thread to stop.", this->_id, this->_name);
    this->_update_room_state_thread.detach();
  } else if (this->_update_room_state_thread.joinable()) {
    this->_update_room_state_thread.join();
  }

  CommandManager::detach_callback(boost::bind(&Room::command_callback, this, _1));
  MQTT_Manager::clear_retain(this->_mqtt_state_topic); // Clear old state topic.
  std::string layout_topic;
  {
    std::lock_guard<std::mutex> lock_guard(this->_layout_mutex);
    layout_topic = this->_mqtt_layout_topic;
  }
  if (!layout_topic.empty()) {
    MQTT_Manager::clear_retain(layout_topic);
  }
  SPDLOG_INFO("Room {}::{} destroyed.", this->_id, this->_name);
}

void Room::reload_config() {
  try {
    SPDLOG_DEBUG("Loading room {}, trying to get settings from DB.", this->_id);
    try {
      auto db_room = database_manager::database.get<database_manager::Room>(this->_id);
      this->_name = db_room.friendly_name;
      this->_display_order = db_room.display_order;
      this->_mqtt_state_topic = fmt::format("nspanel/mqttmanager_{}/room/{}/state", MqttManagerConfig::get_setting_with_default<std::string>(MQTT_MANAGER_SETTING::MANAGER_ADDRESS), this->_id);
      this->_mqtt_temperature_state_topic = fmt::format("nspanel/mqttmanager_{}/room/{}/temperature_state", MqttManagerConfig::get_setting_with_default<std::string>(MQTT_MANAGER_SETTING::MANAGER_ADDRESS), this->_id);

      if (!db_room.room_temp_provider.empty() && !db_room.room_temp_sensor.empty()) {
        MQTT_MANAGER_ENTITY_CONTROLLER temperature_sensor_controller;
        if (db_room.room_temp_provider.compare("home_assistant") == 0) {
          temperature_sensor_controller = MQTT_MANAGER_ENTITY_CONTROLLER::HOME_ASSISTANT;
        } else if (db_room.room_temp_provider.compare("openhab") == 0) {
          temperature_sensor_controller = MQTT_MANAGER_ENTITY_CONTROLLER::OPENHAB;
        } else {
          SPDLOG_ERROR("Got unknown temperature provider for room temperature sensor. Provider '{}' is not suppored!", db_room.room_temp_provider);
        }

        // Selected sensor has changed, unsubscribe from the old one and subscribe to new one.
        if (temperature_sensor_controller != this->_room_temp_provider || db_room.room_temp_sensor.compare(this->_room_temp_sensor) != 0) {
          if (this->_room_temp_provider == MQTT_MANAGER_ENTITY_CONTROLLER::NONE) {
            // We have not subscribed to any temperature sensor so there is nothing to unsubscribe from.
          } else if (this->_room_temp_provider == MQTT_MANAGER_ENTITY_CONTROLLER::HOME_ASSISTANT) {
            HomeAssistantManager::detach_event_observer(this->_room_temp_sensor, boost::bind(&Room::_room_temperature_state_change_callback, this, _1));
          } else if (this->_room_temp_provider == MQTT_MANAGER_ENTITY_CONTROLLER::OPENHAB) {
            OpenhabManager::detach_event_observer(this->_room_temp_sensor, boost::bind(&Room::_room_temperature_state_change_callback, this, _1));
          } else {
            SPDLOG_ERROR("Got unknown temperature provider for room temperature sensor. Provider '{}' is not suppored!", static_cast<int>(this->_room_temp_provider));
          }

          this->_room_temp_provider = temperature_sensor_controller;
          this->_room_temp_sensor = db_room.room_temp_sensor;

          if (this->_room_temp_provider == MQTT_MANAGER_ENTITY_CONTROLLER::HOME_ASSISTANT) {
            HomeAssistantManager::attach_event_observer(this->_room_temp_sensor, boost::bind(&Room::_room_temperature_state_change_callback, this, _1));
          } else if (this->_room_temp_provider == MQTT_MANAGER_ENTITY_CONTROLLER::OPENHAB) {
            OpenhabManager::attach_event_observer(this->_room_temp_sensor, boost::bind(&Room::_room_temperature_state_change_callback, this, _1));
          } else {
            SPDLOG_ERROR("Got unknown temperature provider for room temperature sensor. Provider '{}' is not suppored!", static_cast<int>(this->_room_temp_provider));
          }
        }
      } else {
        if (this->_room_temp_provider == MQTT_MANAGER_ENTITY_CONTROLLER::NONE) {
          // We have not subscribed to any temperature sensor so there is nothing to unsubscribe from.
        } else if (this->_room_temp_provider == MQTT_MANAGER_ENTITY_CONTROLLER::HOME_ASSISTANT) {
          HomeAssistantManager::detach_event_observer(this->_room_temp_sensor, boost::bind(&Room::_room_temperature_state_change_callback, this, _1));
        } else if (this->_room_temp_provider == MQTT_MANAGER_ENTITY_CONTROLLER::OPENHAB) {
          OpenhabManager::detach_event_observer(this->_room_temp_sensor, boost::bind(&Room::_room_temperature_state_change_callback, this, _1));
        } else {
          SPDLOG_ERROR("Got unknown temperature provider for room temperature sensor. Provider '{}' is not suppored!", static_cast<int>(this->_room_temp_provider));
        }

        this->_room_temp_provider = MQTT_MANAGER_ENTITY_CONTROLLER::NONE;
        this->_room_temp_sensor.clear();
      }

      {
        std::lock_guard<std::mutex> mutex_guard(this->_entities_pages_mutex);
        SPDLOG_DEBUG("Loaded config for room {}::{}, loading room entity pages.", this->_id, this->_name);
        auto room_entities_pages = database_manager::database.get_all<database_manager::RoomEntitiesPage>(sqlite_orm::where(sqlite_orm::c(&database_manager::RoomEntitiesPage::room_id) == this->_id and sqlite_orm::c(&database_manager::RoomEntitiesPage::is_scenes_page) == false), sqlite_orm::order_by(&database_manager::RoomEntitiesPage::display_order).asc().collate_nocase());
        // Look for existing but removed RoomEntitiesPages and remove them from the list
        this->_entity_pages.erase(std::remove_if(this->_entity_pages.begin(), this->_entity_pages.end(), [&room_entities_pages](auto entity_page) {
                                    return std::find_if(room_entities_pages.begin(), room_entities_pages.end(), [&entity_page](auto room_entity_page) {
                                             return room_entity_page.id == entity_page->get_id();
                                           }) == room_entities_pages.end();
                                  }),
                                  this->_entity_pages.end());

        // Load new RoomEntitiesPages
        for (auto &entity_page : room_entities_pages) {
          bool found = false;
          for (auto &existing_entity_page : this->_entity_pages) {
            if (existing_entity_page->get_id() == entity_page.id) {
              found = true;
              break;
            }
          }

          if (!found) {
            this->_entity_pages.push_back(std::shared_ptr<RoomEntitiesPage>(new RoomEntitiesPage(entity_page.id, this)));
          }
        }
        SPDLOG_DEBUG("Created {} RoomEntitiesPages for room {}::{}.", this->_entity_pages.size(), this->_id, this->_name);

        // Send state update for all entity pages so that they display the correct order.
        for (auto &entity_page : this->_entity_pages) {
          entity_page->reload_config(true);
        }

        // Sort the room entities pages by display order and then resend config.
        std::sort(this->_entity_pages.begin(), this->_entity_pages.end(), [](const std::shared_ptr<RoomEntitiesPage> &a, const std::shared_ptr<RoomEntitiesPage> &b) {
          return a->get_display_order() < b->get_display_order();
        });

        auto scenes_pages = database_manager::database.get_all<database_manager::RoomEntitiesPage>(sqlite_orm::where(sqlite_orm::c(&database_manager::RoomEntitiesPage::room_id) == this->_id and sqlite_orm::c(&database_manager::RoomEntitiesPage::is_scenes_page) == true), sqlite_orm::order_by(&database_manager::RoomEntitiesPage::display_order).asc().collate_nocase());
        // Look for existing but removed RoomEntitiesPages that hold scenes and remove them from the list.
        this->_scene_pages.erase(std::remove_if(this->_scene_pages.begin(), this->_scene_pages.end(), [&scenes_pages](auto scene_page) {
                                   return std::find_if(scenes_pages.begin(), scenes_pages.end(), [&scene_page](auto scene_entity_page) {
                                            return scene_entity_page.id == scene_page->get_id();
                                          }) == scenes_pages.end();
                                 }),
                                 this->_scene_pages.end());

        // Load new RoomEntitiesPages for scenes
        for (auto &scene_page : scenes_pages) {
          bool found = false;
          for (auto &existing_scene_page : this->_scene_pages) {
            if (existing_scene_page->get_id() == scene_page.id) {
              found = true;
              break;
            }
          }

          if (!found) {
            this->_scene_pages.push_back(std::shared_ptr<RoomEntitiesPage>(new RoomEntitiesPage(scene_page.id, this)));
          }
        }
        SPDLOG_DEBUG("Created {} RoomEntitiesPages (for scenes) for room {}::{}.", this->_scene_pages.size(), this->_id, this->_name);

        // Send state update for all entity pages so that they display the correct order.
        for (auto &scene_page : this->_scene_pages) {
          scene_page->reload_config(true);
        }

        // Sort the room entities pages by display order and then resend config.
        std::sort(this->_scene_pages.begin(), this->_scene_pages.end(), [](const std::shared_ptr<RoomEntitiesPage> &a, const std::shared_ptr<RoomEntitiesPage> &b) {
          return a->get_display_order() < b->get_display_order();
        });
      }

      // Entities are loaded before rooms, so the tiles found here are the ones that exist now.
      this->_reload_layout(db_room.tile_density, db_room.light_group_a_name, db_room.light_group_b_name);

      SPDLOG_TRACE("Room {}::{} initialized with status topic '{}'. Room has {} RoomEntitiesPages", this->_id, this->_name, this->_mqtt_state_topic, this->_entity_pages.size());
    } catch (std::system_error &ex) {
      SPDLOG_ERROR("Failed to get room with ID {} from database! Will cancel config reload.", this->_id);
      return;
    }
  } catch (std::exception &e) {
    SPDLOG_ERROR("Caught exception: {}", e.what());
    SPDLOG_ERROR("Stacktrace: {}", boost::stacktrace::to_string(boost::stacktrace::stacktrace()));
  }
}

uint16_t Room::get_id() {
  return this->_id;
}

std::string Room::get_name() {
  return this->_name;
}

uint32_t Room::get_display_order() {
  return this->_display_order;
}

void Room::post_init() {
  {
    std::lock_guard<std::mutex> mutex_guard(this->_entities_pages_mutex);
    for (std::shared_ptr<RoomEntitiesPage> &page : this->_entity_pages) {
      page->post_init(false);
      page->attach_state_change_callback(boost::bind(&Room::page_changed_callback, this, _1));
      SPDLOG_DEBUG("Attached callbacks for all entities in RoomEntitiesPage {}.", page->get_id());
    }

    std::lock_guard<std::mutex> scene_mutex_guard(this->_scene_entities_pages_mutex);
    for (std::shared_ptr<RoomEntitiesPage> &page : this->_scene_pages) {
      page->post_init(false);
      page->attach_state_change_callback(boost::bind(&Room::page_changed_callback, this, _1));
      SPDLOG_DEBUG("Attached callbacks for all scenes in RoomEntitiesPage {}.", page->get_id());
    }
  }

  this->_publish_layout(); // Does nothing unless the layout changed since reload_config() published it.
  this->_room_changed_callbacks(this);
  this->_send_room_state_update();
}

std::vector<std::shared_ptr<MqttManagerEntity>> Room::get_all_entities() {
  std::vector<TileRef> tiles;
  {
    std::lock_guard<std::mutex> lock_guard(this->_tiles_mutex);
    tiles = this->_tiles;
  }

  // Looked up without holding _tiles_mutex, as EntityManager has a lock of its own.
  std::vector<std::shared_ptr<MqttManagerEntity>> entities;
  for (const TileRef &tile : tiles) {
    auto entity = EntityManager::get_entity_by_id<MqttManagerEntity>(entity_type_for_tile_kind(tile.kind), tile.id);
    if (entity) {
      entities.push_back(*entity);
    }
  }
  return entities;
}

std::shared_ptr<MediaPlayerEntity> Room::first_media_player() {
  auto media_players = this->get_all_entities_by_type<MediaPlayerEntity>(MQTT_MANAGER_ENTITY_TYPE::MEDIA_PLAYER);
  return media_players.empty() ? nullptr : media_players.front();
}

void Room::_reload_layout(int tile_density, const std::string &light_group_a_name, const std::string &light_group_b_name) {
  // Every row of the room, entity or scene. Global scenes have no room, so they are in no room.
  struct Row {
    bool is_scene;
    int id;
    std::string name;
    NSPanelRoomLayout_Tile_Kind kind;
    std::optional<int> room_order;
  };
  std::vector<Row> rows;

  const int room_id = this->_id;
  for (auto &row : database_manager::database.select(sqlite_orm::columns(&database_manager::Entity::id, &database_manager::Entity::entity_type, &database_manager::Entity::friendly_name, &database_manager::Entity::room_order),
                                                     sqlite_orm::from<database_manager::Entity>(),
                                                     sqlite_orm::where(sqlite_orm::c(&database_manager::Entity::room_id) == room_id))) {
    const std::string &entity_type = std::get<1>(row);
    NSPanelRoomLayout_Tile_Kind kind;
    if (entity_type == "light") {
      kind = NSPanelRoomLayout_Tile_Kind_LIGHT;
    } else if (entity_type == "switch") {
      kind = NSPanelRoomLayout_Tile_Kind_SWITCH;
    } else if (entity_type == "button") {
      kind = NSPanelRoomLayout_Tile_Kind_BUTTON;
    } else if (entity_type == "media_player") {
      kind = NSPanelRoomLayout_Tile_Kind_MEDIA_PLAYER;
    } else if (entity_type == "cover") {
      kind = NSPanelRoomLayout_Tile_Kind_COVER;
    } else if (entity_type == "thermostat") {
      kind = NSPanelRoomLayout_Tile_Kind_THERMOSTAT;
    } else {
      SPDLOG_WARN("Entity {}::{} in room {}::{} has unknown type '{}'. It gets no tile.", std::get<0>(row), std::get<2>(row), this->_id, this->_name, entity_type);
      continue;
    }
    rows.push_back({false, std::get<0>(row), std::get<2>(row), kind, std::get<3>(row)});
  }
  for (auto &row : database_manager::database.select(sqlite_orm::columns(&database_manager::Scene::id, &database_manager::Scene::friendly_name, &database_manager::Scene::room_order),
                                                     sqlite_orm::from<database_manager::Scene>(),
                                                     sqlite_orm::where(sqlite_orm::c(&database_manager::Scene::room_id) == room_id))) {
    rows.push_back({true, std::get<0>(row), std::get<1>(row), NSPanelRoomLayout_Tile_Kind_SCENE, std::get<2>(row)});
  }

  // Placed rows by room_order, the ones not placed yet last. Ties by id, an entity before a scene with the same id.
  std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
    if (a.room_order.has_value() != b.room_order.has_value()) {
      return a.room_order.has_value();
    }
    if (a.room_order != b.room_order) {
      return *a.room_order < *b.room_order;
    }
    if (a.id != b.id) {
      return a.id < b.id;
    }
    return !a.is_scene && b.is_scene;
  });

  NSPanelRoomLayout layout;
  layout.set_room_id(this->_id);
  layout.set_tile_density(tile_density);
  layout.set_light_group_a_name(light_group_a_name);
  layout.set_light_group_b_name(light_group_b_name);

  std::vector<TileRef> tiles;
  std::vector<boost::signals2::connection> entity_connections;
  for (const Row &row : rows) {
    // The state topic is the entity's, so a row without a loaded entity (one of an unsupported
    // controller, say) gets no tile: nothing would ever be published for it, or act on a tap.
    auto entity = EntityManager::get_entity_by_id<MqttManagerEntity>(entity_type_for_tile_kind(row.kind), row.id);
    if (!entity) {
      SPDLOG_DEBUG("Room {}::{} found no loaded entity for tile {} {}::{}. It gets no tile.", this->_id, this->_name, NSPanelRoomLayout_Tile_Kind_Name(row.kind), row.id, row.name);
      continue;
    }
    NSPanelRoomLayout_Tile *tile = layout.add_tiles();
    tile->set_kind(row.kind);
    tile->set_id(row.id);
    tile->set_name(row.name);
    tile->set_mqtt_state_topic((*entity)->get_mqtt_state_topic()); // Empty for buttons and scenes.
    if (row.kind == NSPanelRoomLayout_Tile_Kind_SCENE) {
      // Only NSPM scenes hold states the panel can save from the tile.
      auto scene = std::dynamic_pointer_cast<Scene>(*entity);
      tile->set_can_save(scene && scene->can_save());
    }
    tiles.push_back({row.kind, row.id});
    entity_connections.push_back((*entity)->attach_entity_changed_callback(boost::bind(&Room::entity_changed_callback, this, _1)));
  }

  {
    // Connected to the current entities before the old connections are dropped, so no change is missed.
    std::lock_guard<std::mutex> lock_guard(this->_tiles_mutex);
    this->_tiles = std::move(tiles);
    this->_entity_connections.swap(entity_connections);
  }
  for (boost::signals2::connection &connection : entity_connections) { // Now the old ones.
    connection.disconnect();
  }

  std::lock_guard<std::mutex> lock_guard(this->_layout_mutex);
  this->_mqtt_layout_topic = fmt::format("nspanel/mqttmanager_{}/room/{}/layout", MqttManagerConfig::get_setting_with_default<std::string>(MQTT_MANAGER_SETTING::MANAGER_ADDRESS), this->_id);
  this->_layout = std::move(layout);
  this->_publish_layout_locked();
}

void Room::_publish_layout() {
  std::lock_guard<std::mutex> lock_guard(this->_layout_mutex);
  this->_publish_layout_locked();
}

void Room::_publish_layout_locked() {
  google::protobuf::util::MessageDifferencer differencer;
  if (differencer.Equals(this->_layout, this->_last_published_layout)) {
    return;
  }
  std::string protobuf_str_buffer;
  if (this->_layout.SerializeToString(&protobuf_str_buffer)) {
    SPDLOG_DEBUG("Room {}::{} publishing layout with {} tiles to {}.", this->_id, this->_name, this->_layout.tiles_size(), this->_mqtt_layout_topic);
    MQTT_Manager::publish(this->_mqtt_layout_topic, protobuf_str_buffer, true);
    this->_last_published_layout = this->_layout;
  } else {
    SPDLOG_ERROR("Failed to serialize room {}::{} protobuf layout object. Will not publish.", this->_id, this->_name);
  }
}

uint16_t Room::get_number_of_entity_pages() {
  return this->_entity_pages.size();
}

uint16_t Room::get_number_of_scene_pages() {
  return this->_scene_pages.size();
}

std::vector<std::shared_ptr<RoomEntitiesPage>> Room::get_all_entities_pages() {
  return this->_entity_pages;
}

std::vector<std::shared_ptr<RoomEntitiesPage>> Room::get_all_scenes_pages() {
  return this->_scene_pages;
}

bool Room::has_temperature_sensor() {
  if (this->_room_temp_provider == MQTT_MANAGER_ENTITY_CONTROLLER::HOME_ASSISTANT && !this->_room_temp_sensor.empty()) {
    return true;
  } else if (this->_room_temp_provider == MQTT_MANAGER_ENTITY_CONTROLLER::OPENHAB && !this->_room_temp_sensor.empty()) {
    return true;
  }
  return false;
}

std::string Room::get_temperature_sensor_mqtt_topic() {
  if (this->has_temperature_sensor()) {
    return this->_mqtt_temperature_state_topic;
  }
  return "";
}

std::expected<float, std::string> Room::get_temperature() {
  if (!this->has_temperature_sensor()) {
    return std::unexpected("No temperature sensor configured");
  }
  return this->_last_room_temperature_value;
}

void Room::page_changed_callback(RoomEntitiesPage *page) {
  this->_room_changed_callbacks(this);
  if (this->_send_status_updates) {
    {
      std::lock_guard<std::mutex> mutex_guard(this->_status_update_mutex);
      this->_room_status_updated = false;
      this->_room_update_count++;
    }
    SPDLOG_DEBUG("Sending notify of state update in room {}::{}", this->_id, this->_name);
    this->_room_update_condition_variable.notify_all();
  }
}

void Room::entity_changed_callback(MqttManagerEntity *entity) {
  this->page_changed_callback(nullptr);
}

void Room::command_callback(NSPanelMQTTManagerCommand &command) {
  if (command.has_first_page_turn_on() && command.first_page_turn_on().selected_room() == this->_id && !command.first_page_turn_on().global()) {
    SPDLOG_DEBUG("Room {}:{} got command to turn lights on from first page.", this->_id, this->_name);
    if (MqttManagerConfig::get_setting_with_default<bool>(MQTT_MANAGER_SETTING::OPTIMISTIC_MODE)) {
      SPDLOG_DEBUG("Optimistic mode enabled, will not send state updates via callbacks in room.");
      this->_send_status_updates = false;
    }

    std::vector<std::shared_ptr<Light>> all_room_lights = this->get_all_entities_by_type<Light>(MQTT_MANAGER_ENTITY_TYPE::LIGHT);
    // Remove any light entities that are not controlled by first page.
    all_room_lights.erase(std::remove_if(all_room_lights.begin(), all_room_lights.end(), [](std::shared_ptr<Light> light) {
                            return !light->get_controlled_from_main_page();
                          }),
                          all_room_lights.end());

    std::vector<std::shared_ptr<Light>> lights_list;
    // Get all lights that are on
    for (auto light : all_room_lights) {
      if (light->get_state() && ((command.first_page_turn_on().affect_lights() == NSPanelMQTTManagerCommand_AffectLightsOptions::NSPanelMQTTManagerCommand_AffectLightsOptions_ALL ||
                                  (command.first_page_turn_on().affect_lights() == NSPanelMQTTManagerCommand_AffectLightsOptions::NSPanelMQTTManagerCommand_AffectLightsOptions_CEILING_LIGHTS && light->get_light_type() == MQTT_MANAGER_LIGHT_TYPE::CEILING) ||
                                  (command.first_page_turn_on().affect_lights() == NSPanelMQTTManagerCommand_AffectLightsOptions::NSPanelMQTTManagerCommand_AffectLightsOptions_TABLE_LIGHTS && light->get_light_type() == MQTT_MANAGER_LIGHT_TYPE::TABLE)))) {
        lights_list.push_back(light);
      }
    }
    if (lights_list.size() == 0) {
      // No lights that were on were found, get all lights in room.
      SPDLOG_DEBUG("No lights were on in room {}::{}. Will affect all lights in room instead.", this->_id, this->_name);
      for (auto light : all_room_lights) {
        if (command.first_page_turn_on().affect_lights() == NSPanelMQTTManagerCommand_AffectLightsOptions::NSPanelMQTTManagerCommand_AffectLightsOptions_ALL ||
            (command.first_page_turn_on().affect_lights() == NSPanelMQTTManagerCommand_AffectLightsOptions::NSPanelMQTTManagerCommand_AffectLightsOptions_CEILING_LIGHTS && light->get_light_type() == MQTT_MANAGER_LIGHT_TYPE::CEILING) ||
            (command.first_page_turn_on().affect_lights() == NSPanelMQTTManagerCommand_AffectLightsOptions::NSPanelMQTTManagerCommand_AffectLightsOptions_TABLE_LIGHTS && light->get_light_type() == MQTT_MANAGER_LIGHT_TYPE::TABLE)) {
          lights_list.push_back(light);
        }
      }
    }

    // Build the individual commands that are to be sent to each light.
    NSPanelMQTTManagerCommand cmd;
    NSPanelMQTTManagerCommand_LightCommand *light_cmd = cmd.mutable_light_command();
    light_cmd->set_has_brightness(command.first_page_turn_on().has_brightness_value());
    light_cmd->set_brightness(command.first_page_turn_on().brightness_slider_value());
    light_cmd->set_has_color_temperature(command.first_page_turn_on().has_kelvin_value());
    light_cmd->set_color_temperature(command.first_page_turn_on().kelvin_slider_value());
    light_cmd->set_has_hue(false);
    light_cmd->set_has_saturation(false);

    for (int i = 0; i < lights_list.size(); i++) {
      light_cmd->clear_light_ids();
      light_cmd->add_light_ids(lights_list[i]->get_id());
      lights_list[i]->command_callback(cmd);
    }

    if (MqttManagerConfig::get_setting_with_default<bool>(MQTT_MANAGER_SETTING::OPTIMISTIC_MODE)) {
      this->_send_room_state_update();
      this->_send_status_updates = true;
      SPDLOG_DEBUG("Optimistic mode enabled, reenabled send state updates via callbacks in room.");
    }
  } else if (command.has_first_page_turn_off()) {
    SPDLOG_DEBUG("Room {}:{} got command to turn lights off from first page.", this->_id, this->_name);
    std::vector<std::shared_ptr<Light>> all_room_lights = this->get_all_entities_by_type<Light>(MQTT_MANAGER_ENTITY_TYPE::LIGHT);
    // Remove any light entities that are not controlled by first page.
    all_room_lights.erase(std::remove_if(all_room_lights.begin(), all_room_lights.end(), [](std::shared_ptr<Light> light) {
                            return !light->get_controlled_from_main_page();
                          }),
                          all_room_lights.end());

    for (auto light : all_room_lights) {
      if (light->get_state()) {
        light->turn_off(true);
      }
    }
  }
}

void Room::_update_room_state(std::stop_token stop_token) {
  SPDLOG_INFO("Started thread to handle room status updates for room {}::{}", this->_id, this->_name);
  std::unique_lock<std::mutex> lock(this->_status_update_mutex);
  for (;;) {
    // Wait for notification that a room has been updated
    this->_room_update_condition_variable.wait(lock, stop_token, [this]() {
      return !this->_room_status_updated;
    });
    if (stop_token.stop_requested()) {
      return;
    }

    // Wait until changes has settled as when a user changes light states in "All rooms" mode a burst of changes will occur from all rooms.
    uint32_t backoff_time = MqttManagerConfig::get_setting_with_default<uint32_t>(MQTT_MANAGER_SETTING::ROOM_STATUS_BACKOFF_TIME);
    for (;;) {
      uint64_t seen_update_count = this->_room_update_count;
      bool changed = this->_room_update_condition_variable.wait_for(lock, stop_token, std::chrono::milliseconds(backoff_time), [this, seen_update_count]() {
        return this->_room_update_count != seen_update_count;
      });
      if (stop_token.stop_requested()) {
        return;
      }
      if (!changed) {
        break; // A whole backoff time without changes.
      }
      // Another change arrived, wait a whole backoff time again. This is where the "debounce" happens.
    }
    SPDLOG_DEBUG("Room status backoff time reaced, sending update for room {}::{}.", this->_id, this->_name);
    this->_room_status_updated = true;
    this->_send_room_state_update();
    lock.unlock();
    lock.lock();
  }
}

void Room::_send_room_state_update() {
  std::lock_guard<std::mutex> lock_guard(this->_send_room_status_update_mutex);
  NSPanelRoomStatus status;
  status.set_id(this->_id);
  status.set_name(this->_name);

  {
    std::lock_guard<std::mutex> lock_guard(this->_entities_pages_mutex);
    for (auto &entity_page : this->_entity_pages) {
      status.add_entity_page_ids(entity_page->get_id());
    }
  }

  // The room's lights controlled from the main page, from the room's full set of entities (the one
  // the layout lists) and not just the ones that are on an entities page.
  std::vector<std::shared_ptr<Light>> lights = this->get_all_entities_by_type<Light>(MQTT_MANAGER_ENTITY_TYPE::LIGHT);
  lights.erase(std::remove_if(lights.begin(), lights.end(), [](const std::shared_ptr<Light> &light) {
                 return !light->get_controlled_from_main_page();
               }),
               lights.end());

  bool any_light_entity_on = std::any_of(lights.begin(), lights.end(), [](const std::shared_ptr<Light> &light) {
    return light->get_state();
  });

  // What the average levels are made of: all lights if none is on, otherwise the lights that are on.
  uint64_t total_light_level_all = 0;
  uint64_t total_kelvin_level_all = 0;
  uint16_t num_lights_total = 0;
  uint16_t num_kelvin_lights_total = 0;
  uint16_t num_color_temperature_lights = 0; // Main-page lights that can change colour temperature, on or off

  LightTotals all_lights;
  LightTotals ceiling_lights; // By is_ceiling_light, for the fields that existed before light groups.
  LightTotals table_lights;   // Every light that is not a ceiling light, grouped or not.
  LightTotals group_a_lights;
  LightTotals group_b_lights;
  for (auto &light : lights) {
    if (light->can_color_temperature()) {
      num_color_temperature_lights++;
    }

    if ((any_light_entity_on && light->get_state()) || !any_light_entity_on) {
      total_light_level_all += light->get_brightness();
      if (light->can_color_temperature()) {
        total_kelvin_level_all += light->get_color_temperature();
        num_kelvin_lights_total++;
      }
      num_lights_total++;
    }

    all_lights.add(*light);
    if (light->get_light_type() == MQTT_MANAGER_LIGHT_TYPE::TABLE) {
      table_lights.add(*light);
    } else if (light->get_light_type() == MQTT_MANAGER_LIGHT_TYPE::CEILING) {
      ceiling_lights.add(*light);
    }
    if (light->get_light_group() == MQTT_MANAGER_LIGHT_GROUP::GROUP_A) {
      group_a_lights.add(*light);
    } else if (light->get_light_group() == MQTT_MANAGER_LIGHT_GROUP::GROUP_B) {
      group_b_lights.add(*light);
    }
  }

  // The fields that existed before light groups: ceiling lights and table lights.
  status.set_num_table_lights(table_lights.num_lights);
  status.set_num_ceiling_lights(ceiling_lights.num_lights);
  status.set_num_table_lights_on(table_lights.num_lights_on);
  status.set_num_ceiling_lights_on(ceiling_lights.num_lights_on);
  status.set_num_color_temperature_lights(num_color_temperature_lights);
  status.set_color_temperature_lights_known(true);
  status.set_table_lights_dim_level(table_lights.average_brightness());
  status.set_table_lights_color_temperature_value(table_lights.average_color_temperature_percent());
  status.set_ceiling_lights_dim_level(ceiling_lights.average_brightness());
  status.set_ceiling_lights_color_temperature_value(ceiling_lights.average_color_temperature_percent());

  // The main-page lights by group. A light in no group only counts in num_lights.
  status.set_num_lights(all_lights.num_lights);
  status.set_num_lights_on(all_lights.num_lights_on);
  status.set_num_group_a_lights(group_a_lights.num_lights);
  status.set_num_group_a_lights_on(group_a_lights.num_lights_on);
  status.set_group_a_dim_level(group_a_lights.average_brightness());
  status.set_group_a_color_temperature_value(group_a_lights.average_color_temperature_percent());
  status.set_num_group_b_lights(group_b_lights.num_lights);
  status.set_num_group_b_lights_on(group_b_lights.num_lights_on);
  status.set_group_b_dim_level(group_b_lights.average_brightness());
  status.set_group_b_color_temperature_value(group_b_lights.average_color_temperature_percent());

  if (num_lights_total > 0) {
    status.set_average_dim_level(total_light_level_all / num_lights_total);

    if (num_kelvin_lights_total > 0) {
      float average_kelvin = (float)total_kelvin_level_all / num_kelvin_lights_total;
      average_kelvin -= MqttManagerConfig::get_setting_with_default<uint32_t>(MQTT_MANAGER_SETTING::COLOR_TEMP_MIN);
      average_kelvin = std::max(average_kelvin, 0.0f);
      uint8_t kelvin_pct = (average_kelvin / (MqttManagerConfig::get_setting_with_default<uint32_t>(MQTT_MANAGER_SETTING::COLOR_TEMP_MAX) - MqttManagerConfig::get_setting_with_default<uint32_t>(MQTT_MANAGER_SETTING::COLOR_TEMP_MIN))) * 100;
      if (MqttManagerConfig::get_setting_with_default<bool>(MQTT_MANAGER_SETTING::REVERSE_COLOR_TEMP)) {
        kelvin_pct = 100 - kelvin_pct;
      }

      status.set_average_color_temperature(kelvin_pct);
    } else {
      SPDLOG_DEBUG("No lights with color temp found, setting to 0.");
      status.set_average_color_temperature(0);
    }
  } else {
    status.set_average_dim_level(0);
    status.set_average_color_temperature(0);
  }

  SPDLOG_DEBUG("Room {}::{} average dim level: {}, average color temperature: {}. Num ceiling lights on: {}, Ceiling lights brightness: {}, Num table lights on: {}, Table lights brightness: {}", this->_id, this->_name, status.average_dim_level(), status.average_color_temperature(), ceiling_lights.num_lights_on, status.ceiling_lights_dim_level(), table_lights.num_lights_on, status.table_lights_dim_level());

  google::protobuf::util::MessageDifferencer differencer;
  if (!differencer.Equals(status, this->_last_room_status)) {
    std::string protobuf_str_buffer;
    if (status.SerializeToString(&protobuf_str_buffer)) {
      MQTT_Manager::publish(this->_mqtt_state_topic, protobuf_str_buffer, true);
      this->_last_room_status = status;
    } else {
      SPDLOG_ERROR("Failed to serialize room {}::{} protobuf state object. Will not publish.", this->_id, this->_name);
    }
  }
}

void Room::_room_temperature_state_change_callback(nlohmann::json data) {
  try {
    if (this->_room_temp_provider == MQTT_MANAGER_ENTITY_CONTROLLER::HOME_ASSISTANT) {
      if (!data.contains("event")) [[unlikely]] {
        SPDLOG_ERROR("Home assistant room temperature sensor state change callback received invalid data. No 'event' key found.");
        return;
      }

      if (!data["event"].contains("data")) [[unlikely]] {
        SPDLOG_ERROR("Home assistant room temperature sensor state change callback received invalid data. No 'data' key found.");
        return;
      }

      if (!data["event"]["data"].contains("new_state")) [[unlikely]] {
        SPDLOG_ERROR("Home assistant room temperature sensor state change callback received invalid data. No 'new_state' key found.");
        return;
      }

      if (!data["event"]["data"]["new_state"].contains("state")) [[unlikely]] {
        SPDLOG_ERROR("Home assistant room temperature sensor state change callback received invalid data. No 'state' key found.");
        return;
      }

      try {
        float temperature = std::stof(data["event"]["data"]["new_state"]["state"].get<std::string>());
        this->_last_room_temperature_value = temperature;
        MQTT_Manager::publish(this->_mqtt_temperature_state_topic, fmt::format("{:.1f}", temperature), true);
      } catch (const std::invalid_argument &e) {
        SPDLOG_WARN("Failed to convert temperature to float. Will send raw string to panel.: {}", e.what());
        std::string temperature = data["event"]["data"]["new_state"]["state"].get<std::string>();
        MQTT_Manager::publish(this->_mqtt_temperature_state_topic, temperature, true);
        return;
      }

    } else if (this->_room_temp_provider == MQTT_MANAGER_ENTITY_CONTROLLER::OPENHAB) {
      if (!data.contains("type")) {
        SPDLOG_ERROR("OpenHAB room temperature sensor state change callback received invalid data. No 'type' key found.");
        return;
      }

      if (data["type"].get<std::string>().compare("ItemStateFetched") == 0) {
        if (!data.contains("payload")) [[unlikely]] {
          SPDLOG_ERROR("OpenHAB room temperature sensor state change callback received invalid data. No 'payload' key found.");
          return;
        }

        if (!data["payload"].contains("state")) [[unlikely]] {
          SPDLOG_ERROR("OpenHAB room temperature sensor state change callback received invalid data. No 'state' key found.");
          return;
        }

        std::string temperature_str = data["payload"]["state"].get<std::string>();
        boost::remove_erase_if(temperature_str, boost::is_any_of(" °CcFf"));
        SPDLOG_DEBUG("Room {}::{} got new temperature '{}'.", this->_id, this->_name, temperature_str);

        try {
          float temperature = std::stof(temperature_str);
          MQTT_Manager::publish(this->_mqtt_temperature_state_topic, fmt::format("{:.1f}", temperature), true);
        } catch (const std::invalid_argument &e) {
          SPDLOG_WARN("Failed to convert temperature to float. Will send raw string to panel.: {}", e.what());
          MQTT_Manager::publish(this->_mqtt_temperature_state_topic, temperature_str, true);
          return;
        }

      } else if (data["type"].get<std::string>().compare("ItemStateChangedEvent") == 0) {
        if (!data.contains("payload")) [[unlikely]] {
          SPDLOG_ERROR("OpenHAB room temperature sensor state change callback received invalid data. No 'payload' key found.");
          return;
        }
        std::string payload_string = data["payload"].get<std::string>();
        nlohmann::json payload_json = nlohmann::json::parse(payload_string);

        if (!payload_json.contains("value")) [[unlikely]] {
          SPDLOG_ERROR("OpenHAB room temperature sensor state change callback received invalid data. Payload does not contain 'value'. Key not found.");
          return;
        }

        std::string temperature_str = payload_json["value"].get<std::string>();
        boost::remove_erase_if(temperature_str, boost::is_any_of(" °CcFf"));
        SPDLOG_DEBUG("Room {}::{} got new temperature '{}'.", this->_id, this->_name, temperature_str);

        try {
          float temperature = std::stof(temperature_str);
          MQTT_Manager::publish(this->_mqtt_temperature_state_topic, fmt::format("{:.1f}", temperature), true);
        } catch (const std::invalid_argument &e) {
          SPDLOG_WARN("Failed to convert temperature to float. Will send raw string to panel.: {}", e.what());
          MQTT_Manager::publish(this->_mqtt_temperature_state_topic, temperature_str, true);
          return;
        }
      }
    } else {
      SPDLOG_ERROR("Unsupported controller set when processing room temperature sensor callback!");
    }
  } catch (const std::exception &e) {
    SPDLOG_ERROR("Caught exception during processing of room temperature sensor state change. Diagnostic information: {}", boost::diagnostic_information(e, true));
  }
}
