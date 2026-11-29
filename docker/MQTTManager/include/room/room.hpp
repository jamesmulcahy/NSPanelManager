#ifndef MQTT_MANAGER_ROOM_H
#define MQTT_MANAGER_ROOM_H

#include "entity/entity.hpp"
#include "protobuf_nspanel.pb.h"
#include "room/room_entities_page.hpp"
#include <atomic>
#include <boost/signals2.hpp>
#include <chrono>
#include <condition_variable>
#include <expected>
#include <memory>
#include <mutex>
#include <nlohmann/json_fwd.hpp>
#include <protobuf/protobuf_general.pb.h>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

class MediaPlayerEntity;

class Room {
public:
  /**
   * Initalize a room and load room settings from given JSON
   */
  Room(uint32_t room_id);
  ~Room();

  /**
   * Reload config from database
   */
  void reload_config();

  /**
   * Get the ID of the room.
   */
  uint16_t get_id();

  /**
   * Get the name of the room.
   */
  std::string get_name();

  /**
   * Get the display order of the room.
   */
  uint32_t get_display_order();

  /**
   * Post init room.
   */
  void post_init();

  /**
   * Get all entities in the room: every light, switch, button, media player, cover, thermostat and
   * scene whose database row belongs to the room, in the room's tile order (Entity.room_order and
   * Scene.room_order, rows not placed yet last, then by id). That is the set the room layout
   * publishes, whether or not the entity is on a RoomEntitiesPage.
   * Return a std::vector of std::shared_ptr to all entities in room.
   */
  std::vector<std::shared_ptr<MqttManagerEntity>> get_all_entities();

  /**
   * Get all entities in the room (see get_all_entities) of the specified type, in room order.
   * Return std::vector of pointers to entities.
   */
  template <class EntityClass>
  std::vector<std::shared_ptr<EntityClass>> get_all_entities_by_type(MQTT_MANAGER_ENTITY_TYPE type) {
    std::vector<std::shared_ptr<EntityClass>> entities;
    for (auto &entity : this->get_all_entities()) {
      if (entity->get_type() == type) {
        entities.push_back(std::static_pointer_cast<EntityClass>(entity));
      }
    }
    return entities;
  }

  /**
   * The room's first media player in room order. nullptr when the room has none.
   * The button modes that open a media player and the screensaver's now-playing card both follow it.
   */
  std::shared_ptr<MediaPlayerEntity> first_media_player();

  /**
   * Get the total number of entity pages in this room.
   */
  uint16_t get_number_of_entity_pages();

  /**
   * Get the total number of entity pages used for scenes in this room.
   */
  uint16_t get_number_of_scene_pages();

  /*
   * Get all RoomEntitiesPages attached to this room.
   */
  std::vector<std::shared_ptr<RoomEntitiesPage>> get_all_entities_pages();

  /*
   * Get all RoomEntitiesPages attached to this room for presenting scenes.
   */
  std::vector<std::shared_ptr<RoomEntitiesPage>> get_all_scenes_pages();

  /*
   * Check if this room has a temperature sensor configured and loaded properly, if so, returns true, otherwise false.
   */
  bool has_temperature_sensor();

  /*
   * Check if this room has a temperature sensor configured and loaded properly, if so, return the MQTT topic where the temperature is sent.
   */
  std::string get_temperature_sensor_mqtt_topic();

  /*
   * Get the temperature of this room if it has a temperature sensor configured and loaded properly.
   */
  std::expected<float, std::string> get_temperature();

  /**
   * Callback when that gets run when an entitiy has changed state
   */
  void page_changed_callback(RoomEntitiesPage *page);

  /**
   * Callback for when one of the room's entities, on a page or not, has changed state.
   */
  void entity_changed_callback(MqttManagerEntity *entity);

  /**
   * Callback for NSPanelMQTTManagerCommands sent over MQTT
   */
  void command_callback(NSPanelMQTTManagerCommand &command);

  /**
   * Register a room changed callback listener.
   */
  template <typename CALLBACK_BIND>
  void attach_room_changed_callback(CALLBACK_BIND callback) {
    this->_room_changed_callbacks.connect(callback);
  }

  /**
   * Unregister a room changed callback listener.
   */
  template <typename CALLBACK_BIND>
  void detach_room_changed_callback(CALLBACK_BIND callback) {
    this->_room_changed_callbacks.disconnect(callback);
  }

private:
  /*
   * Run this in seperate thread to send room state updates with a backoff time to wait for changes to settle in order to minimise flickering.
   * Returns once stop_token is stopped, which the destructor does before anything the thread uses is torn down.
   */
  void _update_room_state(std::stop_token stop_token);

  std::jthread _update_room_state_thread;
  std::mutex _status_update_mutex;
  std::condition_variable_any _room_update_condition_variable;
  std::atomic<bool> _room_status_updated = false;
  // Counts change notifications, so that the backoff can tell a new change from the backoff time
  // running out. Guarded by _status_update_mutex.
  uint64_t _room_update_count = 0;

  /*
   * Create a protobuf room state object and send out to _mqtt_state_topic.
   */
  void _send_room_state_update();

  /*
   * Load the room's tiles from the database (every Entity and Scene row with this room), build the
   * NSPanelRoomLayout and publish it if it changed.
   */
  void _reload_layout(int tile_density, const std::string &light_group_a_name, const std::string &light_group_b_name);

  /*
   * Publish the layout built last to _mqtt_layout_topic, unless it is what was published last.
   */
  void _publish_layout();

  // Requires _layout_mutex.
  void _publish_layout_locked();

  /*
   * When the room temperature changes, send an update to the panel.
   */
  void _room_temperature_state_change_callback(nlohmann::json data);

  uint16_t _id;
  std::string _name;
  std::string _mqtt_state_topic;
  std::string _mqtt_temperature_state_topic;

  // In what place in the display order is this room shown?
  uint32_t _display_order;

  // The room's tiles in room order, as loaded by _reload_layout. Entities are looked up by these
  // when needed, so a removed entity is simply missing. Only ever held briefly (to copy or swap),
  // as MQTT command callbacks take it through get_all_entities().
  struct TileRef {
    NSPanelRoomLayout_Tile_Kind kind;
    int id;
  };
  std::vector<TileRef> _tiles;
  // The room's connections to the entities of _tiles, so that a change to any of them (not just the
  // ones on a page) updates the room status. Guarded by _tiles_mutex.
  std::vector<boost::signals2::connection> _entity_connections;
  std::mutex _tiles_mutex;

  // The layout built last, the one published last and where it is published. Held across the publish
  // so that two layouts can't be published out of order, which is why no MQTT callback takes it.
  std::mutex _layout_mutex;
  NSPanelRoomLayout _layout;
  NSPanelRoomLayout _last_published_layout;
  std::string _mqtt_layout_topic;

  // All pages with entities for this room
  std::vector<std::shared_ptr<RoomEntitiesPage>> _entity_pages;

  // Mutex to only allow one task at the time to access the entity_pages
  std::mutex _entities_pages_mutex;

  // All scene pages
  std::vector<std::shared_ptr<RoomEntitiesPage>> _scene_pages;

  // Mutex to only allow one task at the time to access the entity_pages
  std::mutex _scene_entities_pages_mutex;

  // Mutex to only allow one task at the time to send updates to the panel regarding room status
  std::mutex _send_room_status_update_mutex;

  // If set to true, automatic status updates over MQTT when entities changes are disabled.
  bool _send_status_updates;

  // Last room status sent to the panel. Used to avoid sending duplicate status updates.
  NSPanelRoomStatus _last_room_status;

  // When was the last status update sent.
  std::chrono::time_point<std::chrono::system_clock> _last_status_update;

  // List of callback to call when this room is changed.
  boost::signals2::signal<void(Room *)> _room_changed_callbacks;

  // Room temperature sensor provider
  MQTT_MANAGER_ENTITY_CONTROLLER _room_temp_provider = MQTT_MANAGER_ENTITY_CONTROLLER::NONE;

  // Room temperature sensor item name/home assistant entity id
  std::string _room_temp_sensor;

  // Last value received via the room temperature sensor
  float _last_room_temperature_value;
};

#endif // !MQTT_MANAGER_ROOM_H
