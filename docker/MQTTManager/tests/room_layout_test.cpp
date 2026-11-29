// A room's tile layout (NSPanelRoomLayout on nspanel/mqttmanager_<address>/room/<id>/layout), the light group
// fields of its status, its first media player, the switch state topic, and what a tap on a tile does.

#include "test_helpers.hpp"
#include "command_manager/command_manager.hpp"

#include <algorithm>
#include <chrono>
#include <cover/cover.hpp>
#include <fmt/format.h>
#include <functional>
#include <gtest/gtest.h>
#include <light/light.hpp>
#include <media_player/media_player.hpp>
#include <memory>
#include <optional>
#include <protobuf/protobuf_nspanel.pb.h>
#include <protobuf/protobuf_nspanel_entity.pb.h>
#include <room/room.hpp>
#include <string>
#include <switch/home_assistant_switch.hpp>
#include <thread>
#include <tuple>
#include <vector>

using nspm_test::django_button_data;
using nspm_test::django_cover_data;
using nspm_test::django_light_data;
using nspm_test::django_media_player_data;
using nspm_test::django_switch_data;
using nspm_test::django_thermostat_data;
using nspm_test::home_assistant_service_calls;
using nspm_test::home_assistant_state_changed;
using nspm_test::ScopedEntity;
using nspm_test::ScopedScene;

namespace {

using TestMessages = std::vector<MQTT_Manager::TestPublishedMessage>;
using TileSummary = std::tuple<NSPanelRoomLayout_Tile_Kind, int, std::string>; // Kind, id, name

std::string manager_address() {
  return MqttManagerConfig::get_setting_with_default<std::string>(MQTT_MANAGER_SETTING::MANAGER_ADDRESS);
}

std::string layout_topic(int room_id) {
  return fmt::format("nspanel/mqttmanager_{}/room/{}/layout", manager_address(), room_id);
}

std::string status_topic(int room_id) {
  return fmt::format("nspanel/mqttmanager_{}/room/{}/state", manager_address(), room_id);
}

// The state topic of an entity kind that has one.
std::string entity_topic(const std::string &plural, int id) {
  return fmt::format("nspanel/mqttmanager_{}/entities/{}/{}/state", manager_address(), plural, id);
}

// The messages published on a topic, parsed.
template <class Message>
std::vector<Message> parse_messages(const TestMessages &messages, const std::string &topic) {
  std::vector<Message> parsed;
  for (const auto &message : messages) {
    if (message.topic == topic) {
      EXPECT_TRUE(message.retain) << topic;
      Message parsed_message;
      EXPECT_TRUE(parsed_message.ParseFromString(message.payload)) << topic;
      parsed.push_back(parsed_message);
    }
  }
  return parsed;
}

std::vector<TileSummary> tiles_of(const NSPanelRoomLayout &layout) {
  std::vector<TileSummary> tiles;
  for (const auto &tile : layout.tiles()) {
    tiles.emplace_back(tile.kind(), tile.id(), tile.name());
  }
  return tiles;
}

nlohmann::json light_data(const std::string &home_assistant_name, std::optional<std::string> light_group, bool ceiling) {
  nlohmann::json data = django_light_data();
  data["home_assistant_name"] = home_assistant_name;
  data["is_ceiling_light"] = ceiling;
  if (light_group) {
    data["light_group"] = *light_group; // A row from before light groups has no such key.
  }
  return data;
}

void receive_light_on(const std::string &home_assistant_name, int brightness_255, uint32_t kelvin) {
  auto event = home_assistant_state_changed(home_assistant_name, "on", {{"brightness", brightness_255}, {"color_mode", "color_temp"}, {"color_temp_kelvin", kelvin}});
  HomeAssistantManager::test_process_event(event);
}

void receive_state(const std::string &home_assistant_name, const std::string &state, const nlohmann::json &attributes = nlohmann::json::object()) {
  auto event = home_assistant_state_changed(home_assistant_name, state, attributes);
  HomeAssistantManager::test_process_event(event);
}

} // namespace

class RoomLayoutTest : public nspm_test::SendCaptureTest {
protected:
  void SetUp() override {
    nspm_test::SendCaptureTest::SetUp();
    set_optimistic_mode(false);
    // Rooms of their own per test: a room only publishes what differs from what it published last.
    const auto *test = ::testing::UnitTest::GetInstance()->current_test_info();
    room_id = nspm_test::create_room(fmt::format("Room layout {}", test->name()));
    other_room_id = nspm_test::create_room(fmt::format("Room layout other {}", test->name()));
    MQTT_Manager::test_take_published_messages();
  }

  void TearDown() override {
    // The test's rows are gone by now: unload what was loaded from them, and the rooms.
    for (int page_id : page_ids) {
      database_manager::database.remove<database_manager::RoomEntitiesPage>(page_id);
    }
    database_manager::database.remove<database_manager::Room>(room_id);
    database_manager::database.remove<database_manager::Room>(other_room_id);
    reload();
    set_optimistic_mode(false);
  }

  // Loads every entity type, then the rooms, as EntityManager::load_entities() does.
  static void reload() {
    EntityManager::load_lights();
    EntityManager::load_buttons();
    EntityManager::load_thermostats();
    EntityManager::load_media_players();
    EntityManager::load_covers();
    EntityManager::load_switches();
    EntityManager::load_scenes();
    EntityManager::load_rooms();
  }

  // Reloads, and returns the layouts the room published meanwhile.
  std::vector<NSPanelRoomLayout> reload_and_take_layouts() {
    reload();
    return parse_messages<NSPanelRoomLayout>(MQTT_Manager::test_take_published_messages(), layout_topic(room_id));
  }

  // Reloads, and returns the layout the room published meanwhile. It has to have published one.
  NSPanelRoomLayout reload_and_take_layout() {
    auto layouts = reload_and_take_layouts();
    EXPECT_EQ(layouts.size(), 1);
    return layouts.empty() ? NSPanelRoomLayout() : layouts.back();
  }

  static void update_entity(int id, const std::function<void(database_manager::Entity &)> &change) {
    auto row = database_manager::database.get<database_manager::Entity>(id);
    change(row);
    database_manager::database.update(row);
  }

  void update_room(const std::function<void(database_manager::Room &)> &change) {
    auto row = database_manager::database.get<database_manager::Room>(room_id);
    change(row);
    database_manager::database.update(row);
  }

  // A switch row in the room, as a default Home Assistant switch.
  std::unique_ptr<ScopedEntity> add_switch(const std::string &name, std::optional<int> room_order, int in_room = 0) {
    return std::make_unique<ScopedEntity>("switch", name, django_switch_data("home_assistant", "switch." + name), in_room == 0 ? room_id : in_room, 1, 0, room_order);
  }

  int room_id = 0;
  int other_room_id = 0;
  std::vector<int> page_ids; // Removed again in TearDown.
};

TEST_F(RoomLayoutTest, lists_every_entity_and_scene_of_the_room_in_room_order) {
  ScopedEntity light("light", "Island", light_data("light.island", "a", true), room_id, 1, 0, 3);
  ScopedEntity switch_entity("switch", "Fan", django_switch_data("home_assistant", "switch.fan"), room_id, 1, 0, 0);
  ScopedEntity button("button", "Doorbell", django_button_data("home_assistant", "button.doorbell"), room_id, 1, 0, 1);
  ScopedScene scene("home_assistant", "Dinner", "scene.dinner", room_id, 1, 0, 2);
  ScopedEntity player("media_player", "Kitchen Sonos", django_media_player_data("media_player.kitchen"), room_id, 1, 0, 4);
  ScopedEntity cover("cover", "Blind", django_cover_data("home_assistant", "cover.blind"), room_id, 1, 0, 5);
  ScopedEntity thermostat("thermostat", "Heat pump", django_thermostat_data("climate.hall"), room_id, 1, 0, 6);
  // Not in the room: another room's entity, and a scene that belongs to no room.
  ScopedEntity elsewhere("switch", "Elsewhere", django_switch_data("home_assistant", "switch.elsewhere"), other_room_id, 1, 0, 0);
  ScopedScene global_scene("home_assistant", "All off", "scene.all_off", std::nullopt, 1, 0, 0);

  auto layout = reload_and_take_layout();

  EXPECT_EQ(layout.room_id(), room_id);
  EXPECT_EQ(tiles_of(layout), (std::vector<TileSummary>{
                                  {NSPanelRoomLayout_Tile_Kind_SWITCH, switch_entity.id, "Fan"},
                                  {NSPanelRoomLayout_Tile_Kind_BUTTON, button.id, "Doorbell"},
                                  {NSPanelRoomLayout_Tile_Kind_SCENE, scene.id, "Dinner"},
                                  {NSPanelRoomLayout_Tile_Kind_LIGHT, light.id, "Island"},
                                  {NSPanelRoomLayout_Tile_Kind_MEDIA_PLAYER, player.id, "Kitchen Sonos"},
                                  {NSPanelRoomLayout_Tile_Kind_COVER, cover.id, "Blind"},
                                  {NSPanelRoomLayout_Tile_Kind_THERMOSTAT, thermostat.id, "Heat pump"},
                              }));
}

// The layout is config: retained, and published on the room's own layout topic.
TEST_F(RoomLayoutTest, is_published_retained_on_the_rooms_layout_topic) {
  ScopedEntity switch_entity("switch", "Fan", django_switch_data("home_assistant", "switch.fan"), room_id, 1, 0, 0);
  reload();

  auto messages = MQTT_Manager::test_take_published_messages();
  bool found = false;
  for (const auto &message : messages) {
    if (message.topic == layout_topic(room_id)) {
      found = true;
      EXPECT_TRUE(message.retain);
    }
  }
  EXPECT_TRUE(found);
}

TEST_F(RoomLayoutTest, rows_not_placed_yet_come_last_and_ties_go_by_id) {
  auto a = add_switch("a", std::nullopt);
  auto b = add_switch("b", 2);
  auto c = add_switch("c", std::nullopt);
  auto d = add_switch("d", 2);   // Same place as b, a later row.
  auto e = add_switch("e", 0);   // The last row, but placed first.
  ScopedScene scene("home_assistant", "Dinner", "scene.dinner", room_id, 1, 0, 1);

  auto layout = reload_and_take_layout();

  std::vector<int> ids;
  std::vector<NSPanelRoomLayout_Tile_Kind> kinds;
  for (const auto &tile : layout.tiles()) {
    ids.push_back(tile.id());
    kinds.push_back(tile.kind());
  }
  EXPECT_EQ(ids, (std::vector<int>{e->id, scene.id, b->id, d->id, a->id, c->id}));
  EXPECT_EQ(kinds[1], NSPanelRoomLayout_Tile_Kind_SCENE);
}

TEST_F(RoomLayoutTest, state_topic_is_the_entitys_own_per_kind) {
  ScopedEntity light("light", "Island", light_data("light.island", "a", true), room_id, 1, 0, 0);
  ScopedEntity switch_entity("switch", "Fan", django_switch_data("home_assistant", "switch.fan"), room_id, 1, 0, 1);
  ScopedEntity button("button", "Doorbell", django_button_data("home_assistant", "button.doorbell"), room_id, 1, 0, 2);
  ScopedScene scene("home_assistant", "Dinner", "scene.dinner", room_id, 1, 0, 3);
  ScopedEntity player("media_player", "Kitchen Sonos", django_media_player_data("media_player.kitchen"), room_id, 1, 0, 4);
  ScopedEntity cover("cover", "Blind", django_cover_data("home_assistant", "cover.blind"), room_id, 1, 0, 5);
  ScopedEntity thermostat("thermostat", "Heat pump", django_thermostat_data("climate.hall"), room_id, 1, 0, 6);

  auto layout = reload_and_take_layout();

  ASSERT_EQ(layout.tiles_size(), 7);
  EXPECT_EQ(layout.tiles(0).mqtt_state_topic(), entity_topic("lights", light.id));
  EXPECT_EQ(layout.tiles(1).mqtt_state_topic(), entity_topic("switches", switch_entity.id));
  EXPECT_EQ(layout.tiles(2).mqtt_state_topic(), ""); // A button has no state.
  EXPECT_EQ(layout.tiles(3).mqtt_state_topic(), ""); // Nor does a scene.
  EXPECT_EQ(layout.tiles(4).mqtt_state_topic(), entity_topic("media_players", player.id));
  EXPECT_EQ(layout.tiles(5).mqtt_state_topic(), entity_topic("covers", cover.id));
  EXPECT_EQ(layout.tiles(6).mqtt_state_topic(), entity_topic("thermostats", thermostat.id));
}

TEST_F(RoomLayoutTest, density_and_group_names_come_from_the_room) {
  update_room([](auto &room) {
    room.tile_density = 8;
    room.light_group_a_name = "Spots";
    room.light_group_b_name = "Lamps";
  });

  auto layout = reload_and_take_layout();

  EXPECT_EQ(layout.tile_density(), 8);
  EXPECT_EQ(layout.light_group_a_name(), "Spots");
  EXPECT_EQ(layout.light_group_b_name(), "Lamps");
  EXPECT_EQ(layout.tiles_size(), 0);
}

TEST_F(RoomLayoutTest, an_entity_that_could_not_be_loaded_gets_no_tile) {
  auto working = add_switch("working", 0);
  ScopedEntity unsupported("button", "Zigbee", django_button_data("zigbee", ""), room_id, 1, 0, 1);

  auto layout = reload_and_take_layout();

  EXPECT_EQ(tiles_of(layout), (std::vector<TileSummary>{{NSPanelRoomLayout_Tile_Kind_SWITCH, working->id, "working"}}));
}

TEST_F(RoomLayoutTest, a_reload_with_nothing_changed_publishes_nothing) {
  auto fan = add_switch("fan", 0);
  ScopedScene scene("home_assistant", "Dinner", "scene.dinner", room_id, 1, 0, 1);
  reload_and_take_layout();

  EXPECT_TRUE(reload_and_take_layouts().empty());
  EXPECT_TRUE(reload_and_take_layouts().empty());
}

TEST_F(RoomLayoutTest, renaming_an_entity_publishes_the_layout_again) {
  auto fan = add_switch("fan", 0);
  reload_and_take_layout();

  update_entity(fan->id, [](auto &row) { row.friendly_name = "Ceiling fan"; });
  auto layout = reload_and_take_layout();

  EXPECT_EQ(tiles_of(layout), (std::vector<TileSummary>{{NSPanelRoomLayout_Tile_Kind_SWITCH, fan->id, "Ceiling fan"}}));
}

TEST_F(RoomLayoutTest, renaming_a_scene_publishes_the_layout_again) {
  ScopedScene scene("home_assistant", "Dinner", "scene.dinner", room_id, 1, 0, 0);
  reload_and_take_layout();

  database_manager::database.update_all(sqlite_orm::set(sqlite_orm::c(&database_manager::Scene::friendly_name) = "Supper"),
                                        sqlite_orm::where(sqlite_orm::c(&database_manager::Scene::id) == scene.id));
  auto layout = reload_and_take_layout();

  EXPECT_EQ(tiles_of(layout), (std::vector<TileSummary>{{NSPanelRoomLayout_Tile_Kind_SCENE, scene.id, "Supper"}}));
}

TEST_F(RoomLayoutTest, adding_and_removing_entities_publishes_the_layout_again) {
  auto fan = add_switch("fan", 0);
  reload_and_take_layout();

  int lamp_id;
  {
    auto lamp = add_switch("lamp", 1);
    lamp_id = lamp->id;
    auto layout = reload_and_take_layout();
    EXPECT_EQ(layout.tiles_size(), 2);
    EXPECT_EQ(layout.tiles(1).id(), lamp_id);
  }

  auto layout = reload_and_take_layout();
  ASSERT_EQ(layout.tiles_size(), 1);
  EXPECT_EQ(layout.tiles(0).id(), fan->id);
}

TEST_F(RoomLayoutTest, moving_an_entity_to_another_room_publishes_the_layout_again) {
  auto fan = add_switch("fan", 0);
  auto lamp = add_switch("lamp", 1);
  reload_and_take_layout();

  update_entity(lamp->id, [this](auto &row) { row.room_id = other_room_id; });
  auto layout = reload_and_take_layout();

  EXPECT_EQ(tiles_of(layout), (std::vector<TileSummary>{{NSPanelRoomLayout_Tile_Kind_SWITCH, fan->id, "fan"}}));
}

TEST_F(RoomLayoutTest, changing_the_order_publishes_the_layout_again) {
  auto fan = add_switch("fan", 0);
  auto lamp = add_switch("lamp", 1);
  reload_and_take_layout();

  update_entity(fan->id, [](auto &row) { row.room_order = 5; });
  auto layout = reload_and_take_layout();

  ASSERT_EQ(layout.tiles_size(), 2);
  EXPECT_EQ(layout.tiles(0).id(), lamp->id);
  EXPECT_EQ(layout.tiles(1).id(), fan->id);
}

TEST_F(RoomLayoutTest, changing_the_density_or_a_group_name_publishes_the_layout_again) {
  update_room([](auto &room) { room.tile_density = 4; });
  EXPECT_EQ(reload_and_take_layout().tile_density(), 4);

  update_room([](auto &room) { room.light_group_a_name = "Spots"; });
  EXPECT_EQ(reload_and_take_layout().light_group_a_name(), "Spots");

  update_room([](auto &room) { room.light_group_b_name = "Lamps"; });
  EXPECT_EQ(reload_and_take_layout().light_group_b_name(), "Lamps");
}

// clear_retain() can't be observed by what is published, but it is sent (and the retained copy forgotten) once the
// server is connected, so the last message for the topic is an empty retained one.
TEST_F(RoomLayoutTest, removing_the_room_clears_the_retained_layout) {
  auto fan = add_switch("fan", 0);
  reload_and_take_layout();
  MQTT_Manager::test_take_sent_messages();

  database_manager::database.remove<database_manager::Room>(other_room_id);
  EntityManager::load_rooms(); // The other room, which is not the one under test, is gone.
  MQTT_Manager::test_set_broker_connected(true);
  MQTT_Manager::test_send_buffered_messages();
  auto other_layout_messages = nspm_test::mqtt_sent_to(layout_topic(other_room_id));
  MQTT_Manager::test_set_broker_connected(false);

  ASSERT_FALSE(other_layout_messages.empty());
  EXPECT_EQ(other_layout_messages.back().payload, "");
  EXPECT_TRUE(other_layout_messages.back().retain);
  EXPECT_FALSE(EntityManager::get_room(other_room_id).has_value());
}

// Status

class RoomStatusGroupsTest : public RoomLayoutTest {
protected:
  // The last status the room published since the last call, once the lights are loaded.
  std::optional<NSPanelRoomStatus> load_and_take_status() {
    EntityManager::load_lights();
    EntityManager::load_rooms();
    return take_status();
  }

  std::optional<NSPanelRoomStatus> take_status() {
    auto statuses = parse_messages<NSPanelRoomStatus>(MQTT_Manager::test_take_published_messages(), status_topic(room_id));
    if (statuses.empty()) {
      return std::nullopt;
    }
    return statuses.back();
  }

  static std::chrono::milliseconds backoff_time() {
    return std::chrono::milliseconds(MqttManagerConfig::get_setting_with_default<uint32_t>(MQTT_MANAGER_SETTING::ROOM_STATUS_BACKOFF_TIME));
  }

  // What the room status says for a colour temperature of the given kelvin.
  static int color_temperature_percent(uint32_t kelvin) {
    uint32_t min_kelvin = MqttManagerConfig::get_setting_with_default<uint32_t>(MQTT_MANAGER_SETTING::COLOR_TEMP_MIN);
    uint32_t max_kelvin = MqttManagerConfig::get_setting_with_default<uint32_t>(MQTT_MANAGER_SETTING::COLOR_TEMP_MAX);
    uint8_t percent = (((float)kelvin - min_kelvin) / (max_kelvin - min_kelvin)) * 100;
    return MqttManagerConfig::get_setting_with_default<bool>(MQTT_MANAGER_SETTING::REVERSE_COLOR_TEMP) ? 100 - percent : percent;
  }

  static uint32_t kelvin_at(int quarters) {
    uint32_t min_kelvin = MqttManagerConfig::get_setting_with_default<uint32_t>(MQTT_MANAGER_SETTING::COLOR_TEMP_MIN);
    uint32_t max_kelvin = MqttManagerConfig::get_setting_with_default<uint32_t>(MQTT_MANAGER_SETTING::COLOR_TEMP_MAX);
    return min_kelvin + (max_kelvin - min_kelvin) / 4 * quarters;
  }
};

TEST_F(RoomStatusGroupsTest, lights_are_counted_by_light_group) {
  // None of these is on an entities page: the room's lights are the rows with its id.
  ScopedEntity a_on("light", "A on", light_data("light.a_on", "a", true), room_id, 1, 0, 0);
  ScopedEntity a_off("light", "A off", light_data("light.a_off", "a", true), room_id, 1, 0, 1);
  ScopedEntity b_on("light", "B on", light_data("light.b_on", "b", false), room_id, 1, 0, 2);
  ScopedEntity b_off("light", "B off", light_data("light.b_off", "b", false), room_id, 1, 0, 3);
  ScopedEntity none_on("light", "No group on", light_data("light.none_on", "", false), room_id, 1, 0, 4);
  ScopedEntity none_off("light", "No group off", light_data("light.none_off", "", false), room_id, 1, 0, 5);
  EntityManager::load_lights();
  receive_light_on("light.a_on", 255, kelvin_at(1));
  receive_light_on("light.b_on", 128, kelvin_at(3));
  receive_light_on("light.none_on", 255, kelvin_at(2));

  auto status = load_and_take_status();

  ASSERT_TRUE(status.has_value());
  EXPECT_EQ(status->num_lights(), 6);
  EXPECT_EQ(status->num_lights_on(), 3);
  EXPECT_EQ(status->num_group_a_lights(), 2);
  EXPECT_EQ(status->num_group_a_lights_on(), 1);
  EXPECT_EQ(status->group_a_dim_level(), 100);
  EXPECT_EQ(status->group_a_color_temperature_value(), color_temperature_percent(kelvin_at(1)));
  EXPECT_EQ(status->num_group_b_lights(), 2);
  EXPECT_EQ(status->num_group_b_lights_on(), 1);
  EXPECT_EQ(status->group_b_dim_level(), 50);
  EXPECT_EQ(status->group_b_color_temperature_value(), color_temperature_percent(kelvin_at(3)));
}

// The fields from before light groups keep their values: ceiling lights by is_ceiling_light, and every other light, grouped or not, as a table light.
TEST_F(RoomStatusGroupsTest, ceiling_and_table_fields_are_filled_as_before) {
  ScopedEntity a_on("light", "A on", light_data("light.a_on", "a", true), room_id, 1, 0, 0);
  ScopedEntity b_on("light", "B on", light_data("light.b_on", "b", false), room_id, 1, 0, 1);
  ScopedEntity none_off("light", "No group off", light_data("light.none_off", "", false), room_id, 1, 0, 2);
  EntityManager::load_lights();
  receive_light_on("light.a_on", 255, kelvin_at(1));
  receive_light_on("light.b_on", 128, kelvin_at(3));

  auto status = load_and_take_status();

  ASSERT_TRUE(status.has_value());
  EXPECT_EQ(status->num_ceiling_lights(), 1);
  EXPECT_EQ(status->num_ceiling_lights_on(), 1);
  EXPECT_EQ(status->ceiling_lights_dim_level(), 100);
  EXPECT_EQ(status->ceiling_lights_color_temperature_value(), color_temperature_percent(kelvin_at(1)));
  EXPECT_EQ(status->num_table_lights(), 2);
  EXPECT_EQ(status->num_table_lights_on(), 1);
  EXPECT_EQ(status->table_lights_dim_level(), 50);
  EXPECT_EQ(status->table_lights_color_temperature_value(), color_temperature_percent(kelvin_at(3)));
}

// A row from before light groups has no "light_group": a ceiling light is in group A, any other in group B.
TEST_F(RoomStatusGroupsTest, a_light_without_a_light_group_key_follows_is_ceiling_light) {
  ScopedEntity ceiling("light", "Ceiling", light_data("light.ceiling", std::nullopt, true), room_id, 1, 0, 0);
  ScopedEntity lamp("light", "Lamp", light_data("light.lamp", std::nullopt, false), room_id, 1, 0, 1);
  ScopedEntity other_lamp("light", "Other lamp", light_data("light.other_lamp", std::nullopt, false), room_id, 1, 0, 2);

  auto status = load_and_take_status();

  ASSERT_TRUE(status.has_value());
  EXPECT_EQ(status->num_lights(), 3);
  EXPECT_EQ(status->num_group_a_lights(), 1);
  EXPECT_EQ(status->num_group_b_lights(), 2);
}

// The key wins over is_ceiling_light when it is there.
TEST_F(RoomStatusGroupsTest, the_light_group_key_wins_over_is_ceiling_light) {
  ScopedEntity ceiling_in_b("light", "Ceiling in B", light_data("light.ceiling_in_b", "b", true), room_id, 1, 0, 0);
  ScopedEntity lamp_in_a("light", "Lamp in A", light_data("light.lamp_in_a", "a", false), room_id, 1, 0, 1);
  ScopedEntity ceiling_in_none("light", "Ceiling in none", light_data("light.ceiling_in_none", "", true), room_id, 1, 0, 2);

  auto status = load_and_take_status();

  ASSERT_TRUE(status.has_value());
  EXPECT_EQ(status->num_lights(), 3);
  EXPECT_EQ(status->num_group_a_lights(), 1);
  EXPECT_EQ(status->num_group_b_lights(), 1);
}

TEST_F(RoomStatusGroupsTest, lights_not_controlled_from_the_main_page_are_not_counted_in_any_group) {
  auto hidden_data = light_data("light.hidden", "a", true);
  hidden_data["controlled_by_nspanel_main_page"] = false;
  ScopedEntity hidden("light", "Hidden", hidden_data, room_id, 1, 0, 0);
  ScopedEntity shown("light", "Shown", light_data("light.shown", "a", true), room_id, 1, 0, 1);

  auto status = load_and_take_status();

  ASSERT_TRUE(status.has_value());
  EXPECT_EQ(status->num_lights(), 1);
  EXPECT_EQ(status->num_group_a_lights(), 1);
}

// A light that is on no entities page used to be left out of the status, and changing it did not send one.
TEST_F(RoomStatusGroupsTest, a_change_to_a_light_that_is_on_no_page_sends_the_status) {
  ScopedEntity lamp("light", "Lamp", light_data("light.lamp", "b", false), room_id, 1, 0, 0);
  auto status = load_and_take_status();
  ASSERT_TRUE(status.has_value());
  ASSERT_EQ(status->num_lights_on(), 0);

  receive_light_on("light.lamp", 255, kelvin_at(2));
  std::this_thread::sleep_for(backoff_time() * 4);

  status = take_status();
  ASSERT_TRUE(status.has_value());
  EXPECT_EQ(status->num_lights_on(), 1);
  EXPECT_EQ(status->num_group_b_lights_on(), 1);
  EXPECT_EQ(status->group_b_dim_level(), 100);
}

// First media player

TEST_F(RoomLayoutTest, first_media_player_is_the_first_in_room_order) {
  ScopedEntity second_row("media_player", "Second", django_media_player_data("media_player.second"), room_id, 1, 0, 1);
  ScopedEntity first_row("media_player", "First", django_media_player_data("media_player.first"), room_id, 1, 0, 0); // A later row, placed first.
  ScopedEntity elsewhere("media_player", "Elsewhere", django_media_player_data("media_player.elsewhere"), other_room_id, 1, 0, 0);
  reload();
  auto room = EntityManager::get_room(room_id);
  ASSERT_TRUE(room.has_value());

  auto player = (*room)->first_media_player();

  ASSERT_TRUE(player);
  EXPECT_EQ(player->get_id(), first_row.id);

  // Reordered, it follows.
  update_entity(second_row.id, [](auto &row) { row.room_order = 0; });
  update_entity(first_row.id, [](auto &row) { row.room_order = 2; });
  reload();
  player = (*room)->first_media_player();
  ASSERT_TRUE(player);
  EXPECT_EQ(player->get_id(), second_row.id);
}

TEST_F(RoomLayoutTest, first_media_player_does_not_need_an_entities_page_and_is_none_for_a_room_without) {
  auto room = EntityManager::get_room(room_id);
  ASSERT_TRUE(room.has_value());
  EXPECT_FALSE((*room)->first_media_player());

  ScopedEntity player_row("media_player", "Kitchen", django_media_player_data("media_player.kitchen"), room_id, 987654, 0, 0); // No such page.
  reload();

  auto player = (*room)->first_media_player();
  ASSERT_TRUE(player);
  EXPECT_EQ(player->get_id(), player_row.id);
}

// Switch state

class SwitchStateTest : public nspm_test::SendCaptureTest {
protected:
  void SetUp() override {
    nspm_test::SendCaptureTest::SetUp();
    set_optimistic_mode(false);
  }

  void TearDown() override {
    set_optimistic_mode(false);
  }

  // The switch states published on the switch's topic since the last call.
  static std::vector<NSPanelEntityState> published_states(HomeAssistantSwitch &fan) {
    return parse_messages<NSPanelEntityState>(MQTT_Manager::test_take_published_messages(), fan.get_mqtt_state_topic());
  }
};

TEST_F(SwitchStateTest, state_topic_is_the_switches_own) {
  ScopedEntity row("switch", "Fan", django_switch_data("home_assistant", "switch.fan"));
  HomeAssistantSwitch fan(row.id);

  EXPECT_EQ(fan.get_mqtt_state_topic(), entity_topic("switches", row.id));
}

TEST_F(SwitchStateTest, publishes_its_initial_state) {
  ScopedEntity row("switch", "Fan", django_switch_data("home_assistant", "switch.fan"));
  MQTT_Manager::test_take_published_messages();

  HomeAssistantSwitch fan(row.id);

  auto states = published_states(fan);
  ASSERT_EQ(states.size(), 1);
  ASSERT_TRUE(states[0].has_switch_());
  EXPECT_EQ(states[0].switch_().switch_id(), row.id);
  EXPECT_EQ(states[0].switch_().name(), "Fan");
  EXPECT_FALSE(states[0].switch_().state());
}

TEST_F(SwitchStateTest, publishes_state_changes_from_home_assistant) {
  ScopedEntity row("switch", "Fan", django_switch_data("home_assistant", "switch.fan"));
  HomeAssistantSwitch fan(row.id);
  published_states(fan);

  receive_state("switch.fan", "on");
  auto on_states = published_states(fan);
  receive_state("switch.fan", "off");
  auto off_states = published_states(fan);

  ASSERT_EQ(on_states.size(), 1);
  EXPECT_TRUE(on_states[0].switch_().state());
  ASSERT_EQ(off_states.size(), 1);
  EXPECT_FALSE(off_states[0].switch_().state());
}

TEST_F(SwitchStateTest, an_unchanged_state_is_not_published_again) {
  ScopedEntity row("switch", "Fan", django_switch_data("home_assistant", "switch.fan"));
  HomeAssistantSwitch fan(row.id);
  receive_state("switch.fan", "on");
  published_states(fan);

  receive_state("switch.fan", "on");
  fan.send_state_update_to_nspanel();

  EXPECT_TRUE(published_states(fan).empty());
}

TEST_F(SwitchStateTest, optimistic_mode_publishes_the_new_state_when_turned_on) {
  set_optimistic_mode(true);
  ScopedEntity row("switch", "Fan", django_switch_data("home_assistant", "switch.fan"));
  HomeAssistantSwitch fan(row.id);
  published_states(fan);

  fan.turn_on(true);

  auto states = published_states(fan);
  ASSERT_EQ(states.size(), 1);
  EXPECT_TRUE(states[0].switch_().state());
}

// A slot with a state topic opens an entity detail page on firmware from before the room layouts, which can't show a switch.
TEST_F(RoomLayoutTest, the_old_entities_page_keeps_an_empty_topic_for_a_switch) {
  database_manager::RoomEntitiesPage page;
  page.room_id = room_id;
  page.page_type = 4;
  page.is_scenes_page = false;
  int page_id = database_manager::database.insert(page);
  page_ids.push_back(page_id);
  ScopedEntity fan("switch", "Fan", django_switch_data("home_assistant", "switch.fan"), room_id, page_id, 0, 0);
  ScopedEntity lamp("light", "Lamp", light_data("light.lamp", "b", false), room_id, page_id, 1, 1);
  EntityManager::load_switches();
  EntityManager::load_lights();
  MQTT_Manager::test_take_published_messages();

  EntityManager::load_rooms();

  auto pages = parse_messages<NSPanelRoomEntitiesPage>(MQTT_Manager::test_take_published_messages(), fmt::format("nspanel/mqttmanager_{}/entity_pages/{}/state", manager_address(), page_id));
  ASSERT_FALSE(pages.empty());
  ASSERT_EQ(pages.back().entities_size(), 2);
  EXPECT_EQ(pages.back().entities(0).type(), NSPanelRoomEntitiesPage_EntitySlot_EntityType_ENTITY_TYPE_SWITCH);
  EXPECT_EQ(pages.back().entities(0).mqtt_state_topic(), "");
  EXPECT_EQ(pages.back().entities(1).type(), NSPanelRoomEntitiesPage_EntitySlot_EntityType_ENTITY_TYPE_LIGHT);
  EXPECT_EQ(pages.back().entities(1).mqtt_state_topic(), entity_topic("lights", lamp.id)); // Other kinds are as before.
}

// Tapping a tile

class TileTapTest : public RoomLayoutTest {
protected:
  static void tap(NSPanelRoomLayout_Tile_Kind kind, int id) {
    NSPanelMQTTManagerCommand command;
    command.set_nspanel_id(0);
    command.mutable_tile_tap()->set_kind(kind);
    command.mutable_tile_tap()->set_id(id);
    EntityManager::test_process_command(command);
  }

  // The only service call a tap sent.
  static nlohmann::json only_call() {
    auto calls = home_assistant_service_calls();
    EXPECT_EQ(calls.size(), 1);
    return calls.empty() ? nlohmann::json::object() : calls[0];
  }

  // Loads the rows, and forgets what was sent while doing so.
  static void load() {
    reload();
    home_assistant_service_calls();
  }
};

TEST_F(TileTapTest, a_light_that_is_off_is_turned_on) {
  ScopedEntity light("light", "Lamp", light_data("light.lamp", "b", false), room_id, 1, 0, 0);
  load();

  tap(NSPanelRoomLayout_Tile_Kind_LIGHT, light.id);

  auto call = only_call();
  EXPECT_EQ(call["domain"], "light");
  EXPECT_EQ(call["service"], "turn_on");
  EXPECT_EQ(call["target"]["entity_id"], "light.lamp");
}

TEST_F(TileTapTest, a_light_that_is_on_is_turned_off) {
  ScopedEntity light("light", "Lamp", light_data("light.lamp", "b", false), room_id, 1, 0, 0);
  load();
  receive_light_on("light.lamp", 255, 3000);

  tap(NSPanelRoomLayout_Tile_Kind_LIGHT, light.id);

  auto call = only_call();
  EXPECT_EQ(call["service"], "turn_off");
  EXPECT_EQ(call["target"]["entity_id"], "light.lamp");
}

// Turned on to the level the room's lights are at, whether or not they are on an entities page.
TEST_F(TileTapTest, a_light_is_turned_on_to_the_average_brightness_of_the_rooms_lights_that_are_on) {
  ScopedEntity off("light", "Off", light_data("light.off", "b", false), room_id, 1, 0, 0);
  ScopedEntity on("light", "On", light_data("light.on", "a", true), room_id, 1, 0, 1);
  load();
  receive_light_on("light.on", 255, 3000);

  tap(NSPanelRoomLayout_Tile_Kind_LIGHT, off.id);

  auto call = only_call();
  EXPECT_EQ(call["service"], "turn_on");
  EXPECT_EQ(call["service_data"]["brightness_pct"], 100);
}

TEST_F(TileTapTest, a_switch_is_toggled) {
  ScopedEntity fan("switch", "Fan", django_switch_data("home_assistant", "switch.fan"), room_id, 1, 0, 0);
  load();

  tap(NSPanelRoomLayout_Tile_Kind_SWITCH, fan.id);
  auto on_call = only_call();
  receive_state("switch.fan", "on");
  tap(NSPanelRoomLayout_Tile_Kind_SWITCH, fan.id);
  auto off_call = only_call();

  EXPECT_EQ(on_call["domain"], "switch");
  EXPECT_EQ(on_call["service"], "turn_on");
  EXPECT_EQ(off_call["service"], "turn_off");
  EXPECT_EQ(off_call["target"]["entity_id"], "switch.fan");
}

TEST_F(TileTapTest, a_button_is_pressed) {
  ScopedEntity button("button", "Doorbell", django_button_data("home_assistant", "button.doorbell"), room_id, 1, 0, 0);
  load();

  tap(NSPanelRoomLayout_Tile_Kind_BUTTON, button.id);

  auto call = only_call();
  EXPECT_EQ(call["domain"], "button");
  EXPECT_EQ(call["service"], "press");
  EXPECT_EQ(call["target"]["entity_id"], "button.doorbell");
}

TEST_F(TileTapTest, a_scene_is_activated) {
  ScopedScene scene("home_assistant", "Dinner", "scene.dinner", room_id, 1, 0, 0);
  load();

  tap(NSPanelRoomLayout_Tile_Kind_SCENE, scene.id);

  auto call = only_call();
  EXPECT_EQ(call["domain"], "scene");
  EXPECT_EQ(call["service"], "turn_on");
  EXPECT_EQ(call["target"]["entity_id"], "scene.dinner");
}

TEST_F(TileTapTest, a_media_player_that_is_playing_is_paused) {
  ScopedEntity player("media_player", "Kitchen", django_media_player_data("media_player.kitchen"), room_id, 1, 0, 0);
  load();
  receive_state("media_player.kitchen", "playing", {{"volume_level", 0.5}});
  home_assistant_service_calls();

  tap(NSPanelRoomLayout_Tile_Kind_MEDIA_PLAYER, player.id);

  auto call = only_call();
  EXPECT_EQ(call["domain"], "media_player");
  EXPECT_EQ(call["service"], "media_pause");
}

TEST_F(TileTapTest, a_media_player_that_is_not_playing_is_played) {
  ScopedEntity player("media_player", "Kitchen", django_media_player_data("media_player.kitchen"), room_id, 1, 0, 0);
  load();

  for (const std::string state : {"paused", "idle", "off"}) {
    receive_state("media_player.kitchen", state, {{"volume_level", 0.5}});
    home_assistant_service_calls();

    tap(NSPanelRoomLayout_Tile_Kind_MEDIA_PLAYER, player.id);

    auto call = only_call();
    EXPECT_EQ(call["service"], "media_play") << state;
  }
}

TEST_F(TileTapTest, a_cover_that_is_moving_is_stopped_whichever_way) {
  ScopedEntity cover("cover", "Blind", django_cover_data("home_assistant", "cover.blind"), room_id, 1, 0, 0);
  load();

  for (const std::string state : {"opening", "closing"}) {
    receive_state("cover.blind", state, {{"current_position", 40}, {"supported_features", 1 | 2 | 4 | 8}, {"device_class", "blind"}});
    home_assistant_service_calls();

    tap(NSPanelRoomLayout_Tile_Kind_COVER, cover.id);

    auto call = only_call();
    EXPECT_EQ(call["domain"], "cover");
    EXPECT_EQ(call["service"], "stop_cover") << state;
  }
}

// One cover reports a position, the other only its state.
TEST_F(TileTapTest, an_open_cover_is_closed) {
  ScopedEntity blind("cover", "Blind", django_cover_data("home_assistant", "cover.blind"), room_id, 1, 0, 0);
  ScopedEntity shade("cover", "Shade", django_cover_data("home_assistant", "cover.shade"), room_id, 1, 0, 1);
  load();
  receive_state("cover.blind", "open", {{"current_position", 100}, {"supported_features", 1 | 2 | 4 | 8}, {"device_class", "blind"}});
  receive_state("cover.shade", "open", {{"supported_features", 1 | 2 | 8}, {"device_class", "shade"}});
  home_assistant_service_calls();

  tap(NSPanelRoomLayout_Tile_Kind_COVER, blind.id);
  auto with_position = only_call();
  tap(NSPanelRoomLayout_Tile_Kind_COVER, shade.id);
  auto without_position = only_call();

  EXPECT_EQ(with_position["service"], "close_cover");
  EXPECT_EQ(with_position["target"]["entity_id"], "cover.blind");
  EXPECT_EQ(without_position["service"], "close_cover");
  EXPECT_EQ(without_position["target"]["entity_id"], "cover.shade");
}

TEST_F(TileTapTest, a_closed_cover_is_opened) {
  ScopedEntity blind("cover", "Blind", django_cover_data("home_assistant", "cover.blind"), room_id, 1, 0, 0);
  ScopedEntity shade("cover", "Shade", django_cover_data("home_assistant", "cover.shade"), room_id, 1, 0, 1);
  load();
  receive_state("cover.blind", "closed", {{"current_position", 0}, {"supported_features", 1 | 2 | 4 | 8}, {"device_class", "blind"}});
  receive_state("cover.shade", "closed", {{"supported_features", 1 | 2 | 8}, {"device_class", "shade"}});
  home_assistant_service_calls();

  tap(NSPanelRoomLayout_Tile_Kind_COVER, blind.id);
  auto with_position = only_call();
  tap(NSPanelRoomLayout_Tile_Kind_COVER, shade.id);
  auto without_position = only_call();

  EXPECT_EQ(with_position["service"], "open_cover");
  EXPECT_EQ(with_position["target"]["entity_id"], "cover.blind");
  EXPECT_EQ(without_position["service"], "open_cover");
  EXPECT_EQ(without_position["target"]["entity_id"], "cover.shade");
}

// As a quick toggle always has: a cover that has not reported its state, or a garage door, gate or door, is left to the
// panel's detail page.
TEST_F(TileTapTest, a_cover_without_a_known_state_or_that_is_a_garage_door_is_left_alone) {
  ScopedEntity cover("cover", "Garage", django_cover_data("home_assistant", "cover.garage"), room_id, 1, 0, 0);
  load();

  tap(NSPanelRoomLayout_Tile_Kind_COVER, cover.id);
  EXPECT_TRUE(home_assistant_service_calls().empty());

  receive_state("cover.garage", "closed", {{"current_position", 0}, {"supported_features", 1 | 2}, {"device_class", "garage"}});
  home_assistant_service_calls();
  tap(NSPanelRoomLayout_Tile_Kind_COVER, cover.id);
  EXPECT_TRUE(home_assistant_service_calls().empty());
}

TEST_F(TileTapTest, a_thermostat_tap_does_nothing) {
  ScopedEntity thermostat("thermostat", "Heat pump", django_thermostat_data("climate.hall"), room_id, 1, 0, 0);
  load();

  tap(NSPanelRoomLayout_Tile_Kind_THERMOSTAT, thermostat.id);

  EXPECT_TRUE(home_assistant_service_calls().empty());
}

TEST_F(TileTapTest, a_tap_on_an_unknown_id_or_kind_is_ignored_with_a_warning) {
  auto fan = add_switch("fan", 0);
  load();
  nspm_test::ScopedErrorLog log(spdlog::level::warn);

  tap(NSPanelRoomLayout_Tile_Kind_SWITCH, fan->id + 1000); // No such switch.
  tap(NSPanelRoomLayout_Tile_Kind_LIGHT, fan->id);         // The id of a switch is not a light's.
  tap(NSPanelRoomLayout_Tile_Kind_KIND_UNSPECIFIED, fan->id);

  EXPECT_TRUE(home_assistant_service_calls().empty());
  auto errors = log.errors();
  EXPECT_EQ(std::count_if(errors.begin(), errors.end(), [](auto &error) { return error.find("found no such entity") != std::string::npos; }), 2);
  EXPECT_EQ(std::count_if(errors.begin(), errors.end(), [](auto &error) { return error.find("unknown kind") != std::string::npos; }), 1);
}

// The overview's "All covers" row

class RoomCoversCommandTest : public TileTapTest {
protected:
  static void send(int room, NSPanelMQTTManagerCommand_CoverCommand_Action action) {
    NSPanelMQTTManagerCommand command;
    command.set_nspanel_id(0);
    command.mutable_room_covers_command()->set_room_id(room);
    command.mutable_room_covers_command()->set_action(action);
    EntityManager::test_process_command(command);
  }

  static void report(const std::string &name, const std::string &state) {
    receive_state(name, state, {{"current_position", 40}, {"supported_features", 1 | 2 | 4 | 8}, {"device_class", "blind"}});
  }

  // The entity ids the calls of the given service targeted, sorted.
  static std::vector<std::string> targets(const std::string &service) {
    std::vector<std::string> result;
    for (auto &call : home_assistant_service_calls()) {
      EXPECT_EQ(call["service"], service);
      result.push_back(call["target"]["entity_id"]);
    }
    std::sort(result.begin(), result.end());
    return result;
  }
};

TEST_F(RoomCoversCommandTest, open_close_and_stop_reach_every_cover_of_the_room_and_no_other) {
  ScopedEntity blind("cover", "Blind", django_cover_data("home_assistant", "cover.blind"), room_id, 1, 0, 0);
  ScopedEntity shade("cover", "Shade", django_cover_data("home_assistant", "cover.shade"), room_id, 1, 0, 1);
  ScopedEntity other("cover", "Other", django_cover_data("home_assistant", "cover.other"), other_room_id, 1, 0, 0);
  load();
  for (const std::string name : {"cover.blind", "cover.shade", "cover.other"}) {
    report(name, "open");
  }
  home_assistant_service_calls();
  const std::vector<std::string> both = {"cover.blind", "cover.shade"};

  send(room_id, NSPanelMQTTManagerCommand_CoverCommand_Action_OPEN);
  EXPECT_EQ(targets("open_cover"), both);
  send(room_id, NSPanelMQTTManagerCommand_CoverCommand_Action_CLOSE);
  EXPECT_EQ(targets("close_cover"), both);
  send(room_id, NSPanelMQTTManagerCommand_CoverCommand_Action_STOP);
  EXPECT_EQ(targets("stop_cover"), both);
}

TEST_F(RoomCoversCommandTest, a_cover_that_cannot_do_the_action_is_skipped) {
  ScopedEntity blind("cover", "Blind", django_cover_data("home_assistant", "cover.blind"), room_id, 1, 0, 0);
  ScopedEntity gate("cover", "Gate", django_cover_data("home_assistant", "cover.gate"), room_id, 1, 0, 1);
  load();
  report("cover.blind", "open");
  receive_state("cover.gate", "open", {{"supported_features", 1 | 2}, {"device_class", "gate"}}); // No stop.
  home_assistant_service_calls();

  send(room_id, NSPanelMQTTManagerCommand_CoverCommand_Action_STOP);

  EXPECT_EQ(targets("stop_cover"), std::vector<std::string>{"cover.blind"});
}

TEST_F(RoomCoversCommandTest, an_unknown_room_is_ignored_with_a_warning) {
  ScopedEntity blind("cover", "Blind", django_cover_data("home_assistant", "cover.blind"), room_id, 1, 0, 0);
  load();
  report("cover.blind", "open");
  home_assistant_service_calls();
  nspm_test::ScopedErrorLog log(spdlog::level::warn);

  send(other_room_id + 100000, NSPanelMQTTManagerCommand_CoverCommand_Action_CLOSE);

  EXPECT_TRUE(home_assistant_service_calls().empty());
  auto errors = log.errors();
  EXPECT_EQ(std::count_if(errors.begin(), errors.end(), [](auto &error) { return error.find("no such room") != std::string::npos; }), 1);
}

TEST_F(RoomCoversCommandTest, a_tilt_action_is_ignored_with_a_warning) {
  ScopedEntity blind("cover", "Blind", django_cover_data("home_assistant", "cover.blind"), room_id, 1, 0, 0);
  load();
  report("cover.blind", "open");
  home_assistant_service_calls();
  nspm_test::ScopedErrorLog log(spdlog::level::warn);

  send(room_id, NSPanelMQTTManagerCommand_CoverCommand_Action_OPEN_TILT);
  send(room_id, NSPanelMQTTManagerCommand_CoverCommand_Action_NONE);

  EXPECT_TRUE(home_assistant_service_calls().empty());
  auto errors = log.errors();
  EXPECT_EQ(std::count_if(errors.begin(), errors.end(), [](auto &error) { return error.find("unsupported action") != std::string::npos; }), 2);
}

TEST_F(RoomCoversCommandTest, a_room_without_covers_is_fine) {
  load();

  send(room_id, NSPanelMQTTManagerCommand_CoverCommand_Action_CLOSE);

  EXPECT_TRUE(home_assistant_service_calls().empty());
}

// Saving a scene from its tile

TEST_F(RoomLayoutTest, only_nspm_scene_tiles_can_be_saved) {
  ScopedEntity light("light", "Lamp", light_data("light.lamp", "a", false), room_id, 1, 0, 0);
  ScopedScene nspm_scene("nspm_scene", "Supper", "", room_id, 1, 1, 1);
  ScopedScene ha_scene("home_assistant", "Dinner", "scene.dinner", room_id, 1, 2, 2);

  auto layout = reload_and_take_layout();

  ASSERT_EQ(layout.tiles_size(), 3);
  EXPECT_FALSE(layout.tiles(0).can_save()); // The light.
  EXPECT_EQ(layout.tiles(1).id(), nspm_scene.id);
  EXPECT_TRUE(layout.tiles(1).can_save());
  EXPECT_EQ(layout.tiles(2).id(), ha_scene.id);
  EXPECT_FALSE(layout.tiles(2).can_save());
}

class SaveSceneTest : public RoomLayoutTest {
protected:
  static constexpr int scene_page_id = 7171;
  static constexpr int scene_slot = 2;

  void TearDown() override {
    database_manager::database.remove_all<database_manager::SceneLightState>();
    RoomLayoutTest::TearDown();
  }

  static void save_from_tile(int scene_id) {
    NSPanelMQTTManagerCommand command;
    command.set_nspanel_id(0);
    command.mutable_save_scene()->set_scene_id(scene_id);
    EntityManager::test_process_command(command);
  }

  // The command older firmware sends, through the CommandManager like an MQTT message.
  static void save_from_page_slot(int page_id, int slot) {
    NSPanelMQTTManagerCommand command;
    command.set_nspanel_id(0);
    command.mutable_save_scene_command()->set_entity_page_id(page_id);
    command.mutable_save_scene_command()->set_entity_slot(slot);
    CommandManager::process_command("", command.SerializeAsString());
  }

  static std::vector<database_manager::SceneLightState> saved_states(int scene_id) {
    return database_manager::database.get_all<database_manager::SceneLightState>(sqlite_orm::where(sqlite_orm::c(&database_manager::SceneLightState::scene_id) == scene_id));
  }
};

TEST_F(SaveSceneTest, saves_the_rooms_light_states_into_an_nspm_scene) {
  ScopedEntity light("light", "Lamp", light_data("light.lamp", "a", false), room_id, 1, 0, 0);
  ScopedScene scene("nspm_scene", "Supper", "", room_id, scene_page_id, scene_slot, 1);
  reload();
  receive_light_on("light.lamp", 128, 3000);

  save_from_tile(scene.id);

  auto states = saved_states(scene.id);
  ASSERT_EQ(states.size(), 1);
  EXPECT_EQ(states[0].light_id, light.id);
  EXPECT_GT(states[0].light_level, 0);
  EXPECT_EQ(states[0].color_mode, "dimmer");
}

TEST_F(SaveSceneTest, saves_the_same_as_the_older_command) {
  ScopedEntity light("light", "Lamp", light_data("light.lamp", "a", false), room_id, 1, 0, 0);
  ScopedScene by_tile("nspm_scene", "By tile", "", room_id, scene_page_id, scene_slot, 1);
  ScopedScene by_slot("nspm_scene", "By slot", "", room_id, scene_page_id + 1, scene_slot, 2);
  reload();
  receive_light_on("light.lamp", 128, 3000);

  save_from_tile(by_tile.id);
  save_from_page_slot(scene_page_id + 1, scene_slot);

  auto from_tile = saved_states(by_tile.id);
  auto from_slot = saved_states(by_slot.id);
  ASSERT_EQ(from_tile.size(), 1);
  ASSERT_EQ(from_slot.size(), 1);
  EXPECT_EQ(from_tile[0].light_id, from_slot[0].light_id);
  EXPECT_EQ(from_tile[0].light_level, from_slot[0].light_level);
  EXPECT_EQ(from_tile[0].color_mode, from_slot[0].color_mode);
  EXPECT_EQ(from_tile[0].color_temperature, from_slot[0].color_temperature);
  EXPECT_EQ(from_tile[0].hue, from_slot[0].hue);
  EXPECT_EQ(from_tile[0].saturation, from_slot[0].saturation);
}

TEST_F(SaveSceneTest, the_older_command_still_saves) {
  ScopedEntity light("light", "Lamp", light_data("light.lamp", "a", false), room_id, 1, 0, 0);
  ScopedScene scene("nspm_scene", "Supper", "", room_id, scene_page_id, scene_slot, 1);
  reload();
  receive_light_on("light.lamp", 128, 3000);

  save_from_page_slot(scene_page_id, scene_slot);

  EXPECT_EQ(saved_states(scene.id).size(), 1);
}

TEST_F(SaveSceneTest, an_unknown_scene_id_is_ignored) {
  ScopedEntity light("light", "Lamp", light_data("light.lamp", "a", false), room_id, 1, 0, 0);
  reload();
  receive_light_on("light.lamp", 128, 3000);

  save_from_tile(987654);

  EXPECT_TRUE(database_manager::database.get_all<database_manager::SceneLightState>().empty());
}

TEST_F(SaveSceneTest, a_home_assistant_scene_is_ignored) {
  ScopedEntity light("light", "Lamp", light_data("light.lamp", "a", false), room_id, 1, 0, 0);
  ScopedScene scene("home_assistant", "Dinner", "scene.dinner", room_id, 1, 1, 1);
  reload();
  receive_light_on("light.lamp", 128, 3000);

  save_from_tile(scene.id);

  EXPECT_TRUE(saved_states(scene.id).empty());
  EXPECT_TRUE(home_assistant_service_calls().empty());
}
