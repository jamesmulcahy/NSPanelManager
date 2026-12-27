// TodoEntity: following a Home Assistant to-do list, publishing it to the panels, and ticking items.

#include "test_helpers.hpp"

#include <cstdlib>
#include <ctime>
#include <entity_manager/entity_manager.hpp>
#include <fmt/format.h>
#include <gtest/gtest.h>
#include <memory>
#include <protobuf_nspanel.pb.h>
#include <protobuf_nspanel_entity.pb.h>
#include <room/room.hpp>
#include <string>
#include <thread>
#include <todo/todo.hpp>
#include <vector>

using nspm_test::ScopedEntity;

namespace {

nlohmann::json django_todo_data(const std::string &home_assistant_name) {
  return {{"controller", "home_assistant"}, {"home_assistant_name", home_assistant_name}};
}

nlohmann::json item(const std::string &uid, const std::string &summary, const std::string &status = "needs_action") {
  return {{"uid", uid}, {"summary", summary}, {"status", status}};
}

// Sets TZ for a scope.
class ScopedTimezone {
public:
  explicit ScopedTimezone(const char *timezone) {
    const char *old = std::getenv("TZ");
    _had_old = old != nullptr;
    if (old) {
      _old = old;
    }
    setenv("TZ", timezone, 1);
    tzset();
  }
  ~ScopedTimezone() {
    if (_had_old) {
      setenv("TZ", _old.c_str(), 1);
    } else {
      unsetenv("TZ");
    }
    tzset();
  }

private:
  bool _had_old = false;
  std::string _old;
};

} // namespace

class TodoTest : public nspm_test::SendCaptureTest {
protected:
  void SetUp() override {
    nspm_test::SendCaptureTest::SetUp();
    HomeAssistantManager::test_set_authenticated(true);
    row = std::make_unique<ScopedEntity>("todo", "Alex routine", django_todo_data("todo.alex_routine"), 5);
    todo = std::make_unique<TodoEntity>(row->id);
  }

  void TearDown() override {
    todo.reset();
    row.reset();
    HomeAssistantManager::test_set_send_hook(nullptr);
    HomeAssistantManager::test_disconnect();
    HomeAssistantManager::test_set_authenticated(false);
    HomeAssistantManager::test_take_sent_messages();
    EntityManager::load_todos();
  }

  // A vector, so that a braced list of one item is a list and not that item.
  void receive_items(const std::vector<nlohmann::json> &items) {
    nlohmann::json array = nlohmann::json::array();
    for (const auto &entry : items) {
      array.push_back(entry);
    }
    HomeAssistantManager::test_deliver_event(HomeAssistantManager::test_subscription_id(todo->get_subscription_handle()), {{"items", array}});
  }

  std::optional<NSPanelEntityState_Todo> last_published_state() {
    auto messages = nspm_test::mqtt_published_to(todo->get_mqtt_state_topic());
    if (messages.empty()) {
      return std::nullopt;
    }
    EXPECT_TRUE(messages.back().retain);
    NSPanelEntityState state;
    EXPECT_TRUE(state.ParseFromString(messages.back().payload));
    return state.todo();
  }

  std::unique_ptr<ScopedEntity> row;
  std::unique_ptr<TodoEntity> todo;
};

TEST_F(TodoTest, loads_config_and_publishes_an_unavailable_state_until_home_assistant_answers) {
  EXPECT_EQ(todo->get_name(), "Alex routine");
  EXPECT_EQ(todo->get_room_id(), 5);
  EXPECT_EQ(todo->get_type(), MQTT_MANAGER_ENTITY_TYPE::TODO);
  EXPECT_EQ(todo->get_controller(), MQTT_MANAGER_ENTITY_CONTROLLER::HOME_ASSISTANT);
  EXPECT_FALSE(todo->can_toggle());
  EXPECT_EQ(todo->get_mqtt_state_topic(), fmt::format("nspanel/mqttmanager_{}/entities/todos/{}/state", MqttManagerConfig::get_setting_with_default<std::string>(MQTT_MANAGER_SETTING::MANAGER_ADDRESS), row->id));

  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_EQ(state->todo_id(), row->id);
  EXPECT_EQ(state->name(), "Alex routine");
  EXPECT_FALSE(state->available());
  EXPECT_EQ(state->items_size(), 0);
}

namespace {
// A list's row in web_todolist, as saving any of its entities in the web UI writes it.
class ScopedTodoList {
public:
  explicit ScopedTodoList(database_manager::TodoList settings) : row(std::move(settings)) { row.id = database_manager::database.insert(row); }
  ~ScopedTodoList() { database_manager::database.remove<database_manager::TodoList>(row.id); }
  ScopedTodoList(const ScopedTodoList &) = delete;
  ScopedTodoList &operator=(const ScopedTodoList &) = delete;
  void save() { database_manager::database.update(row); }

  database_manager::TodoList row;
};

database_manager::TodoList todo_list_settings(const std::string &home_assistant_name) {
  database_manager::TodoList settings;
  settings.home_assistant_name = home_assistant_name;
  return settings;
}
} // namespace

TEST_F(TodoTest, sound_settings_default_when_the_list_has_no_row) {
  ScopedTodoList other([] {
    auto settings = todo_list_settings("todo.oliver_routine");
    settings.added_sound = "other:d=8:c";
    settings.pin_seconds = 5;
    return settings;
  }());
  todo->reload_config();
  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_EQ(state->added_sound(), "");
  EXPECT_EQ(state->reminder_sound(), "");
  EXPECT_EQ(state->reminder_interval_seconds(), 15u * 60);
  EXPECT_EQ(state->pin_seconds(), 60u);
}

TEST_F(TodoTest, sound_settings_are_on_every_published_state) {
  ScopedTodoList list(todo_list_settings("todo.alex_routine"));
  list.row.added_sound = "add:d=8,o=6,b=200:c,e";
  list.row.reminder_sound = "rem:d=4,o=5,b=100:g";
  list.row.reminder_interval_minutes = 30;
  list.row.pin_seconds = 0;
  list.save();
  todo->reload_config(); // As saving the entity in the web UI does.

  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_FALSE(state->available());
  EXPECT_EQ(state->added_sound(), "add:d=8,o=6,b=200:c,e");
  EXPECT_EQ(state->reminder_sound(), "rem:d=4,o=5,b=100:g");
  EXPECT_EQ(state->reminder_interval_seconds(), 1800u);
  EXPECT_EQ(state->pin_seconds(), 0u);

  receive_items({item("a", "One")});
  state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_TRUE(state->available());
  EXPECT_EQ(state->added_sound(), "add:d=8,o=6,b=200:c,e");
  EXPECT_EQ(state->reminder_interval_seconds(), 1800u);
  EXPECT_EQ(state->pin_seconds(), 0u);
}

TEST_F(TodoTest, a_list_in_two_rooms_has_the_same_sound_settings_in_both) {
  ScopedTodoList list(todo_list_settings("todo.alex_routine"));
  list.row.added_sound = "add:d=8,o=6,b=200:c,e";
  list.save();
  ScopedEntity office_row("todo", "Alex routine", django_todo_data("todo.alex_routine"), 6);
  TodoEntity office(office_row.id); // Read when the entity is created
  auto office_state = [&] {
    auto messages = nspm_test::mqtt_published_to(office.get_mqtt_state_topic());
    NSPanelEntityState state;
    EXPECT_FALSE(messages.empty());
    if (!messages.empty()) {
      EXPECT_TRUE(state.ParseFromString(messages.back().payload));
    }
    return state.todo();
  };
  EXPECT_EQ(office_state().added_sound(), "add:d=8,o=6,b=200:c,e");

  list.row.added_sound = "new:d=8:g";
  list.row.reminder_interval_minutes = 45;
  list.save();
  // Reading a state takes every message published so far, so read each room's after its own reload.
  todo->reload_config();
  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_EQ(state->added_sound(), "new:d=8:g");
  EXPECT_EQ(state->reminder_interval_seconds(), 45u * 60);
  office.reload_config();
  auto in_office = office_state();
  EXPECT_EQ(in_office.added_sound(), "new:d=8:g");
  EXPECT_EQ(in_office.reminder_interval_seconds(), 45u * 60);
}

TEST_F(TodoTest, saving_new_sound_settings_republishes_an_available_list_without_resubscribing) {
  receive_items({item("a", "One")});
  long handle = todo->get_subscription_handle();
  ScopedTodoList list(todo_list_settings("todo.alex_routine"));
  list.row.reminder_interval_minutes = 5;
  list.save();
  nspm_test::mqtt_published_to(todo->get_mqtt_state_topic());
  todo->reload_config();

  EXPECT_EQ(todo->get_subscription_handle(), handle);
  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_TRUE(state->available());
  ASSERT_EQ(state->items_size(), 1);
  EXPECT_EQ(state->reminder_interval_seconds(), 300u);
}

TEST_F(TodoTest, out_of_range_sound_settings_are_clamped) {
  ScopedTodoList list(todo_list_settings("todo.alex_routine"));
  list.row.reminder_interval_minutes = 0;
  list.row.pin_seconds = 100000;
  list.save();
  todo->reload_config();
  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_EQ(state->reminder_interval_seconds(), 60u);
  EXPECT_EQ(state->pin_seconds(), 600u);

  list.row.reminder_interval_minutes = 9999;
  list.row.pin_seconds = -3;
  list.save();
  todo->reload_config();
  state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_EQ(state->reminder_interval_seconds(), 240u * 60);
  EXPECT_EQ(state->pin_seconds(), 0u);
}

TEST_F(TodoTest, an_available_state_always_has_the_items_home_assistant_sent) {
  // The panel takes the first state it sees as its baseline, so no state may say available with a partial list.
  for (const auto &message : nspm_test::mqtt_published_to(todo->get_mqtt_state_topic())) {
    NSPanelEntityState state;
    ASSERT_TRUE(state.ParseFromString(message.payload));
    EXPECT_FALSE(state.todo().available());
  }
  receive_items({item("a", "One"), item("b", "Two")});
  todo->reload_config(); // Saving the list in the web UI.
  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_TRUE(state->available());
  EXPECT_EQ(state->items_size(), 2);
}

TEST_F(TodoTest, subscribes_to_the_list) {
  auto sent = HomeAssistantManager::test_take_sent_messages();
  bool found = false;
  for (const auto &message : sent) {
    if (message.value("type", "") == "todo/item/subscribe") {
      found = true;
      EXPECT_EQ(message["entity_id"], "todo.alex_routine");
    }
  }
  EXPECT_TRUE(found);
  EXPECT_GT(HomeAssistantManager::test_subscription_id(todo->get_subscription_handle()), 0);
}

TEST_F(TodoTest, publishes_the_items_in_home_assistants_order) {
  last_published_state();
  receive_items({item("a", "Brush teeth"), item("b", "Get dressed", "completed"), item("c", "Pack bag")});

  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_TRUE(state->available());
  ASSERT_EQ(state->items_size(), 3);
  EXPECT_EQ(state->items(0).uid(), "a");
  EXPECT_EQ(state->items(0).summary(), "Brush teeth");
  EXPECT_FALSE(state->items(0).completed());
  EXPECT_EQ(state->items(1).uid(), "b");
  EXPECT_TRUE(state->items(1).completed());
  EXPECT_EQ(state->items(2).uid(), "c");
  EXPECT_EQ(state->open_count(), 2);
}

TEST_F(TodoTest, each_event_replaces_the_whole_list) {
  receive_items({item("a", "One"), item("b", "Two")});
  last_published_state();
  receive_items({item("b", "Two", "completed")});

  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  ASSERT_EQ(state->items_size(), 1);
  EXPECT_EQ(state->items(0).uid(), "b");
  EXPECT_EQ(state->open_count(), 0);
}

TEST_F(TodoTest, caps_the_items_at_forty_but_counts_every_open_one) {
  std::vector<nlohmann::json> items;
  for (int i = 0; i < 45; i++) {
    items.push_back(item(fmt::format("u{}", i), fmt::format("Item {}", i)));
  }
  receive_items(items);

  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_EQ(state->items_size(), 40);
  EXPECT_EQ(state->items(39).uid(), "u39");
  EXPECT_EQ(state->open_count(), 45);
}

TEST_F(TodoTest, cuts_a_long_summary_on_a_utf8_boundary) {
  // "é" is two bytes: 119 ASCII bytes then é would end mid-character at 120.
  std::string summary = std::string(119, 'a') + "\xC3\xA9" + "tail";
  receive_items({item("a", summary)});

  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_EQ(state->items(0).summary(), std::string(119, 'a'));

  EXPECT_EQ(TodoEntity::cut_utf8(std::string(119, 'a') + "\xC3\xA9", 120), std::string(119, 'a'));
  EXPECT_EQ(TodoEntity::cut_utf8(std::string(118, 'a') + "\xC3\xA9", 120), std::string(118, 'a') + "\xC3\xA9");
  EXPECT_EQ(TodoEntity::cut_utf8("short", 120), "short");
}

TEST_F(TodoTest, takes_the_icon_from_the_first_token_of_the_description) {
  nlohmann::json with_icon = item("a", "Brush teeth");
  with_icon["description"] = "mdi:toothbrush  and more text";
  nlohmann::json other_description = item("b", "Other");
  other_description["description"] = "Do it properly mdi:toothbrush";
  nlohmann::json bad_icon = item("c", "Bad");
  bad_icon["description"] = "mdi:Tooth_Brush";
  receive_items({with_icon, other_description, bad_icon, item("d", "None")});

  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_EQ(state->items(0).icon(), "toothbrush");
  EXPECT_EQ(state->items(1).icon(), "");
  EXPECT_EQ(state->items(2).icon(), "");
  EXPECT_EQ(state->items(3).icon(), "");
  EXPECT_EQ(TodoEntity::parse_icon("mdi:tooth-brush-2"), "tooth-brush-2");
  EXPECT_EQ(TodoEntity::parse_icon("mdi:"), "");
}

TEST_F(TodoTest, parses_a_date_only_due_as_local_midnight) {
  ScopedTimezone timezone("UTC-2"); // Two hours ahead of UTC, no DST.
  nlohmann::json dated = item("a", "Dated");
  dated["due"] = "2026-12-07";
  receive_items({dated});

  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_TRUE(state->items(0).due_is_date());
  // 2026-12-07 00:00 at UTC+2 is 2026-12-06 22:00 UTC.
  EXPECT_EQ(state->items(0).due(), 1796594400);
}

TEST_F(TodoTest, parses_a_datetime_due_with_an_offset) {
  nlohmann::json timed = item("a", "Timed");
  timed["due"] = "2026-12-07T07:30:00-05:00";
  nlohmann::json utc = item("b", "Utc");
  utc["due"] = "2026-12-07T12:30:00+00:00";
  nlohmann::json none = item("c", "None");
  receive_items({timed, utc, none});

  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_FALSE(state->items(0).due_is_date());
  EXPECT_EQ(state->items(0).due(), 1796646600); // 2026-12-07 12:30:00 UTC
  EXPECT_EQ(state->items(1).due(), 1796646600);
  EXPECT_EQ(state->items(2).due(), 0);
  EXPECT_FALSE(state->items(2).due_is_date());
}

TEST_F(TodoTest, ignores_a_due_it_cannot_parse) {
  int64_t seconds = 0;
  bool is_date = false;
  EXPECT_FALSE(TodoEntity::parse_due("tomorrow", seconds, is_date));
  EXPECT_FALSE(TodoEntity::parse_due("2026-13-01", seconds, is_date));
  EXPECT_FALSE(TodoEntity::parse_due("2026-12-07T25:00:00+00:00", seconds, is_date));
}

TEST_F(TodoTest, a_failed_subscription_makes_the_list_unavailable_with_no_items) {
  receive_items({item("a", "One")});
  last_published_state();

  long id = HomeAssistantManager::test_subscription_id(todo->get_subscription_handle());
  HomeAssistantManager::test_deliver_result(id, {{"code", "not_found"}, {"message", "Entity not found"}}, false);

  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_FALSE(state->available());
  EXPECT_EQ(state->items_size(), 0);
  EXPECT_EQ(state->open_count(), 0);
}

namespace {
size_t count_todo_subscribes(const std::vector<nlohmann::json> &messages) {
  size_t count = 0;
  for (const auto &message : messages) {
    if (message.value("type", "") == "todo/item/subscribe") {
      count++;
    }
  }
  return count;
}

// Waits for the retry thread to send `count` subscribes in total, a little longer than that to catch extra ones.
size_t wait_for_todo_subscribes(size_t count) {
  size_t seen = 0;
  for (int i = 0; i < 200 && seen < count; i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    seen += count_todo_subscribes(HomeAssistantManager::test_take_sent_messages());
  }
  return seen;
}
} // namespace

class TodoRetryTest : public TodoTest {
protected:
  void SetUp() override {
    TodoTest::SetUp();
    HomeAssistantManager::test_set_subscription_retry_delays({std::chrono::milliseconds(20), std::chrono::milliseconds(40)});
    HomeAssistantManager::test_take_sent_messages();
  }

  void TearDown() override {
    TodoTest::TearDown();
    HomeAssistantManager::test_set_subscription_retry_delays({std::chrono::seconds(10), std::chrono::seconds(30), std::chrono::seconds(60)});
  }

  void refuse_subscription() {
    long id = HomeAssistantManager::test_subscription_id(todo->get_subscription_handle());
    ASSERT_GT(id, 0);
    HomeAssistantManager::test_deliver_result(id, {{"code", "unknown_command"}, {"message", "Unknown command."}}, false);
  }
};

TEST_F(TodoRetryTest, a_refused_subscription_is_sent_again_until_home_assistant_accepts_it) {
  refuse_subscription();
  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_FALSE(state->available());
  EXPECT_TRUE(HomeAssistantManager::test_subscription_retry_pending(todo->get_subscription_handle()));

  ASSERT_EQ(wait_for_todo_subscribes(1), 1u);
  refuse_subscription(); // Still refused: it is tried once more.
  state = last_published_state();
  EXPECT_FALSE(state->available());
  ASSERT_EQ(wait_for_todo_subscribes(1), 1u);

  receive_items({item("a", "Brush teeth"), item("b", "Get dressed")});
  state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_TRUE(state->available());
  EXPECT_EQ(state->items_size(), 2);
  EXPECT_FALSE(HomeAssistantManager::test_subscription_retry_pending(todo->get_subscription_handle()));

  // Accepted: nothing more is sent.
  EXPECT_EQ(wait_for_todo_subscribes(1), 0u);
}

TEST_F(TodoRetryTest, a_retry_does_not_duplicate_a_live_subscription) {
  refuse_subscription();
  ASSERT_EQ(wait_for_todo_subscribes(1), 1u);
  long handle = todo->get_subscription_handle();
  EXPECT_GT(HomeAssistantManager::test_subscription_id(handle), 0);
  // A reconnect right after the retry sends nothing a second time.
  HomeAssistantManager::test_authenticate();
  EXPECT_EQ(count_todo_subscribes(HomeAssistantManager::test_take_sent_messages()), 0u);
}

TEST_F(TodoRetryTest, a_reconnect_sends_the_subscription_and_cancels_the_pending_retry) {
  HomeAssistantManager::test_set_subscription_retry_delays({std::chrono::milliseconds(300)});
  refuse_subscription();
  long handle = todo->get_subscription_handle();
  EXPECT_TRUE(HomeAssistantManager::test_subscription_retry_pending(handle));
  HomeAssistantManager::test_disconnect();
  HomeAssistantManager::test_authenticate();
  EXPECT_EQ(count_todo_subscribes(HomeAssistantManager::test_take_sent_messages()), 1u);
  EXPECT_FALSE(HomeAssistantManager::test_subscription_retry_pending(handle));
  EXPECT_EQ(wait_for_todo_subscribes(1), 0u); // The retry delay passes without a second send.
  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  EXPECT_EQ(count_todo_subscribes(HomeAssistantManager::test_take_sent_messages()), 0u);
}

TEST_F(TodoRetryTest, unsubscribing_cancels_a_pending_retry) {
  HomeAssistantManager::test_set_subscription_retry_delays({std::chrono::milliseconds(100)});
  refuse_subscription();
  long handle = todo->get_subscription_handle();
  EXPECT_TRUE(HomeAssistantManager::test_subscription_retry_pending(handle));
  todo.reset(); // Destroying the entity unsubscribes.
  EXPECT_FALSE(HomeAssistantManager::test_subscription_retry_pending(handle));
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  EXPECT_EQ(count_todo_subscribes(HomeAssistantManager::test_take_sent_messages()), 0u);
}

TEST_F(TodoRetryTest, reload_config_resubscribes_an_unavailable_list_at_once) {
  HomeAssistantManager::test_set_subscription_retry_delays({std::chrono::seconds(60)});
  refuse_subscription();
  HomeAssistantManager::test_take_sent_messages();
  todo->reload_config();

  EXPECT_EQ(count_todo_subscribes(HomeAssistantManager::test_take_sent_messages()), 1u);
  EXPECT_GT(HomeAssistantManager::test_subscription_id(todo->get_subscription_handle()), 0);
  EXPECT_FALSE(HomeAssistantManager::test_subscription_retry_pending(todo->get_subscription_handle()));
  receive_items({item("a", "One")});
  auto state = last_published_state();
  ASSERT_TRUE(state.has_value());
  EXPECT_TRUE(state->available());
}

TEST_F(TodoTest, reload_config_of_an_available_list_keeps_its_subscription) {
  receive_items({item("a", "One")});
  long handle = todo->get_subscription_handle();
  HomeAssistantManager::test_take_sent_messages();
  todo->reload_config();
  EXPECT_EQ(todo->get_subscription_handle(), handle);
  EXPECT_EQ(count_todo_subscribes(HomeAssistantManager::test_take_sent_messages()), 0u);
}

TEST_F(TodoTest, destroying_the_entity_ends_the_subscription) {
  long handle = todo->get_subscription_handle();
  ASSERT_GT(handle, 0);
  ASSERT_GT(HomeAssistantManager::test_subscription_id(handle), 0);
  HomeAssistantManager::test_take_sent_messages();

  todo.reset();

  EXPECT_EQ(HomeAssistantManager::test_subscription_id(handle), 0);
  bool unsubscribed = false;
  for (const auto &message : HomeAssistantManager::test_take_sent_messages()) {
    if (message.value("type", "") == "unsubscribe_events") {
      unsubscribed = true;
    }
  }
  EXPECT_TRUE(unsubscribed);
}

// A tick or untick

class TodoCommandTest : public TodoTest {
protected:
  void send_item_command(const std::string &uid, bool completed) {
    NSPanelMQTTManagerCommand command;
    command.set_nspanel_id(0);
    auto *item_command = command.mutable_todo_item_command();
    item_command->set_todo_id(row->id);
    item_command->set_uid(uid);
    item_command->set_completed(completed);
    todo->command_callback(command);
  }
};

TEST_F(TodoCommandTest, a_tick_calls_update_item_and_fires_the_event_when_it_succeeds) {
  receive_items({item("a", "Brush teeth"), item("b", "Get dressed")});
  HomeAssistantManager::test_take_sent_messages();

  send_item_command("b", true);

  auto sent = HomeAssistantManager::test_take_sent_messages();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0]["type"], "call_service");
  EXPECT_EQ(sent[0]["domain"], "todo");
  EXPECT_EQ(sent[0]["service"], "update_item");
  EXPECT_EQ(sent[0]["target"], (nlohmann::json{{"entity_id", "todo.alex_routine"}}));
  EXPECT_EQ(sent[0]["service_data"], (nlohmann::json{{"item", "b"}, {"status", "completed"}}));
  EXPECT_FALSE(sent[0].contains("return_response"));

  // The event is only fired once Home Assistant has accepted the change.
  HomeAssistantManager::test_deliver_result(sent[0]["id"].get<long>(), nlohmann::json());
  auto after = HomeAssistantManager::test_take_sent_messages();
  ASSERT_EQ(after.size(), 1u);
  EXPECT_EQ(after[0]["type"], "fire_event");
  EXPECT_EQ(after[0]["event_type"], "nspanel_todo_item_toggled");
  const auto &data = after[0]["event_data"];
  EXPECT_EQ(data["entity_id"], "todo.alex_routine");
  EXPECT_EQ(data["todo_id"], row->id);
  EXPECT_EQ(data["uid"], "b");
  EXPECT_EQ(data["summary"], "Get dressed");
  EXPECT_EQ(data["completed"], true);
  EXPECT_EQ(data["room_id"], 5);
  EXPECT_EQ(data["panel_id"], 0);
  EXPECT_TRUE(data.contains("panel_name"));
  EXPECT_TRUE(data.contains("panel_mac"));
  EXPECT_TRUE(data.contains("room_name"));
}

TEST_F(TodoCommandTest, an_untick_reopens_the_item) {
  receive_items({item("a", "Brush teeth", "completed")});
  HomeAssistantManager::test_take_sent_messages();

  send_item_command("a", false);

  auto sent = HomeAssistantManager::test_take_sent_messages();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0]["service_data"], (nlohmann::json{{"item", "a"}, {"status", "needs_action"}}));
  HomeAssistantManager::test_deliver_result(sent[0]["id"].get<long>(), nlohmann::json());
  auto after = HomeAssistantManager::test_take_sent_messages();
  ASSERT_EQ(after.size(), 1u);
  EXPECT_EQ(after[0]["event_data"]["completed"], false);
}

TEST_F(TodoCommandTest, no_event_is_fired_when_home_assistant_refuses) {
  receive_items({item("a", "Brush teeth")});
  HomeAssistantManager::test_take_sent_messages();

  send_item_command("a", true);
  auto sent = HomeAssistantManager::test_take_sent_messages();
  ASSERT_EQ(sent.size(), 1u);
  HomeAssistantManager::test_deliver_result(sent[0]["id"].get<long>(), {{"code", "failed"}}, false);

  EXPECT_TRUE(HomeAssistantManager::test_take_sent_messages().empty());
}

TEST_F(TodoCommandTest, a_command_for_another_list_is_ignored) {
  receive_items({item("a", "Brush teeth")});
  HomeAssistantManager::test_take_sent_messages();

  NSPanelMQTTManagerCommand command;
  auto *item_command = command.mutable_todo_item_command();
  item_command->set_todo_id(row->id + 1000);
  item_command->set_uid("a");
  item_command->set_completed(true);
  todo->command_callback(command);

  EXPECT_TRUE(HomeAssistantManager::test_take_sent_messages().empty());
}

TEST_F(TodoCommandTest, the_event_names_the_room) {
  int room_id = nspm_test::create_room("Todo event room");
  {
    auto entity_row = database_manager::database.get<database_manager::Entity>(row->id);
    entity_row.room_id = room_id;
    database_manager::database.update(entity_row);
  }
  todo->reload_config();
  receive_items({item("a", "Brush teeth")});
  HomeAssistantManager::test_take_sent_messages();

  send_item_command("a", true);
  auto sent = HomeAssistantManager::test_take_sent_messages();
  ASSERT_EQ(sent.size(), 1u);
  HomeAssistantManager::test_deliver_result(sent[0]["id"].get<long>(), nlohmann::json());
  auto after = HomeAssistantManager::test_take_sent_messages();
  ASSERT_EQ(after.size(), 1u);
  EXPECT_EQ(after[0]["event_data"]["room_id"], room_id);
  EXPECT_EQ(after[0]["event_data"]["room_name"], "Todo event room");

  database_manager::database.remove<database_manager::Room>(room_id);
  EntityManager::load_rooms();
}

// The room layout and a tap

class TodoLayoutTest : public nspm_test::SendCaptureTest {
protected:
  void SetUp() override {
    nspm_test::SendCaptureTest::SetUp();
    HomeAssistantManager::test_set_authenticated(true);
    const auto *test = ::testing::UnitTest::GetInstance()->current_test_info();
    room_id = nspm_test::create_room(fmt::format("Todo layout {}", test->name()));
    MQTT_Manager::test_take_published_messages();
  }

  void TearDown() override {
    row.reset();
    database_manager::database.remove<database_manager::Room>(room_id);
    EntityManager::load_todos();
    EntityManager::load_rooms();
    HomeAssistantManager::test_disconnect();
    HomeAssistantManager::test_set_authenticated(false);
    HomeAssistantManager::test_take_sent_messages();
  }

  int room_id = 0;
  std::unique_ptr<ScopedEntity> row;
};

TEST_F(TodoLayoutTest, the_room_layout_has_a_todo_tile_with_the_state_topic) {
  row = std::make_unique<ScopedEntity>("todo", "Alex routine", django_todo_data("todo.alex_routine"), room_id, 0);
  EntityManager::load_todos();
  EntityManager::load_rooms();

  const std::string manager_address = MqttManagerConfig::get_setting_with_default<std::string>(MQTT_MANAGER_SETTING::MANAGER_ADDRESS);
  const std::string layout_topic = fmt::format("nspanel/mqttmanager_{}/room/{}/layout", manager_address, room_id);
  std::optional<NSPanelRoomLayout> layout;
  for (const auto &message : MQTT_Manager::test_take_published_messages()) {
    if (message.topic == layout_topic) {
      NSPanelRoomLayout parsed;
      ASSERT_TRUE(parsed.ParseFromString(message.payload));
      layout = parsed;
    }
  }
  ASSERT_TRUE(layout.has_value());
  ASSERT_EQ(layout->tiles_size(), 1);
  EXPECT_EQ(layout->tiles(0).kind(), NSPanelRoomLayout_Tile_Kind_TODO);
  EXPECT_EQ(layout->tiles(0).id(), row->id);
  EXPECT_EQ(layout->tiles(0).name(), "Alex routine");
  EXPECT_EQ(layout->tiles(0).mqtt_state_topic(), fmt::format("nspanel/mqttmanager_{}/entities/todos/{}/state", manager_address, row->id));
}

TEST_F(TodoLayoutTest, a_tap_on_a_todo_tile_does_nothing) {
  row = std::make_unique<ScopedEntity>("todo", "Alex routine", django_todo_data("todo.alex_routine"), room_id, 0);
  EntityManager::load_todos();
  HomeAssistantManager::test_take_sent_messages();
  MQTT_Manager::test_take_published_messages();

  NSPanelMQTTManagerCommand command;
  command.set_nspanel_id(0);
  command.mutable_tile_tap()->set_kind(NSPanelRoomLayout_Tile_Kind_TODO);
  command.mutable_tile_tap()->set_id(row->id);
  EntityManager::test_process_command(command);

  EXPECT_TRUE(HomeAssistantManager::test_take_sent_messages().empty());
  EXPECT_TRUE(MQTT_Manager::test_take_published_messages().empty());
}

TEST_F(TodoLayoutTest, load_todos_drops_a_list_whose_row_is_gone) {
  row = std::make_unique<ScopedEntity>("todo", "Alex routine", django_todo_data("todo.alex_routine"), room_id, 0);
  EntityManager::load_todos();
  EXPECT_TRUE(EntityManager::get_entity_by_id<TodoEntity>(MQTT_MANAGER_ENTITY_TYPE::TODO, row->id).has_value());
  int id = row->id;
  row.reset();
  EntityManager::load_todos();
  EXPECT_FALSE(EntityManager::get_entity_by_id<TodoEntity>(MQTT_MANAGER_ENTITY_TYPE::TODO, id).has_value());
}
