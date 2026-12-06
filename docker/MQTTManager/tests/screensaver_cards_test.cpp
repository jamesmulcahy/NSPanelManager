// The screensaver card settings that are sent to the panels in NSPanelConfig.

#include <gtest/gtest.h>
#include <nspanel/screensaver_cards.hpp>

using screensaver_cards::parse_cards;
using screensaver_cards::parse_seconds;

TEST(ScreensaverCards, empty_setting_means_no_cards) {
  EXPECT_TRUE(parse_cards("").empty());
  EXPECT_TRUE(parse_cards(" , ,").empty());
}

TEST(ScreensaverCards, calendar_with_seconds) {
  auto cards = parse_cards("calendar:15");

  ASSERT_EQ(cards.size(), 1u);
  EXPECT_EQ(cards[0].type, NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_CALENDAR);
  EXPECT_EQ(cards[0].seconds, 15);
}

TEST(ScreensaverCards, energy_after_the_calendar) {
  auto cards = parse_cards("calendar:10, Energy:20");

  ASSERT_EQ(cards.size(), 2u);
  EXPECT_EQ(cards[0].type, NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_CALENDAR);
  EXPECT_EQ(cards[1].type, NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_ENERGY);
  EXPECT_EQ(cards[1].seconds, 20);
}

TEST(ScreensaverCards, missing_or_bad_seconds_fall_back_to_ten) {
  for (const char *setting : {"calendar", "calendar:", "calendar:abc", "calendar:12x", "calendar:1.5"}) {
    auto cards = parse_cards(setting);
    ASSERT_EQ(cards.size(), 1u) << setting;
    EXPECT_EQ(cards[0].seconds, 10) << setting;
  }
}

TEST(ScreensaverCards, seconds_are_limited_to_3_to_300) {
  EXPECT_EQ(parse_cards("calendar:1")[0].seconds, 3);
  EXPECT_EQ(parse_cards("calendar:-5")[0].seconds, 3);
  EXPECT_EQ(parse_cards("calendar:3")[0].seconds, 3);
  EXPECT_EQ(parse_cards("calendar:300")[0].seconds, 300);
  EXPECT_EQ(parse_cards("calendar:9999")[0].seconds, 300);
}

TEST(ScreensaverCards, unknown_types_are_skipped_and_the_rest_kept) {
  auto cards = parse_cards("doorbell:5, calendar:20 ,bogus,Calendar:7");

  ASSERT_EQ(cards.size(), 2u);
  EXPECT_EQ(cards[0].seconds, 20);
  EXPECT_EQ(cards[1].seconds, 7);
}

TEST(ScreensaverCards, base_card_seconds) {
  EXPECT_EQ(parse_seconds("10"), 10);
  EXPECT_EQ(parse_seconds(" 25 "), 25);
  EXPECT_EQ(parse_seconds(""), 10);
  EXPECT_EQ(parse_seconds("soon"), 10);
  EXPECT_EQ(parse_seconds("2"), 3);
  EXPECT_EQ(parse_seconds("1000"), 300);
}

TEST(ScreensaverCards, apply_to_config_fills_both_fields) {
  NSPanelConfig config;
  config.add_screensaver_cards()->set_seconds(99); // Replaced, not appended to

  screensaver_cards::apply_to_config(config, "calendar:15", "20", "", {});

  ASSERT_EQ(config.screensaver_cards_size(), 1);
  EXPECT_EQ(config.screensaver_cards(0).type(), NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_CALENDAR);
  EXPECT_EQ(config.screensaver_cards(0).seconds(), 15);
  EXPECT_EQ(config.screensaver_base_card_seconds(), 20);
}

TEST(ScreensaverCards, now_playing_with_seconds) {
  auto cards = parse_cards("calendar:10, Now_Playing:25");

  ASSERT_EQ(cards.size(), 2u);
  EXPECT_EQ(cards[1].type, NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_NOW_PLAYING);
  EXPECT_EQ(cards[1].seconds, 25);
  EXPECT_EQ(parse_cards("now_playing")[0].seconds, 10);
}

TEST(ScreensaverCards, now_playing_card_carries_the_media_player_topic) {
  NSPanelConfig config;

  screensaver_cards::apply_to_config(config, "calendar:15,now_playing:12", "20", "nspanel/mqttmanager_x/entities/media_players/7/state", {});

  ASSERT_EQ(config.screensaver_cards_size(), 2);
  EXPECT_EQ(config.screensaver_cards(1).type(), NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_NOW_PLAYING);
  EXPECT_EQ(config.screensaver_cards(1).seconds(), 12);
  EXPECT_EQ(config.screensaver_media_player_topic(), "nspanel/mqttmanager_x/entities/media_players/7/state");
}

TEST(ScreensaverCards, now_playing_card_is_dropped_when_there_is_no_media_player) {
  NSPanelConfig config;
  config.set_screensaver_media_player_topic("stale"); // Cleared, not kept

  screensaver_cards::apply_to_config(config, "now_playing:12,calendar:15", "20", "", {});

  ASSERT_EQ(config.screensaver_cards_size(), 1);
  EXPECT_EQ(config.screensaver_cards(0).type(), NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_CALENDAR);
  EXPECT_EQ(config.screensaver_media_player_topic(), "");
}

TEST(ScreensaverCards, the_media_player_topic_is_left_empty_without_the_card) {
  NSPanelConfig config;

  screensaver_cards::apply_to_config(config, "calendar:15", "20", "nspanel/mqttmanager_x/entities/media_players/7/state", {});

  EXPECT_EQ(config.screensaver_media_player_topic(), "");
}

TEST(ScreensaverCards, todo_with_seconds) {
  auto cards = screensaver_cards::parse_cards("todo:15");

  ASSERT_EQ(cards.size(), 1u);
  EXPECT_EQ(cards[0].type, NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_TODO);
  EXPECT_EQ(cards[0].seconds, 15);
}

TEST(ScreensaverCards, todo_card_carries_the_topics_in_room_order) {
  NSPanelConfig config;

  screensaver_cards::apply_to_config(config, "calendar:15,todo:12", "20", "", {"nspanel/mqttmanager_x/entities/todos/2/state", "nspanel/mqttmanager_x/entities/todos/1/state"});

  ASSERT_EQ(config.screensaver_cards_size(), 2);
  EXPECT_EQ(config.screensaver_cards(1).type(), NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_TODO);
  EXPECT_EQ(config.screensaver_cards(1).seconds(), 12);
  ASSERT_EQ(config.screensaver_todo_topics_size(), 2);
  EXPECT_EQ(config.screensaver_todo_topics(0), "nspanel/mqttmanager_x/entities/todos/2/state");
  EXPECT_EQ(config.screensaver_todo_topics(1), "nspanel/mqttmanager_x/entities/todos/1/state");
}

TEST(ScreensaverCards, todo_topics_are_capped_at_three) {
  NSPanelConfig config;

  screensaver_cards::apply_to_config(config, "todo:10", "20", "", {"a", "b", "c", "d", "e"});

  ASSERT_EQ(config.screensaver_todo_topics_size(), 3);
  EXPECT_EQ(config.screensaver_todo_topics(0), "a");
  EXPECT_EQ(config.screensaver_todo_topics(2), "c");
}

TEST(ScreensaverCards, todo_card_is_dropped_when_there_are_no_lists) {
  NSPanelConfig config;

  screensaver_cards::apply_to_config(config, "todo:10,calendar:15", "20", "", {});

  ASSERT_EQ(config.screensaver_cards_size(), 1);
  EXPECT_EQ(config.screensaver_cards(0).type(), NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_CALENDAR);
  EXPECT_EQ(config.screensaver_todo_topics_size(), 0);
}

TEST(ScreensaverCards, the_todo_topics_are_cleared_when_the_card_is_removed) {
  NSPanelConfig config;
  screensaver_cards::apply_to_config(config, "todo:10", "20", "", {"a", "b"});
  ASSERT_EQ(config.screensaver_todo_topics_size(), 2);

  screensaver_cards::apply_to_config(config, "calendar:15", "20", "", {"a", "b"});

  EXPECT_EQ(config.screensaver_todo_topics_size(), 0);
  EXPECT_EQ(config.screensaver_cards_size(), 1);
}

TEST(ScreensaverCards, a_media_player_without_lists_keeps_now_playing_and_drops_the_todo_card) {
  NSPanelConfig config;

  screensaver_cards::apply_to_config(config, "now_playing:12,todo:10", "20", "nspanel/mqttmanager_x/entities/media_players/7/state", {});

  ASSERT_EQ(config.screensaver_cards_size(), 1);
  EXPECT_EQ(config.screensaver_cards(0).type(), NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_NOW_PLAYING);
  EXPECT_EQ(config.screensaver_media_player_topic(), "nspanel/mqttmanager_x/entities/media_players/7/state");
  EXPECT_EQ(config.screensaver_todo_topics_size(), 0);
}
