# Пример: полный цикл обмена с виртуальным устройством (без железа).
add_executable(cpm_lite_demo demo.cpp ../test_support/FakePort.hpp)
target_compile_options(cpm_lite_demo PRIVATE ${CPM_STRICT_FLAGS})
target_link_libraries(cpm_lite_demo PRIVATE cpm_lite)
