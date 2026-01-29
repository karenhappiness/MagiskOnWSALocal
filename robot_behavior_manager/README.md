# Robot Behavior Manager

`robot_behavior_manager` 提供一个 ROS 2 节点，通过 WebSocket 接收行为控制指令，并将其转换为 ROS 2 话题或服务调用。

## 行为类型

| 行为类型 | 数值 | 说明 |
| --- | --- | --- |
| 眼睛 | 0 | 控制模式，仅发布话题 |
| 脸部 | 1 | 控制模式，仅发布话题 |
| 脖子 | 2 | 控制模式，仅发布话题 |
| 手臂 | 3 | 控制/示教/演示/自动模式，仅调用服务 |

## WebSocket 通讯协议（JSON）

### 行为控制消息

```json
{
  "kind": "behavior",
  "behavior_type": 0,
  "mode": 0,
  "version": 1,
  "request_id": "abc-123",
  "motors": [
    {"channel": 1, "value": 0.5},
    {"channel": 2, "value": -0.3}
  ]
}
```

- `kind`: 固定为 `behavior`。
- `behavior_type`: 行为类型（0-3）。
- `mode`: 控制模式。非手臂仅允许 `0`。
- `version`: 当前行为类型版本号（预留字段，节点不做逻辑判断）。
- `request_id`: 可选的请求标识，节点会在 ACK 中回传。
- `motors`: 电机通道与目标值（非手臂行为必须提供）。

### 心跳消息

```json
{
  "kind": "heartbeat",
  "timestamp": 1720000000,
  "request_id": "hb-001"
}
```

- 客户端每隔 `heartbeat_timeout_s` / 2 发送一次心跳。
- 节点在 `heartbeat_timeout_s` 内未收到任何消息（含心跳）即断开连接。

### ACK 响应

```json
{
  "kind": "ack",
  "accepted": true,
  "message": "published",
  "request_id": "abc-123"
}
```

- `accepted`: 是否成功处理。
- `message`: 处理结果说明（如 `published`, `arm_mode_forwarded`, `invalid_mode`）。
- `request_id`: 如果请求中带有 `request_id`，则回传以方便客户端关联。

## ROS 2 接口

### 话题（非手臂）

- `behavior/eyes` (`robot_behavior_manager/msg/BehaviorControl`)
- `behavior/face` (`robot_behavior_manager/msg/BehaviorControl`)
- `behavior/neck` (`robot_behavior_manager/msg/BehaviorControl`)

### 服务（手臂）

- `/arm_manager/set_mode` (`robot_behavior_manager/srv/ArmMode`)

## 状态机与模式管理

- 非手臂行为：仅在控制模式下发布话题，其他模式请求直接拒绝并返回 ACK。
- 手臂行为：仅透传模式切换到 `/arm_manager/set_mode` 服务；如果收到与当前模式一致的请求，则直接 ACK 成功但不重复调用服务。
- 任意消息到达都会刷新心跳，超时连接会被关闭。

## 参数

| 参数 | 默认值 | 说明 |
| --- | --- | --- |
| `websocket_port` | `9002` | WebSocket 监听端口 |
| `heartbeat_timeout_s` | `5.0` | 心跳超时时间（秒） |
| `behavior_topic_prefix` | `behavior` | 行为话题前缀 |
| `arm_mode_service` | `/arm_manager/set_mode` | 手臂模式服务名称 |

## 构建

```bash
colcon build --packages-select robot_behavior_manager
```

## 运行

```bash
ros2 run robot_behavior_manager robot_behavior_manager_node
```
