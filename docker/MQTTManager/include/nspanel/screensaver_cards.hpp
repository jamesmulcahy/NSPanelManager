#ifndef MQTT_MANAGER_SCREENSAVER_CARDS_HPP
#define MQTT_MANAGER_SCREENSAVER_CARDS_HPP

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <protobuf_nspanel.pb.h>
#include <spdlog/spdlog.h>
#include <string>
#include <vector>

// Parsing of the "screensaver_cards" and "screensaver_base_card_seconds" settings, which are sent to the panels in NSPanelConfig.
namespace screensaver_cards {

constexpr int DEFAULT_SECONDS = 10;
constexpr int MIN_SECONDS = 3;
constexpr int MAX_SECONDS = 300;
// The to-do card shows one card per list in the home room. More than this don't fit the panel's page.
constexpr size_t MAX_TODO_CARDS = 3;

struct Card {
  NSPanelConfig_NSPanelScreensaverCardType type;
  int seconds;
};

// A number of seconds from a setting. Missing or invalid gives the default, anything else is limited to 3-300.
inline int parse_seconds(const std::string &text) {
  std::string trimmed = boost::algorithm::trim_copy(text);
  if (trimmed.empty()) {
    return DEFAULT_SECONDS;
  }
  char *end = nullptr;
  errno = 0;
  long value = std::strtol(trimmed.c_str(), &end, 10);
  if (errno != 0 || end == trimmed.c_str() || *end != '\0') {
    return DEFAULT_SECONDS;
  }
  return static_cast<int>(std::clamp(value, static_cast<long>(MIN_SECONDS), static_cast<long>(MAX_SECONDS)));
}

// "calendar:10,energy:15,now_playing:10,todo:10" -> cards, in order. Unknown card types are logged and skipped.
inline std::vector<Card> parse_cards(const std::string &setting) {
  std::vector<Card> cards;
  std::vector<std::string> items;
  boost::algorithm::split(items, setting, boost::algorithm::is_any_of(","));
  for (std::string &item : items) {
    boost::algorithm::trim(item);
    if (item.empty()) {
      continue;
    }
    std::string name = item;
    std::string seconds;
    size_t colon = item.find(':');
    if (colon != std::string::npos) {
      name = item.substr(0, colon);
      seconds = item.substr(colon + 1);
    }
    boost::algorithm::trim(name);
    boost::algorithm::to_lower(name);

    if (name.compare("calendar") == 0) {
      cards.push_back({NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_CALENDAR, parse_seconds(seconds)});
    } else if (name.compare("energy") == 0) {
      cards.push_back({NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_ENERGY, parse_seconds(seconds)});
    } else if (name.compare("now_playing") == 0) {
      cards.push_back({NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_NOW_PLAYING, parse_seconds(seconds)});
    } else if (name.compare("todo") == 0) {
      cards.push_back({NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_TODO, parse_seconds(seconds)});
    } else {
      SPDLOG_WARN("Unknown screensaver card type '{}' in setting '{}'. Will skip it.", name, setting);
    }
  }
  return cards;
}

// Fill the card fields of a panel config from the setting strings. media_player_topic is the state topic of the
// home room's first media player, or empty when it has none: the now-playing card is then dropped, so that the
// panel never reserves room for a card it can't fill. todo_topics are the state topics of the home room's to-do
// lists in room order; the to-do card follows the first MAX_TODO_CARDS of them and is dropped when there are none.
inline void apply_to_config(NSPanelConfig &config, const std::string &cards_setting, const std::string &base_card_seconds_setting, const std::string &media_player_topic,
                            const std::vector<std::string> &todo_topics) {
  config.clear_screensaver_cards();
  config.clear_screensaver_media_player_topic();
  config.clear_screensaver_todo_topics();
  for (const Card &card : parse_cards(cards_setting)) {
    if (card.type == NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_NOW_PLAYING) {
      if (media_player_topic.empty()) {
        SPDLOG_WARN("The screensaver now-playing card follows the home room's first media player, but the room has no media player. Will skip the card.");
        continue;
      }
      config.set_screensaver_media_player_topic(media_player_topic);
    }
    if (card.type == NSPanelConfig_NSPanelScreensaverCardType_SCREENSAVER_CARD_TODO) {
      // A global "todo" card meets rooms without lists on every config send, so this is not worth a warning.
      if (todo_topics.empty()) {
        SPDLOG_DEBUG("The screensaver to-do card follows the home room's to-do lists, but the room has none. Will skip the card.");
        continue;
      }
      config.clear_screensaver_todo_topics(); // A second "todo" entry would otherwise add the topics twice.
      for (size_t i = 0; i < todo_topics.size() && i < MAX_TODO_CARDS; i++) {
        config.add_screensaver_todo_topics(todo_topics[i]);
      }
    }
    NSPanelConfig_ScreensaverCard *added = config.add_screensaver_cards();
    added->set_type(card.type);
    added->set_seconds(card.seconds);
  }
  config.set_screensaver_base_card_seconds(parse_seconds(base_card_seconds_setting));
}

} // namespace screensaver_cards

#endif // !MQTT_MANAGER_SCREENSAVER_CARDS_HPP
