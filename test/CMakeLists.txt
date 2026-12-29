# Тесты: библиотека + виртуальный порт/устройство/время, запуск без железа.
# Двойники (FakePort, FakeDevice, FakeClock) — в ../test_support: ими пользуется и пример.
add_executable(cpm_lite_tests
    ../test_support/FakePort.hpp
    test_framework.hpp
    test_main.cpp
    test_frame_reader.cpp
    test_link.cpp
    test_master.cpp
    test_eds.cpp)
target_include_directories(cpm_lite_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../test_support)
target_compile_options(cpm_lite_tests PRIVATE ${CPM_STRICT_FLAGS})
target_link_libraries(cpm_lite_tests PRIVATE cpm_lite)
add_test(NAME cpm_lite_tests COMMAND cpm_lite_tests)
