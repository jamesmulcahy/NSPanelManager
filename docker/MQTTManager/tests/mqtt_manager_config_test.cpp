#include <database_manager/database_manager.hpp>
#include <gtest/gtest.h>
#include <mqtt_manager_config/mqtt_manager_config.hpp>
#include <string>

namespace {

bool setting_exists(const std::string &name) {
  return database_manager::database.count<database_manager::SettingHolder>(sqlite_orm::where(sqlite_orm::c(&database_manager::SettingHolder::name) == name)) > 0;
}

void insert_setting(const std::string &name) {
  database_manager::SettingHolder setting;
  setting.name = name;
  setting.value = "";
  database_manager::database.insert(setting);
}

void remove_setting(const std::string &name) {
  database_manager::database.remove_all<database_manager::SettingHolder>(sqlite_orm::where(sqlite_orm::c(&database_manager::SettingHolder::name) == name));
}

std::string setting_value(const std::string &name) {
  auto rows = database_manager::database.get_all<database_manager::SettingHolder>(sqlite_orm::where(sqlite_orm::c(&database_manager::SettingHolder::name) == name));
  return rows.empty() ? "<no row>" : rows[0].value;
}

} // namespace

// The Settings table is shared with the web interface: rows MQTTManager doesn't know (web-only settings, the
// "removed_entity_page_<id>" markers EntityManager consumes later, keys from a newer version) must survive a reload.
TEST(MqttManagerConfigTest, populate_defaults_keeps_unknown_settings) {
  insert_setting("removed_entity_page_42");
  insert_setting("no_such_setting_for_this_test");

  MqttManagerConfig::populate_defaults();

  EXPECT_TRUE(setting_exists("removed_entity_page_42"));
  EXPECT_TRUE(setting_exists("no_such_setting_for_this_test"));

  remove_setting("removed_entity_page_42");
  remove_setting("no_such_setting_for_this_test");
}

TEST(MqttManagerConfigTest, populate_defaults_adds_missing_known_settings) {
  remove_setting("calendar_max_events");

  MqttManagerConfig::populate_defaults();

  EXPECT_EQ(setting_value("calendar_max_events"), "5");
}
