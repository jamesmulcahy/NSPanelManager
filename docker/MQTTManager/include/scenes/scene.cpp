#include <scenes/scene.hpp>
#include <spdlog/spdlog.h>
#include <string>

bool Scene::can_toggle() {
  return true;
}

void Scene::toggle() {
  // Satisfies MqttManagerEntity's pure virtual. In practice all scene activations go through
  // activate(triggering_room_id) directly, so this path should never be reached.
  this->activate(std::unexpected(EntityManager::EntityError::NOT_FOUND));
}

bool Scene::is_global() {
  return this->_is_global;
}

std::string Scene::get_mqtt_state_topic() {
  return "";
}
