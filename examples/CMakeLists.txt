# Пример: полный цикл обмена с виртуальным устройством (без железа).
add_executable(cpm_lite_demo demo.cpp ../test/FakePort.hpp)
target_compile_options(cpm_lite_demo PRIVATE -Wall -Wextra -Werror -Wpedantic)
target_link_libraries(cpm_lite_demo PRIVATE cpm_lite)
