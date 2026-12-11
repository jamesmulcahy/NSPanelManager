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

TEST(MqttManagerConfigTest, parse_log_level_knows_every_level) {
  EXPECT_EQ(MqttManagerConfig::parse_log_level("error"), spdlog::level::err);
  EXPECT_EQ(MqttManagerConfig::parse_log_level("warning"), spdlog::level::warn);
  EXPECT_EQ(MqttManagerConfig::parse_log_level("info"), spdlog::level::info);
  EXPECT_EQ(MqttManagerConfig::parse_log_level("debug"), spdlog::level::debug);
  EXPECT_EQ(MqttManagerConfig::parse_log_level("trace"), spdlog::level::trace);
}

TEST(MqttManagerConfigTest, parse_log_level_rejects_unknown_values) {
  EXPECT_FALSE(MqttManagerConfig::parse_log_level("").has_value());
  EXPECT_FALSE(MqttManagerConfig::parse_log_level("verbose").has_value());
  EXPECT_FALSE(MqttManagerConfig::parse_log_level("INFO").has_value());
}

TEST(MqttManagerConfigTest, resolve_log_level_uses_db_without_env) {
  auto resolved = MqttManagerConfig::resolve_log_level(nullptr, "info");
  EXPECT_EQ(resolved.level, spdlog::level::info);
  EXPECT_STREQ(resolved.source, "db");
  EXPECT_FALSE(resolved.value_was_unknown);
}

TEST(MqttManagerConfigTest, resolve_log_level_env_wins_over_db) {
  auto resolved = MqttManagerConfig::resolve_log_level("error", "trace");
  EXPECT_EQ(resolved.level, spdlog::level::err);
  EXPECT_STREQ(resolved.source, "env");
  EXPECT_FALSE(resolved.value_was_unknown);
}

TEST(MqttManagerConfigTest, resolve_log_level_empty_env_is_ignored) {
  auto resolved = MqttManagerConfig::resolve_log_level("", "warning");
  EXPECT_EQ(resolved.level, spdlog::level::warn);
  EXPECT_STREQ(resolved.source, "db");
}

TEST(MqttManagerConfigTest, resolve_log_level_unknown_falls_back_to_debug) {
  auto from_db = MqttManagerConfig::resolve_log_level(nullptr, "loud");
  EXPECT_EQ(from_db.level, spdlog::level::debug);
  EXPECT_TRUE(from_db.value_was_unknown);

  // An unknown env value is not rescued by a valid DB value: the env var is what was asked for.
  auto from_env = MqttManagerConfig::resolve_log_level("loud", "error");
  EXPECT_EQ(from_env.level, spdlog::level::debug);
  EXPECT_STREQ(from_env.source, "env");
  EXPECT_TRUE(from_env.value_was_unknown);
}
