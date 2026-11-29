#pragma once
#include <memory>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <spdlog/spdlog.h>
#include <sqlite3.h>
#include <sqlite_orm/sqlite_orm.h>
#include <string>

namespace database_manager {
// A setting as represented in the database
struct SettingHolder {
  int id = 0;
  std::string name;
  std::string value;
};

// A setting as represented in the database
struct NSPanelSettingHolder {
  int id = 0;
  std::string name;
  std::string value;
  int nspanel_id = 0;
};

// A TFT file the manager has been given (Django's web_tftupload). kind is "terminal" or "nextion".
struct TftUpload {
  int id = 0;
  std::string md5;
  std::string kind;
  std::string target;
  std::string uploaded_at;
};

// An NSPanel as presented in the database
struct NSPanel {
  int id = 0;
  std::string mac_address;
  std::string friendly_name;
  std::string model;
  int room_id = 0;
  std::string version;
  std::optional<uint64_t> button1_detached_mode_entity_id = 0;
  int button1_mode = 0;
  std::optional<uint64_t> button2_detached_mode_entity_id = 0;
  int button2_mode = 0;
  std::string md5_data_file;
  std::string md5_firmware;
  std::string md5_tft_file;
  bool denied;
  bool accepted;
  std::string features; // The features of the last register_request, a JSON array of strings. Empty: none.
};

struct NSPanelRelayGroupBinding {
  int id = 0;
  int relay_num = 0;
  int nspanel_id = 0;
  int relay_group_id = 0;
};

// A room as presented in the database
struct Room {
  int id = 0;
  std::string friendly_name;
  std::string room_temp_provider;
  std::string room_temp_sensor;
  int display_order = 0;
  // How the room's tiles are laid out (see ROOM_PAGES_CONTRACT.md section 4): tiles per page, the
  // names of the two light groups. custom_order is only read by the web interface.
  int tile_density = 6;
  bool custom_order = false;
  std::string light_group_a_name = "Ceiling";
  std::string light_group_b_name = "Table";
};

struct Scene {
  int id = 0;
  std::unique_ptr<int> room_id = 0;
  std::string friendly_name;
  std::string scene_type;
  std::string backend_name;
  int room_view_position;
  int entities_page_id;
  // Place in the room's tile order. Null until the web interface has placed the row.
  std::optional<int> room_order;
};

struct SceneLightState {
  int id = 0;
  int light_level;
  std::string color_mode;
  int color_temperature;
  int hue;
  int saturation;
  int light_id;
  int scene_id;
};

// A Room Entities Page as presented in the database
struct RoomEntitiesPage {
  int id = 0;
  int display_order = 0;
  int page_type = 0;
  bool is_scenes_page = false;

  // Reference to parent room that this page is attached to. Not set in case of global page.
  std::optional<int> room_id = 0;
};

struct Entity {
  int id = 0;
  std::string entity_type;
  std::string friendly_name;
  int entities_page_id;
  int room_view_position;
  int room_id;
  std::string entity_data;
  // Place in the room's tile order. Null until the web interface has placed the row.
  std::optional<int> room_order;

  nlohmann::json get_entity_data_json() const;
  void set_entity_data_json(const nlohmann::json &json);
};

// How long a query waits for the web interface to release its lock on the database before
// failing with "database is locked". Matches the "timeout" the web interface uses (settings.py).
static constexpr int DATABASE_BUSY_TIMEOUT_MS = 20000;

// `database` below is static, so each translation unit that includes this header has its own
// storage, with its own connections. Anything that must apply to every connection is set
// here, where each of those copies is made.
static inline auto make_database() {
#if defined(TEST_MODE) && TEST_MODE == 1
  auto storage = sqlite_orm::make_storage("/tmp/nspanelmanager_db_test.sqlite3",
#else
  auto storage = sqlite_orm::make_storage("/data/nspanelmanager_db.sqlite3",
#endif
                                                       sqlite_orm::make_table("web_roomentitiespage",
                                                                              sqlite_orm::make_column("id", &RoomEntitiesPage::id, sqlite_orm::primary_key().autoincrement()),
                                                                              sqlite_orm::make_column("display_order", &RoomEntitiesPage::display_order),
                                                                              sqlite_orm::make_column("page_type", &RoomEntitiesPage::page_type),
                                                                              sqlite_orm::make_column("is_scenes_page", &RoomEntitiesPage::is_scenes_page),
                                                                              sqlite_orm::make_column("room_id", &RoomEntitiesPage::room_id)),
                                                       sqlite_orm::make_table("web_settings",
                                                                              sqlite_orm::make_column("id", &SettingHolder::id, sqlite_orm::primary_key().autoincrement()),
                                                                              sqlite_orm::make_column("name", &SettingHolder::name),
                                                                              sqlite_orm::make_column("value", &SettingHolder::value)),
                                                       sqlite_orm::make_table("web_nspanelsettings",
                                                                              sqlite_orm::make_column("id", &NSPanelSettingHolder::id, sqlite_orm::primary_key().autoincrement()),
                                                                              sqlite_orm::make_column("name", &NSPanelSettingHolder::name),
                                                                              sqlite_orm::make_column("value", &NSPanelSettingHolder::value),
                                                                              sqlite_orm::make_column("nspanel_id", &NSPanelSettingHolder::nspanel_id)),
                                                       sqlite_orm::make_table("web_tftupload",
                                                                              sqlite_orm::make_column("id", &TftUpload::id, sqlite_orm::primary_key().autoincrement()),
                                                                              sqlite_orm::make_column("md5", &TftUpload::md5),
                                                                              sqlite_orm::make_column("kind", &TftUpload::kind),
                                                                              sqlite_orm::make_column("target", &TftUpload::target),
                                                                              sqlite_orm::make_column("uploaded_at", &TftUpload::uploaded_at)),
                                                       sqlite_orm::make_table("web_nspanel",
                                                                              sqlite_orm::make_column("id", &NSPanel::id, sqlite_orm::primary_key().autoincrement()),
                                                                              sqlite_orm::make_column("friendly_name", &NSPanel::friendly_name),
                                                                              sqlite_orm::make_column("mac_address", &NSPanel::mac_address),
                                                                              sqlite_orm::make_column("model", &NSPanel::model),
                                                                              sqlite_orm::make_column("room_id", &NSPanel::room_id),
                                                                              sqlite_orm::make_column("version", &NSPanel::version),
                                                                              sqlite_orm::make_column("button1_detached_mode_entity_id", &NSPanel::button1_detached_mode_entity_id),
                                                                              sqlite_orm::make_column("button1_mode", &NSPanel::button1_mode),
                                                                              sqlite_orm::make_column("button2_detached_mode_entity_id", &NSPanel::button2_detached_mode_entity_id),
                                                                              sqlite_orm::make_column("button2_mode", &NSPanel::button2_mode),
                                                                              sqlite_orm::make_column("md5_data_file", &NSPanel::md5_data_file),
                                                                              sqlite_orm::make_column("md5_firmware", &NSPanel::md5_firmware),
                                                                              sqlite_orm::make_column("md5_tft_file", &NSPanel::md5_tft_file),
                                                                              sqlite_orm::make_column("denied", &NSPanel::denied),
                                                                              sqlite_orm::make_column("accepted", &NSPanel::accepted),
                                                                              sqlite_orm::make_column("features", &NSPanel::features)),
                                                       sqlite_orm::make_table("web_relaygroupbinding",
                                                                              sqlite_orm::make_column("id", &NSPanelRelayGroupBinding::id, sqlite_orm::primary_key().autoincrement()),
                                                                              sqlite_orm::make_column("relay_num", &NSPanelRelayGroupBinding::relay_num),
                                                                              sqlite_orm::make_column("nspanel_id", &NSPanelRelayGroupBinding::nspanel_id),
                                                                              sqlite_orm::make_column("relay_group_id", &NSPanelRelayGroupBinding::relay_group_id)),
                                                       sqlite_orm::make_table("web_room",
                                                                              sqlite_orm::make_column("id", &Room::id, sqlite_orm::primary_key().autoincrement()),
                                                                              sqlite_orm::make_column("friendly_name", &Room::friendly_name),
                                                                              sqlite_orm::make_column("room_temp_provider", &Room::room_temp_provider),
                                                                              sqlite_orm::make_column("room_temp_sensor", &Room::room_temp_sensor),
                                                                              sqlite_orm::make_column("displayOrder", &Room::display_order),
                                                                              sqlite_orm::make_column("tile_density", &Room::tile_density),
                                                                              sqlite_orm::make_column("custom_order", &Room::custom_order),
                                                                              sqlite_orm::make_column("light_group_a_name", &Room::light_group_a_name),
                                                                              sqlite_orm::make_column("light_group_b_name", &Room::light_group_b_name)),
                                                       sqlite_orm::make_table("web_scene",
                                                                              sqlite_orm::make_column("id", &Scene::id, sqlite_orm::primary_key().autoincrement()),
                                                                              sqlite_orm::make_column("room_id", &Scene::room_id),
                                                                              sqlite_orm::make_column("friendly_name", &Scene::friendly_name),
                                                                              sqlite_orm::make_column("scene_type", &Scene::scene_type),
                                                                              sqlite_orm::make_column("backend_name", &Scene::backend_name),
                                                                              sqlite_orm::make_column("entities_page_id", &Scene::entities_page_id),
                                                                              sqlite_orm::make_column("room_view_position", &Scene::room_view_position),
                                                                              sqlite_orm::make_column("room_order", &Scene::room_order)),
                                                       sqlite_orm::make_table("web_lightstate",
                                                                              sqlite_orm::make_column("id", &SceneLightState::id, sqlite_orm::primary_key().autoincrement()),
                                                                              sqlite_orm::make_column("scene_id", &SceneLightState::scene_id),
                                                                              sqlite_orm::make_column("light_id", &SceneLightState::light_id),
                                                                              sqlite_orm::make_column("light_level", &SceneLightState::light_level),
                                                                              sqlite_orm::make_column("color_mode", &SceneLightState::color_mode),
                                                                              sqlite_orm::make_column("color_temperature", &SceneLightState::color_temperature),
                                                                              sqlite_orm::make_column("hue", &SceneLightState::hue),
                                                                              sqlite_orm::make_column("saturation", &SceneLightState::saturation)),
                                                       sqlite_orm::make_table("web_entity",
                                                                              sqlite_orm::make_column("id", &Entity::id, sqlite_orm::primary_key().autoincrement()),
                                                                              sqlite_orm::make_column("room_view_position", &Entity::room_view_position),
                                                                              sqlite_orm::make_column("friendly_name", &Entity::friendly_name),
                                                                              sqlite_orm::make_column("entity_type", &Entity::entity_type),
                                                                              sqlite_orm::make_column("entities_page_id", &Entity::entities_page_id),
                                                                              sqlite_orm::make_column("entity_data", &Entity::entity_data),
                                                                              sqlite_orm::make_column("room_id", &Entity::room_id),
                                                                              sqlite_orm::make_column("room_order", &Entity::room_order)));
  // Without a busy timeout SQLite fails at once while the web interface is writing. A save
  // in the web interface is also what triggers a reload, so a reload often reads while the
  // write that triggered it is still committing. The failed reads used to return settings
  // as empty strings, and std::stoi("") then aborted MQTTManager.
  storage.on_open = [](sqlite3 *db) { sqlite3_busy_timeout(db, DATABASE_BUSY_TIMEOUT_MS); };
  return storage;
}

static inline auto database = make_database();

static void init() {

#if defined(TEST_MODE) && TEST_MODE == 1
  SPDLOG_INFO("Running database /tmp/nspanelmanager_db_test.sqlite3 as it's in TEST_MODE. Syncing schema...");
  auto result = database_manager::database.sync_schema();
  SPDLOG_INFO("Sync schema result:");
  for (auto &n : result) {
    switch (n.second) {
    case sqlite_orm::sync_schema_result::new_table_created:
      SPDLOG_INFO("Created table {}", n.first);
      break;
    case sqlite_orm::sync_schema_result::already_in_sync:
      SPDLOG_INFO("Table {} already in sync", n.first);
      break;
    case sqlite_orm::sync_schema_result::old_columns_removed:
      SPDLOG_INFO("Removed old columns from table {}", n.first);
      break;
    case sqlite_orm::sync_schema_result::new_columns_added:
      SPDLOG_INFO("Added new columns to table {}", n.first);
      break;
    case sqlite_orm::sync_schema_result::new_columns_added_and_old_columns_removed:
      SPDLOG_INFO("Added new columns and removed old columns from table {}", n.first);
      break;
    case sqlite_orm::sync_schema_result::dropped_and_recreated:
      SPDLOG_INFO("Dropped and recreated table {}", n.first);
      break;
    }
  }
#else
  while (true) {
    try {
      database_manager::database.open_forever();
      break;
    } catch (...) {
      SPDLOG_ERROR("Failed to open database, retrying...");
      std::this_thread::sleep_for(std::chrono::seconds(1));
    }
  }
#endif
}

}; // namespace database_manager
