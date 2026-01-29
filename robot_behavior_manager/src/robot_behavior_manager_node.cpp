#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>
#include <rclcpp/rclcpp.hpp>
#include <websocketpp/config/asio_no_tls.hpp>
#include <websocketpp/server.hpp>

#include "robot_behavior_manager/msg/behavior_control.hpp"
#include "robot_behavior_manager/srv/arm_mode.hpp"

using json = nlohmann::json;
using namespace std::chrono_literals;

namespace robot_behavior_manager
{
namespace
{
constexpr uint8_t kBehaviorEyes = 0U;
constexpr uint8_t kBehaviorFace = 1U;
constexpr uint8_t kBehaviorNeck = 2U;
constexpr uint8_t kBehaviorArm = 3U;

constexpr uint8_t kModeControl = 0U;
constexpr uint8_t kModeTeach = 1U;
constexpr uint8_t kModeDemo = 2U;
constexpr uint8_t kModeAuto = 3U;

std::string BehaviorName(uint8_t behavior_type)
{
  switch (behavior_type) {
    case kBehaviorEyes:
      return "eyes";
    case kBehaviorFace:
      return "face";
    case kBehaviorNeck:
      return "neck";
    case kBehaviorArm:
      return "arm";
    default:
      return "unknown";
  }
}

bool IsNonArmBehavior(uint8_t behavior_type)
{
  return behavior_type == kBehaviorEyes || behavior_type == kBehaviorFace ||
         behavior_type == kBehaviorNeck;
}

bool IsValidArmMode(uint8_t mode)
{
  return mode == kModeControl || mode == kModeTeach || mode == kModeDemo ||
         mode == kModeAuto;
}
}  // namespace

class RobotBehaviorManagerNode : public rclcpp::Node
{
public:
  using BehaviorControl = robot_behavior_manager::msg::BehaviorControl;
  using ArmMode = robot_behavior_manager::srv::ArmMode;
  using WebSocketServer = websocketpp::server<websocketpp::config::asio>;
  using ConnectionHandle = websocketpp::connection_hdl;

  RobotBehaviorManagerNode()
  : Node("robot_behavior_manager")
  {
    websocket_port_ = declare_parameter<int>("websocket_port", 9002);
    heartbeat_timeout_s_ = declare_parameter<double>("heartbeat_timeout_s", 5.0);
    behavior_topic_prefix_ = declare_parameter<std::string>("behavior_topic_prefix", "behavior");
    arm_mode_service_ = declare_parameter<std::string>("arm_mode_service", "/arm_manager/set_mode");

    behavior_publishers_[kBehaviorEyes] = create_publisher<BehaviorControl>(
      behavior_topic_prefix_ + "/eyes", rclcpp::SystemDefaultsQoS());
    behavior_publishers_[kBehaviorFace] = create_publisher<BehaviorControl>(
      behavior_topic_prefix_ + "/face", rclcpp::SystemDefaultsQoS());
    behavior_publishers_[kBehaviorNeck] = create_publisher<BehaviorControl>(
      behavior_topic_prefix_ + "/neck", rclcpp::SystemDefaultsQoS());

    arm_mode_client_ = create_client<ArmMode>(arm_mode_service_);

    SetupWebSocketServer();

    heartbeat_timer_ = create_wall_timer(1s, [this]() { CheckHeartbeatTimeouts(); });

    RCLCPP_INFO(get_logger(), "robot_behavior_manager started on port %d", websocket_port_);
  }

  ~RobotBehaviorManagerNode() override
  {
    try {
      server_.stop_listening();
      server_.stop();
    } catch (const std::exception & ex) {
      RCLCPP_WARN(get_logger(), "Error stopping websocket server: %s", ex.what());
    }
    if (server_thread_.joinable()) {
      server_thread_.join();
    }
  }

private:
  struct ConnectionState
  {
    std::chrono::steady_clock::time_point last_heartbeat{std::chrono::steady_clock::now()};
    std::optional<uint8_t> last_behavior_type{};
    std::optional<uint8_t> last_arm_mode{};
  };

  void SetupWebSocketServer()
  {
    server_.init_asio();
    server_.set_reuse_addr(true);

    server_.set_open_handler([this](ConnectionHandle hdl) { HandleOpen(hdl); });
    server_.set_close_handler([this](ConnectionHandle hdl) { HandleClose(hdl); });
    server_.set_message_handler([this](ConnectionHandle hdl, WebSocketServer::message_ptr msg) {
      HandleMessage(hdl, msg);
    });

    server_.listen(websocket_port_);
    server_.start_accept();

    server_thread_ = std::thread([this]() { server_.run(); });
  }

  void HandleOpen(ConnectionHandle hdl)
  {
    std::lock_guard<std::mutex> lock(connection_mutex_);
    connections_[hdl] = ConnectionState{};
    RCLCPP_INFO(get_logger(), "WebSocket client connected (%zu total)", connections_.size());
  }

  void HandleClose(ConnectionHandle hdl)
  {
    std::lock_guard<std::mutex> lock(connection_mutex_);
    connections_.erase(hdl);
    RCLCPP_INFO(get_logger(), "WebSocket client disconnected (%zu total)", connections_.size());
  }

  void HandleMessage(ConnectionHandle hdl, const WebSocketServer::message_ptr & msg)
  {
    UpdateHeartbeat(hdl);

    json payload;
    try {
      payload = json::parse(msg->get_payload());
    } catch (const json::parse_error & ex) {
      RCLCPP_WARN(get_logger(), "Invalid JSON payload: %s", ex.what());
      SendResponse(hdl, std::nullopt, false, "invalid_json");
      return;
    }

    const std::string kind = payload.value("kind", "behavior");
    const auto request_id = ExtractRequestId(payload);
    if (kind == "heartbeat") {
      SendResponse(hdl, request_id, true, "heartbeat_ack");
      return;
    }

    if (kind != "behavior") {
      RCLCPP_WARN(get_logger(), "Unknown message kind: %s", kind.c_str());
      SendResponse(hdl, request_id, false, "unknown_kind");
      return;
    }

    const auto behavior_type = static_cast<uint8_t>(payload.value("behavior_type", 255));
    const auto mode = static_cast<uint8_t>(payload.value("mode", 255));
    const uint32_t version = payload.value("version", 0U);
    if (behavior_type == kBehaviorArm) {
      const bool ok = HandleArmMode(mode, version);
      SendResponse(hdl, request_id, ok, ok ? "arm_mode_forwarded" : "arm_mode_rejected");
      return;
    }

    if (!IsNonArmBehavior(behavior_type)) {
      RCLCPP_WARN(get_logger(), "Unsupported behavior type: %u", behavior_type);
      SendResponse(hdl, request_id, false, "unsupported_behavior");
      return;
    }

    if (mode != kModeControl) {
      RCLCPP_WARN(get_logger(), "Behavior %s only supports control mode", BehaviorName(behavior_type).c_str());
      SendResponse(hdl, request_id, false, "invalid_mode");
      return;
    }

    auto motors = payload.find("motors");
    if (motors == payload.end() || !motors->is_array()) {
      RCLCPP_WARN(get_logger(), "Missing motors array for behavior %s", BehaviorName(behavior_type).c_str());
      SendResponse(hdl, request_id, false, "missing_motors");
      return;
    }

    BehaviorControl message;
    message.behavior_type = behavior_type;
    message.control_mode = mode;
    message.version = version;

    for (const auto & motor : *motors) {
      if (!motor.contains("channel") || !motor.contains("value")) {
        continue;
      }
      message.channels.push_back(static_cast<uint8_t>(motor.value("channel", 0)));
      message.values.push_back(motor.value("value", 0.0));
    }

    auto publisher_it = behavior_publishers_.find(behavior_type);
    if (publisher_it != behavior_publishers_.end()) {
      publisher_it->second->publish(message);
      UpdateLastBehavior(hdl, behavior_type);
      RCLCPP_DEBUG(get_logger(), "Published %zu motor values for %s", message.values.size(),
                   BehaviorName(behavior_type).c_str());
      SendResponse(hdl, request_id, true, "published");
    } else {
      SendResponse(hdl, request_id, false, "publisher_missing");
    }
  }

  bool HandleArmMode(uint8_t mode, uint32_t version)
  {
    if (!IsValidArmMode(mode)) {
      RCLCPP_WARN(get_logger(), "Invalid arm mode: %u", mode);
      return false;
    }

    if (!arm_mode_client_->wait_for_service(500ms)) {
      RCLCPP_WARN(get_logger(), "Arm mode service not available: %s", arm_mode_service_.c_str());
      return false;
    }

    if (IsArmModeRepeated(mode)) {
      RCLCPP_DEBUG(get_logger(), "Arm mode %u already active", mode);
      return true;
    }

    auto request = std::make_shared<ArmMode::Request>();
    request->mode = mode;
    request->version = version;

    auto future = arm_mode_client_->async_send_request(request,
      [this, mode](rclcpp::Client<ArmMode>::SharedFuture result) {
        const auto & response = result.get();
        if (!response->accepted) {
          RCLCPP_WARN(get_logger(), "Arm mode %u rejected: %s", mode, response->message.c_str());
        }
      });
    (void)future;
    UpdateLastArmMode(mode);
    return true;
  }

  void UpdateHeartbeat(ConnectionHandle hdl)
  {
    std::lock_guard<std::mutex> lock(connection_mutex_);
    auto it = connections_.find(hdl);
    if (it != connections_.end()) {
      it->second.last_heartbeat = std::chrono::steady_clock::now();
    }
  }

  std::optional<std::string> ExtractRequestId(const json & payload)
  {
    if (payload.contains("request_id") && payload["request_id"].is_string()) {
      return payload["request_id"].get<std::string>();
    }
    return std::nullopt;
  }

  void UpdateLastBehavior(ConnectionHandle hdl, uint8_t behavior_type)
  {
    std::lock_guard<std::mutex> lock(connection_mutex_);
    auto it = connections_.find(hdl);
    if (it != connections_.end()) {
      it->second.last_behavior_type = behavior_type;
    }
  }

  bool IsArmModeRepeated(uint8_t mode)
  {
    std::lock_guard<std::mutex> lock(connection_mutex_);
    for (const auto & [hdl, state] : connections_) {
      (void)hdl;
      if (state.last_arm_mode.has_value() && state.last_arm_mode.value() == mode) {
        return true;
      }
    }
    return false;
  }

  void UpdateLastArmMode(uint8_t mode)
  {
    std::lock_guard<std::mutex> lock(connection_mutex_);
    for (auto & [hdl, state] : connections_) {
      (void)hdl;
      state.last_arm_mode = mode;
    }
  }

  void SendResponse(const ConnectionHandle & hdl, const std::optional<std::string> & request_id,
                    bool accepted, const std::string & message)
  {
    json response = {
      {"kind", "ack"},
      {"accepted", accepted},
      {"message", message},
    };
    if (request_id.has_value()) {
      response["request_id"] = request_id.value();
    }
    try {
      server_.send(hdl, response.dump(), websocketpp::frame::opcode::text);
    } catch (const std::exception & ex) {
      RCLCPP_WARN(get_logger(), "Failed to send response: %s", ex.what());
    }
  }

  void CheckHeartbeatTimeouts()
  {
    const auto now = std::chrono::steady_clock::now();
    const auto timeout = std::chrono::duration<double>(heartbeat_timeout_s_);

    std::vector<ConnectionHandle> timed_out;
    {
      std::lock_guard<std::mutex> lock(connection_mutex_);
      for (const auto & [hdl, state] : connections_) {
        if (now - state.last_heartbeat > timeout) {
          timed_out.push_back(hdl);
        }
      }
    }

    for (const auto & hdl : timed_out) {
      try {
        server_.close(hdl, websocketpp::close::status::normal, "heartbeat timeout");
      } catch (const std::exception & ex) {
        RCLCPP_WARN(get_logger(), "Failed to close timed out connection: %s", ex.what());
      }
    }
  }

  int websocket_port_{};
  double heartbeat_timeout_s_{};
  std::string behavior_topic_prefix_;
  std::string arm_mode_service_;

  WebSocketServer server_;
  std::thread server_thread_;
  std::mutex connection_mutex_;
  std::unordered_map<ConnectionHandle, ConnectionState, std::owner_less<ConnectionHandle>> connections_;

  std::unordered_map<uint8_t, rclcpp::Publisher<BehaviorControl>::SharedPtr> behavior_publishers_;
  rclcpp::Client<ArmMode>::SharedPtr arm_mode_client_;
  rclcpp::TimerBase::SharedPtr heartbeat_timer_;
};
}  // namespace robot_behavior_manager

int main(int argc, char ** argv)
{
  rclcpp::init(argc, argv);
  auto node = std::make_shared<robot_behavior_manager::RobotBehaviorManagerNode>();
  rclcpp::spin(node);
  rclcpp::shutdown();
  return 0;
}
