cmake_minimum_required(VERSION 3.8)
project(robot_behavior_manager)

if(CMAKE_COMPILER_IS_GNUCXX OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(ament_cmake REQUIRED)
find_package(rclcpp REQUIRED)
find_package(std_msgs REQUIRED)
find_package(rosidl_default_generators REQUIRED)
find_package(nlohmann_json REQUIRED)
find_package(websocketpp REQUIRED)

rosidl_generate_interfaces(${PROJECT_NAME}
  "msg/BehaviorControl.msg"
  "srv/ArmMode.srv"
  DEPENDENCIES std_msgs
)

add_executable(robot_behavior_manager_node
  src/robot_behavior_manager_node.cpp
)

ament_target_dependencies(robot_behavior_manager_node
  rclcpp
  std_msgs
  nlohmann_json
  websocketpp
)

rosidl_get_typesupport_target(cpp_typesupport_target ${PROJECT_NAME} "rosidl_typesupport_cpp")

target_link_libraries(robot_behavior_manager_node
  ${cpp_typesupport_target}
)

target_include_directories(robot_behavior_manager_node PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>
)

target_compile_features(robot_behavior_manager_node PUBLIC cxx_std_17)

install(TARGETS robot_behavior_manager_node
  DESTINATION lib/${PROJECT_NAME}
)

install(DIRECTORY include/
  DESTINATION include
)

install(DIRECTORY msg srv
  DESTINATION share/${PROJECT_NAME}
)

ament_export_dependencies(rosidl_default_runtime)

ament_package()
