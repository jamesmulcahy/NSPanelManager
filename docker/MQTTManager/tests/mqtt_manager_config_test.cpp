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

} // namespace

// The config load cleans unknown settings before EntityManager clears the retained state of each removed entities page.
// Deleting the web interface's "removed_entity_page_<id>" markers there left those topics on the broker for good.
TEST(MqttManagerConfigTest, cleanup_keeps_removed_entity_page_markers_and_drops_unknown_settings) {
  insert_setting("removed_entity_page_42");
  insert_setting("no_such_setting_for_this_test");

  MqttManagerConfig::populate_default_and_clean();

  EXPECT_TRUE(setting_exists("removed_entity_page_42"));
  EXPECT_FALSE(setting_exists("no_such_setting_for_this_test"));

  remove_setting("removed_entity_page_42");
}
