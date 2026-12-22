cmake_minimum_required(VERSION 3.15)
project(rknn_rtsp_detector C CXX)

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Radxa Zero 3E = RK3566; в rknn_model_zoo это цель rk356x
set(TARGET_SOC "rk356x")
set(RKNN_ZOO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../rknn_model_zoo" CACHE PATH "Путь к rknn_model_zoo")
set(ZOO_YOLOV8 "${RKNN_ZOO_DIR}/examples/yolov8")

if (NOT EXISTS "${ZOO_YOLOV8}/cpp/postprocess.cc")
    message(FATAL_ERROR "rknn_model_zoo не найден в ${RKNN_ZOO_DIR} (задайте -DRKNN_ZOO_DIR=...)")
endif()

# библиотеки и утилиты из zoo: librknnrt, RGA, jpeg, imageutils, fileutils
add_subdirectory(${RKNN_ZOO_DIR}/3rdparty 3rdparty.out)
add_subdirectory(${RKNN_ZOO_DIR}/utils utils.out)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GST REQUIRED IMPORTED_TARGET gstreamer-1.0 gstreamer-app-1.0)

set(CMAKE_INSTALL_RPATH "$ORIGIN/lib")

add_executable(${PROJECT_NAME}
    src/main.cc
    src/config.cc
    src/log.cc
    src/time_sync.cc
    src/rtsp_source.cc
    src/udp_sender.cc
    ${ZOO_YOLOV8}/cpp/postprocess.cc
    ${ZOO_YOLOV8}/cpp/rknpu2/yolov8.cc
)

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${ZOO_YOLOV8}/cpp
    ${LIBRKNNRT_INCLUDES}
)

target_link_libraries(${PROJECT_NAME}
    imageutils
    fileutils
    imagedrawing
    ${LIBRKNNRT}
    PkgConfig::GST
    dl
)

find_package(Threads REQUIRED)
target_link_libraries(${PROJECT_NAME} Threads::Threads)

install(TARGETS ${PROJECT_NAME} DESTINATION .)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/config.yml DESTINATION .)
install(PROGRAMS ${CMAKE_CURRENT_SOURCE_DIR}/time_sync.sh DESTINATION .)
# только шаблон; настоящий .env с паролем создаётся на плате и в git/install не попадает
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/.env.example DESTINATION .)
install(FILES ${ZOO_YOLOV8}/model/coco_80_labels_list.txt DESTINATION model)
file(GLOB RKNN_FILES "${CMAKE_CURRENT_SOURCE_DIR}/model/*.rknn")
install(FILES ${RKNN_FILES} DESTINATION model)
