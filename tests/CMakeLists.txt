cmake_minimum_required(VERSION 3.16)
project(NZXTKrakenPumpTests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Test)

set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../src)
add_executable(tst_pumpworker tst_pumpworker.cpp fakes.cpp fakes.h
               ${SRC}/ui/PumpWorker.cpp ${SRC}/ui/PumpWorker.h)
target_include_directories(tst_pumpworker PRIVATE ${SRC} ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(tst_pumpworker PRIVATE /utf-8)
target_compile_definitions(tst_pumpworker PRIVATE NOMINMAX)
target_link_libraries(tst_pumpworker PRIVATE Qt6::Core Qt6::Test)

enable_testing()
add_test(NAME tst_pumpworker COMMAND tst_pumpworker)
add_library(fake_nvml SHARED fake_nvml.cpp)
add_executable(tst_nvmlfan tst_nvmlfan.cpp ${SRC}/sensors/NvmlFan.cpp ${SRC}/sensors/NvmlFan.h)
add_dependencies(tst_nvmlfan fake_nvml)
target_include_directories(tst_nvmlfan PRIVATE ${SRC})
target_compile_options(tst_nvmlfan PRIVATE /utf-8)
target_compile_definitions(tst_nvmlfan PRIVATE NOMINMAX
    "NVML_TEST_DLL_PATH=\"$<TARGET_FILE:fake_nvml>\"")
target_link_libraries(tst_nvmlfan PRIVATE Qt6::Core Qt6::Test)
add_test(NAME tst_nvmlfan COMMAND tst_nvmlfan)
add_executable(tst_gpufan tst_gpufan.cpp ${SRC}/sensors/GpuFanState.h)
target_include_directories(tst_gpufan PRIVATE ${SRC})
target_compile_options(tst_gpufan PRIVATE /utf-8)
target_link_libraries(tst_gpufan PRIVATE Qt6::Core Qt6::Test)
add_test(NAME tst_gpufan COMMAND tst_gpufan)

find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets)
add_executable(tst_pumpwidget tst_pumpwidget.cpp fakes.cpp fakes.h fake_updatechecker.cpp
               ${SRC}/ui/PumpWidget.cpp ${SRC}/ui/PumpWidget.h
               ${SRC}/ui/PumpCurveEditor.cpp ${SRC}/ui/PumpCurveEditor.h
               ${SRC}/ui/PumpWorker.cpp ${SRC}/ui/PumpWorker.h
               ${SRC}/ui/KrakenOpenRGBSettings.cpp ${SRC}/ui/UpdateChecker.h)
target_include_directories(tst_pumpwidget PRIVATE ${SRC} ${CMAKE_CURRENT_SOURCE_DIR}
                           ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/openrgb)
target_compile_options(tst_pumpwidget PRIVATE /utf-8)
target_compile_definitions(tst_pumpwidget PRIVATE NOMINMAX)
target_link_libraries(tst_pumpwidget PRIVATE Qt6::Widgets Qt6::Test)
add_test(NAME tst_pumpwidget COMMAND tst_pumpwidget)
