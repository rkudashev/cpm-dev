# Тесты: библиотека + виртуальный порт/устройство/время, запуск без железа.
add_executable(cpm_lite_tests
    FakePort.hpp
    test_framework.hpp
    test_main.cpp
    test_frame_reader.cpp
    test_link.cpp
    test_master.cpp
    test_eds.cpp)
target_compile_options(cpm_lite_tests PRIVATE -Wall -Wextra -Werror -Wpedantic)
target_link_libraries(cpm_lite_tests PRIVATE cpm_lite)
add_test(NAME cpm_lite_tests COMMAND cpm_lite_tests)
