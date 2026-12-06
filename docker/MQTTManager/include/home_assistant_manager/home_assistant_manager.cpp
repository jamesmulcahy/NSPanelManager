#include "home_assistant_manager.hpp"
#include "light/home_assistant_light.hpp"
#include "mqtt_manager_config/mqtt_manager_config.hpp"
#include <boost/algorithm/string.hpp>
#include <boost/algorithm/string/predicate.hpp>
#include <boost/asio.hpp>
#include <boost/asio/buffer.hpp>
#include <boost/exception/diagnostic_information.hpp>
#include <boost/filesystem.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/process/async_pipe.hpp>
#include <boost/stacktrace.hpp>
#include <boost/stacktrace/frame.hpp>
#include <boost/stacktrace/stacktrace_fwd.hpp>
#include <algorithm>
#include <chrono>
#include <exception>
#include <ixwebsocket/IXNetSystem.h>
#include <ixwebsocket/IXSocketTLSOptions.h>
#include <ixwebsocket/IXUserAgent.h>
#include <ixwebsocket/IXWebSocket.h>
#include <ixwebsocket/IXWebSocketMessage.h>
#include <ixwebsocket/IXWebSocketMessageType.h>
#include <metrics/manager_metrics.hpp>
#include <metrics/latency_metrics.hpp>
#include <mutex>
#include <nlohmann/detail/json_pointer.hpp>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <spdlog/spdlog.h>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <websocket_server/websocket_server.hpp>

void HomeAssistantManager::connect() {
  SPDLOG_DEBUG("Initializing Home Assistant Manager component.");
  ix::initNetSystem();

  HomeAssistantManager::reload_config();

  bool init_success = false;
  while (!init_success) {
    try {
      std::lock_guard<std::mutex> lock_guard(HomeAssistantManager::_settings_mutex);
      if (HomeAssistantManager::_websocket == nullptr) {
        HomeAssistantManager::_websocket = new ix::WebSocket();
        HomeAssistantManager::_websocket->setPingInterval(30);
      }

      std::string home_assistant_websocket_url = HomeAssistantManager::_home_assistant_address;
      if (home_assistant_websocket_url.empty()) {
        SPDLOG_ERROR("No Home Assistant address configured. Will not continue to load Home Assistant component.");
        return;
      }

      WebsocketServer::register_warning(WebsocketServer::ActiveWarningLevel::ERROR, "Home Assistant not connected.");

      if (MqttManagerConfig::is_home_assistant_addon()) {
        home_assistant_websocket_url.append("/core/websocket");
      } else {
        home_assistant_websocket_url.append("/api/websocket");
      }
      boost::algorithm::replace_first(home_assistant_websocket_url, "https://", "wss://");
      boost::algorithm::replace_first(home_assistant_websocket_url, "http://", "ws://");
      if (boost::algorithm::starts_with(home_assistant_websocket_url, "wss://")) {
        SPDLOG_DEBUG("Setting TLS options");
        ix::SocketTLSOptions tls_options;
        tls_options.tls = true;
        tls_options.caFile = "NONE";
        HomeAssistantManager::_websocket->setTLSOptions(tls_options);
      }

      SPDLOG_INFO("Will connect to Home Assistant websocket at {}", home_assistant_websocket_url);
      HomeAssistantManager::_websocket->setUrl(home_assistant_websocket_url);
      HomeAssistantManager::_websocket->setOnMessageCallback(&HomeAssistantManager::_websocket_message_callback);
      HomeAssistantManager::_websocket->start();

      init_success = true; // We successfully reached end of section without exception, consider it a success and exit loop.
    } catch (std::exception &e) {
      SPDLOG_ERROR("Caught exception: {}", e.what());
      SPDLOG_ERROR("Stacktrace: {}", boost::stacktrace::to_string(boost::stacktrace::stacktrace()));
    }
  }
}

void HomeAssistantManager::reload_config() {
  bool reconnect = false;
  {
    std::lock_guard<std::mutex> lock_guard(HomeAssistantManager::_settings_mutex);
    std::string address = MqttManagerConfig::get_setting_with_default<std::string>(MQTT_MANAGER_SETTING::HOME_ASSISTANT_ADDRESS);
    std::string token = MqttManagerConfig::get_setting_with_default<std::string>(MQTT_MANAGER_SETTING::HOME_ASSISTANT_TOKEN);

    if (HomeAssistantManager::_home_assistant_address.compare(address) != 0 || HomeAssistantManager::_home_assistant_token.compare(token) != 0) {
      HomeAssistantManager::_home_assistant_address = address;
      HomeAssistantManager::_home_assistant_token = token;
      reconnect = true;
    }
  }

  if (reconnect) {
    SPDLOG_INFO("Will connect to Home Assistant with new settings. Server address: {}", HomeAssistantManager::_home_assistant_address);
    if (HomeAssistantManager::_websocket != nullptr) {
      HomeAssistantManager::_websocket->close();
      HomeAssistantManager::connect();
    }
  }
}

void HomeAssistantManager::_websocket_message_callback(const ix::WebSocketMessagePtr &msg) {
  if (msg->type == ix::WebSocketMessageType::Message) {
    ManagerMetrics::integration_message_received(ManagerMetrics::Integration::HOME_ASSISTANT);
    HomeAssistantManager::_process_websocket_message(msg->str);
  } else if (msg->type == ix::WebSocketMessageType::Open) {
    SPDLOG_INFO("Connected to Home Assistant websocket.");
    HomeAssistantManager::_connected = true;
    ManagerMetrics::integration_connection_changed(ManagerMetrics::Integration::HOME_ASSISTANT, true);
  } else if (msg->type == ix::WebSocketMessageType::Close) {
    WebsocketServer::register_warning(WebsocketServer::ActiveWarningLevel::ERROR, "Home Assistant not connected.");
    SPDLOG_WARN("Disconnected from Home Assistant websocket.");
    HomeAssistantManager::_handle_connection_lost();
    ManagerMetrics::integration_connection_changed(ManagerMetrics::Integration::HOME_ASSISTANT, false);
    LatencyMetrics::home_assistant_disconnected();
  } else if (msg->type == ix::WebSocketMessageType::Error) {
    WebsocketServer::register_warning(WebsocketServer::ActiveWarningLevel::ERROR, "Home Assistant not connected.");
    SPDLOG_ERROR("Failed to connect to Home Assistant websocket. Reason: {}", msg->errorInfo.reason);
    HomeAssistantManager::_handle_connection_lost();
    ManagerMetrics::integration_connection_changed(ManagerMetrics::Integration::HOME_ASSISTANT, false);
    LatencyMetrics::home_assistant_disconnected();
  }
}

void HomeAssistantManager::_process_websocket_message(const std::string &message) {
  try {
    nlohmann::json data = nlohmann::json::parse(message);
    std::string type = data["type"];

    if (type.compare("auth_required") == 0) {
      WebsocketServer::register_warning(WebsocketServer::ActiveWarningLevel::ERROR, "Home Assistant not connected.");
      HomeAssistantManager::_send_auth();
    } else if (type.compare("auth_ok") == 0) {
      WebsocketServer::remove_warning("Home Assistant not connected.");
      WebsocketServer::remove_warning("Home Assistant authentication invalid.");
      SPDLOG_INFO("Successfully authenticated to Home Assistant websocket API.");
      HomeAssistantManager::_authenticated = true;
      ManagerMetrics::integration_authenticated(ManagerMetrics::Integration::HOME_ASSISTANT, true);

      // Subscribe to all state changes.
      nlohmann::json subscribe_command;
      subscribe_command["type"] = "subscribe_events";
      subscribe_command["event_type"] = "state_changed";
      HomeAssistantManager::send_json(subscribe_command);

      HomeAssistantManager::_request_all_states();
      HomeAssistantManager::_resubscribe_all();

      try {
        HomeAssistantManager::_authenticated_observers();
      } catch (const std::exception &e) {
        SPDLOG_ERROR("Caught exception in Home Assistant authenticated observer: {}", e.what());
      }
    } else if (type.compare("auth_invalid") == 0) {
      WebsocketServer::register_warning(WebsocketServer::ActiveWarningLevel::ERROR, "Home Assistant authentication invalid.");
      ManagerMetrics::integration_auth_failure(ManagerMetrics::Integration::HOME_ASSISTANT);
      SPDLOG_ERROR("Invalid authentication token when trying to connect to Home Assistant. Will try again in 5 seconds.");
      std::this_thread::sleep_for(std::chrono::milliseconds(5000));
    } else if (type.compare("result") == 0) {
      bool success = data["success"];
      if (data.contains("id") && data["id"].is_number_integer()) {
        LatencyMetrics::home_assistant_result_received(data["id"].get<long>(), success);
      }
      if (!success) {
        SPDLOG_ERROR("[HA WS] Command failed. Data: {}", message);
      }

      if (data.contains("id") && data["id"].is_number_integer()) {
        // Requests made with send_command_with_response(). The ids of all other requests are not in the map.
        HomeAssistantManager::_complete_pending_call(data["id"].get<long>(), success, success ? data.value("result", nlohmann::json()) : data.value("error", nlohmann::json()));
        if (!success) {
          HomeAssistantManager::_process_subscription_message(data["id"].get<long>(), data);
        }
      }

      if ((long)data["id"] == HomeAssistantManager::_all_statues_request_message_id) {
        for (nlohmann::json entity_data : data["result"]) {
          // Modify data to look like a state event for entities to handle.
          // spdlog::debug("Building from JSON: {}", entity_data.dump());
          nlohmann::json modified_data;
          modified_data["event"]["data"]["new_state"] = entity_data;
          modified_data["event"]["data"]["entity_id"] = entity_data["entity_id"];
          modified_data["event"]["event_type"] = "state_changed";
          // spdlog::debug("Building JSON: {}", modified_data.dump());
          HomeAssistantManager::_process_home_assistant_event(modified_data);
        }
      }
    } else if (type.compare("event") == 0) {
      if (data.contains("id") && data["id"].is_number_integer() && HomeAssistantManager::_process_subscription_message(data["id"].get<long>(), data)) {
        return;
      }
      // Counted here, not in _process_home_assistant_event, which also replays the get_states snapshot.
      if (data.contains("event") && data["event"].is_object() && data["event"].value("event_type", "").compare("state_changed") == 0 &&
          data["event"].contains("data") && data["event"]["data"].is_object() && data["event"]["data"].contains("entity_id") && data["event"]["data"]["entity_id"].is_string()) {
        LatencyMetrics::home_assistant_state_changed(data["event"]["data"]["entity_id"].get<std::string>());
      }
      HomeAssistantManager::_process_home_assistant_event(data);
    } else {
      SPDLOG_WARN("Got unhandled message: {}", message);
    }
  } catch (std::exception ex) {
    SPDLOG_ERROR("Stacktrace: {}", boost::diagnostic_information(ex, true));
  } catch (...) {
    SPDLOG_ERROR("Caught exception while processing WebSocket message: {}", message);
  }
}

void HomeAssistantManager::_send_auth() {
  std::lock_guard<std::mutex> lock_guard(HomeAssistantManager::_settings_mutex);
  nlohmann::json auth_data;
  auth_data["type"] = "auth";
  auth_data["access_token"] = HomeAssistantManager::_home_assistant_token;
  std::string buffer = auth_data.dump();

  HomeAssistantManager::_send_string(buffer);
}

void HomeAssistantManager::send_json(nlohmann::json &data) {
  HomeAssistantManager::_send_json_with_id(data, HomeAssistantManager::_next_message_id++);
}

void HomeAssistantManager::_send_json_with_id(nlohmann::json &data, long id) {
  data["id"] = id;
  if (data.contains("type") && data["type"].is_string()) {
    LatencyMetrics::home_assistant_request_sent(id, data["type"].get<std::string>(), data.contains("domain") && data["domain"].is_string() ? data["domain"].get<std::string>() : "");
    if (data["type"].get<std::string>().compare("call_service") == 0) {
      LatencyMetrics::integration_call_issued();
    }
  }
#if defined(TEST_MODE) && TEST_MODE == 1
  std::function<void(const nlohmann::json &)> hook;
  {
    std::lock_guard<std::mutex> lock_guard(HomeAssistantManager::_test_sent_messages_mutex);
    HomeAssistantManager::_test_sent_messages.push_back(data);
    hook = HomeAssistantManager::_test_send_hook;
  }
  if (hook) {
    hook(data);
  }
#endif
  std::string buffer = data.dump();
  HomeAssistantManager::_send_string(buffer);
}

long HomeAssistantManager::call_service_with_response(const std::string &domain, const std::string &service, nlohmann::json target, nlohmann::json service_data, ResultCallback callback) {
  nlohmann::json message;
  message["type"] = "call_service";
  message["domain"] = domain;
  message["service"] = service;
  message["target"] = std::move(target);
  message["service_data"] = std::move(service_data);
  message["return_response"] = true;
  return HomeAssistantManager::send_command_with_response(std::move(message), std::move(callback));
}

long HomeAssistantManager::send_command_with_response(nlohmann::json message, ResultCallback callback) {
  if (!HomeAssistantManager::_authenticated) {
    // Nothing would ever answer.
    callback(false, nlohmann::json());
    return 0;
  }
  HomeAssistantManager::_expire_pending_calls();

  // Registered before sending so that a fast reply cannot arrive first.
  long id = HomeAssistantManager::_next_message_id++;
  {
    std::lock_guard<std::mutex> lock_guard(HomeAssistantManager::_pending_calls_mutex);
    HomeAssistantManager::_pending_calls[id] = PendingCall{std::move(callback), std::chrono::steady_clock::now() + HomeAssistantManager::_pending_call_timeout};
  }
  HomeAssistantManager::_send_json_with_id(message, id);
  return id;
}

void HomeAssistantManager::_complete_pending_call(long id, bool success, const nlohmann::json &result) {
  ResultCallback callback;
  {
    std::lock_guard<std::mutex> lock_guard(HomeAssistantManager::_pending_calls_mutex);
    auto it = HomeAssistantManager::_pending_calls.find(id);
    if (it == HomeAssistantManager::_pending_calls.end()) {
      return;
    }
    callback = std::move(it->second.callback);
    HomeAssistantManager::_pending_calls.erase(it);
  }
  try {
    callback(success, result);
  } catch (const std::exception &e) {
    SPDLOG_ERROR("[HA WS] Caught exception in result callback: {}", e.what());
  }
}

void HomeAssistantManager::_fail_pending_calls(bool all, std::chrono::steady_clock::time_point now) {
  std::vector<ResultCallback> failed;
  {
    std::lock_guard<std::mutex> lock_guard(HomeAssistantManager::_pending_calls_mutex);
    for (auto it = HomeAssistantManager::_pending_calls.begin(); it != HomeAssistantManager::_pending_calls.end();) {
      if (all || it->second.deadline <= now) {
        failed.push_back(std::move(it->second.callback));
        it = HomeAssistantManager::_pending_calls.erase(it);
      } else {
        ++it;
      }
    }
  }
  for (auto &callback : failed) {
    try {
      callback(false, nlohmann::json());
    } catch (const std::exception &e) {
      SPDLOG_ERROR("[HA WS] Caught exception in result callback: {}", e.what());
    }
  }
}

void HomeAssistantManager::_handle_connection_lost() {
  HomeAssistantManager::_authenticated = false;
  HomeAssistantManager::_connected = false;
  HomeAssistantManager::_fail_pending_calls(true, std::chrono::steady_clock::now());
  {
    // Home Assistant forgets subscriptions with the connection; they are sent again once authenticated.
    std::lock_guard<std::mutex> lock_guard(HomeAssistantManager::_subscriptions_mutex);
    HomeAssistantManager::_subscription_handles.clear();
    for (auto &[handle, subscription] : HomeAssistantManager::_subscriptions) {
      subscription.id = 0;
      // The reconnect sends them again, from the first delay if they are refused again.
      subscription.failures = 0;
      subscription.retry_at.reset();
    }
  }
}

long HomeAssistantManager::subscribe(nlohmann::json command, SubscriptionCallback callback) {
  long handle = HomeAssistantManager::_next_subscription_handle++;
  {
    std::lock_guard<std::mutex> lock_guard(HomeAssistantManager::_subscriptions_mutex);
    HomeAssistantManager::_subscriptions[handle] = Subscription{command.dump(), std::move(callback), 0};
  }
  if (HomeAssistantManager::_authenticated) {
    HomeAssistantManager::_send_subscription(handle);
  }
  return handle;
}

void HomeAssistantManager::unsubscribe(long handle) {
  long id = 0;
  {
    std::lock_guard<std::mutex> lock_guard(HomeAssistantManager::_subscriptions_mutex);
    auto it = HomeAssistantManager::_subscriptions.find(handle);
    if (it == HomeAssistantManager::_subscriptions.end()) {
      return;
    }
    id = it->second.id;
    if (id != 0) {
      HomeAssistantManager::_subscription_handles.erase(id);
    }
    HomeAssistantManager::_subscriptions.erase(it);
  }
  if (id != 0 && HomeAssistantManager::_authenticated) {
    nlohmann::json message = {{"type", "unsubscribe_events"}, {"subscription", id}};
    HomeAssistantManager::send_json(message);
  }
}

void HomeAssistantManager::_send_subscription(long handle) {
  nlohmann::json message;
  long id = 0;
  {
    // Decided under the lock, so that subscribe() and a reconnect running at the same time send it once.
    std::lock_guard<std::mutex> lock_guard(HomeAssistantManager::_subscriptions_mutex);
    auto it = HomeAssistantManager::_subscriptions.find(handle);
    if (it == HomeAssistantManager::_subscriptions.end() || it->second.id != 0) {
      return;
    }
    id = HomeAssistantManager::_next_message_id++;
    it->second.id = id;
    it->second.retry_at.reset(); // Whatever sends it, a pending retry is not needed any more.
    HomeAssistantManager::_subscription_handles[id] = handle;
    message = nlohmann::json::parse(it->second.command);
  }
  HomeAssistantManager::_send_json_with_id(message, id);
}

HomeAssistantManager::SubscriptionRetryWorker::~SubscriptionRetryWorker() {
  {
    std::lock_guard<std::mutex> lock_guard(HomeAssistantManager::_subscriptions_mutex);
    HomeAssistantManager::_subscription_retry_stop = true;
  }
  HomeAssistantManager::_subscription_retry_cv.notify_all();
  if (this->thread.joinable()) {
    this->thread.join();
  }
}

void HomeAssistantManager::_subscription_retry_loop() {
  std::unique_lock<std::mutex> lock(HomeAssistantManager::_subscriptions_mutex);
  while (!HomeAssistantManager::_subscription_retry_stop) {
    auto now = std::chrono::steady_clock::now();
    std::optional<std::chrono::steady_clock::time_point> next;
    std::vector<long> due;
    for (auto &[handle, subscription] : HomeAssistantManager::_subscriptions) {
      if (!subscription.retry_at.has_value()) {
        continue;
      }
      if (*subscription.retry_at <= now) {
        subscription.retry_at.reset();
        due.push_back(handle);
      } else if (!next.has_value() || *subscription.retry_at < *next) {
        next = subscription.retry_at;
      }
    }
    if (!due.empty()) {
      lock.unlock();
      if (HomeAssistantManager::_authenticated) {
        for (long handle : due) {
          SPDLOG_DEBUG("[HA WS] Sending refused subscription {} again.", handle);
          HomeAssistantManager::_send_subscription(handle);
        }
      }
      lock.lock();
      continue;
    }
    if (next.has_value()) {
      HomeAssistantManager::_subscription_retry_cv.wait_until(lock, *next);
    } else {
      HomeAssistantManager::_subscription_retry_cv.wait(lock);
    }
  }
}

void HomeAssistantManager::_resubscribe_all() {
  std::vector<long> handles;
  {
    std::lock_guard<std::mutex> lock_guard(HomeAssistantManager::_subscriptions_mutex);
    for (const auto &[handle, subscription] : HomeAssistantManager::_subscriptions) {
      handles.push_back(handle);
    }
  }
  for (long handle : handles) {
    HomeAssistantManager::_send_subscription(handle);
  }
}

bool HomeAssistantManager::_process_subscription_message(long id, const nlohmann::json &data) {
  SubscriptionCallback callback;
  std::string command;
  bool success = data.value("type", "").compare("event") == 0;
  bool recovered = false;
  int failures = 0;
  std::chrono::milliseconds retry_delay{0};
  {
    std::lock_guard<std::mutex> lock_guard(HomeAssistantManager::_subscriptions_mutex);
    auto handle = HomeAssistantManager::_subscription_handles.find(id);
    if (handle == HomeAssistantManager::_subscription_handles.end()) {
      return false;
    }
    auto subscription = HomeAssistantManager::_subscriptions.find(handle->second);
    if (subscription == HomeAssistantManager::_subscriptions.end()) {
      return false;
    }
    callback = subscription->second.callback;
    command = subscription->second.command;
    if (success) {
      recovered = subscription->second.failures > 0;
      subscription->second.failures = 0;
    } else {
      // Refused: not active. It is sent again after a delay, or on the next connection, whichever comes first.
      subscription->second.id = 0;
      HomeAssistantManager::_subscription_handles.erase(handle);
      failures = ++subscription->second.failures;
      const auto &delays = HomeAssistantManager::_subscription_retry_delays;
      retry_delay = delays.empty() ? std::chrono::milliseconds(60000) : delays[std::min<size_t>(failures - 1, delays.size() - 1)];
      subscription->second.retry_at = std::chrono::steady_clock::now() + retry_delay;
      if (!HomeAssistantManager::_subscription_retry_worker.thread.joinable()) {
        HomeAssistantManager::_subscription_retry_worker.thread = std::thread(HomeAssistantManager::_subscription_retry_loop);
      }
    }
  }
  if (!success) {
    HomeAssistantManager::_subscription_retry_cv.notify_all();
    if (failures == 1) {
      SPDLOG_WARN("[HA WS] Home Assistant refused subscription {}: {}. Trying again in {} ms, and then until it is accepted.", command, data.value("error", nlohmann::json()).dump(), retry_delay.count());
    } else {
      SPDLOG_DEBUG("[HA WS] Home Assistant refused subscription {} again ({} times): {}. Trying again in {} ms.", command, failures, data.value("error", nlohmann::json()).dump(), retry_delay.count());
    }
  } else if (recovered) {
    SPDLOG_INFO("[HA WS] Home Assistant accepted subscription {} after it had been refused.", command);
  }
  try {
    callback(success, success ? data.value("event", nlohmann::json()) : data.value("error", nlohmann::json()));
  } catch (const std::exception &e) {
    SPDLOG_ERROR("[HA WS] Caught exception in subscription callback: {}", e.what());
  }
  return true;
}

void HomeAssistantManager::_send_string(std::string &data) {
  if (HomeAssistantManager::_websocket != nullptr && HomeAssistantManager::_connected) {
    std::lock_guard<std::mutex> mtex_lock(HomeAssistantManager::_mutex_websocket_write_access);
    SPDLOG_TRACE("[HA WS] Sending data: {}", data);
    try {
      HomeAssistantManager::_websocket->send(data);
      ManagerMetrics::integration_message_sent(ManagerMetrics::Integration::HOME_ASSISTANT);
    } catch (std::exception &e) {
      SPDLOG_ERROR("[HA WS] Send failed. Caught error: {}", e.what());
    }
  }
}

void HomeAssistantManager::_request_all_states() {
  // Request all current states in HA
  HomeAssistantManager::_all_statues_request_message_id = HomeAssistantManager::_next_message_id.load();
  nlohmann::json all_states_request_command;
  all_states_request_command["type"] = "get_states";
  HomeAssistantManager::send_json(all_states_request_command);
}

void HomeAssistantManager::_process_home_assistant_event(nlohmann::json &event_data) {
  if (event_data.contains("event") && !event_data["event"].is_null()) {
    if (event_data["event"].contains("event_type") && !event_data["event"]["event_type"].is_null()) {
      if (std::string(event_data["event"]["event_type"]).compare("state_changed") == 0) {
        std::string home_assistant_entity_name = event_data["event"]["data"]["entity_id"];
        if (HomeAssistantManager::_home_assistant_observers.find(home_assistant_entity_name) != HomeAssistantManager::_home_assistant_observers.end()) {
          try {
            SPDLOG_TRACE("HA Event: {}", event_data.dump());
            HomeAssistantManager::_home_assistant_observers.at(home_assistant_entity_name)(event_data);
          } catch (const std::exception &e) {
            SPDLOG_ERROR("Caught exception during processing of home assistant event. Diagnostic information: {}", boost::diagnostic_information(e, true));
            SPDLOG_ERROR("Stacktrace: {}", boost::stacktrace::to_string(boost::stacktrace::stacktrace()));
          }
        }
      }
    }
  }
}
