# I7565CPM_lite — упрощённая библиотека CANopen-мастера I-7565-CPM.
# Статическая библиотека + тесты на виртуальном порту + пример.
# Две конфигурации (CMakePresets.json), обе собираются в образе cpm-dev:
#   linux64 — хостовый g++ (тесты запускаются в контейнере)
#   win64   — кросс mingw-w64 x64 (тесты собираются, но не запускаются — без wine)
cmake_minimum_required(VERSION 3.16)
project(I7565CPM_lite LANGUAGES CXX)

option(CPM_LITE_TESTS "Собирать тесты и пример" ON)
option(CPM_LITE_SHARED "Собрать динамическую библиотеку вместо статической" OFF)

if(WIN32)
  set(PLATFORM_DIR src/platform/win)
else()
  set(PLATFORM_DIR src/platform/linux)
endif()

set(CPM_SOURCES
    src/Error.cpp
    src/Frame.cpp
    src/FrameReader.cpp
    src/Link.cpp
    src/Decode.cpp
    src/Eds.cpp
    src/EdsSequence.cpp
    src/Master.cpp
    src/Sequence.cpp
    ${PLATFORM_DIR}/ComPort.cpp
    ${PLATFORM_DIR}/SteadyClock.cpp)

if(CPM_LITE_SHARED)
  add_library(cpm_lite SHARED ${CPM_SOURCES})
  set_target_properties(cpm_lite PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
else()
  add_library(cpm_lite STATIC ${CPM_SOURCES})
endif()

target_compile_features(cpm_lite PUBLIC cxx_std_17)
target_include_directories(cpm_lite PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
# Строгие предупреждения для всех целей проекта: -Wold-style-cast и -Wsign-conversion
# прямо соответствуют правилам MISRA C++:2023 о преобразованиях.
set(CPM_STRICT_FLAGS -Wall -Wextra -Werror -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wnon-virtual-dtor
                     -Wold-style-cast)
target_compile_options(cpm_lite PRIVATE ${CPM_STRICT_FLAGS})
if(NOT WIN32)
  target_compile_options(cpm_lite PRIVATE -fvisibility=hidden)
endif()

# Статанализ библиотеки (cppcheck 2.17 из cpm-dev). Тесты и пример не
# анализируются: там намеренно сырые циклы и неконстантные ссылки на запросы.
# Подавлены только стилевые правила к колбэкам завершения (Request& по контракту)
# и к циклам поиска свободного дескриптора; всё остальное — ошибка сборки цели.
find_program(CPPCHECK_EXECUTABLE cppcheck)
if(CPPCHECK_EXECUTABLE)
  add_custom_target(cppcheck
      # Кэш анализа стирается: иначе исправленная находка держится в нём и портит код возврата.
      COMMAND ${CMAKE_COMMAND} -E remove_directory "${CMAKE_BINARY_DIR}/cppcheck-bdd"
      COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/cppcheck-bdd"
      COMMAND ${CPPCHECK_EXECUTABLE}
          --enable=warning,style,performance,portability
          --std=c++17 --check-level=exhaustive --inline-suppr --quiet --error-exitcode=1
          --suppress=constParameterReference --suppress=useStlAlgorithm
          --cppcheck-build-dir=${CMAKE_BINARY_DIR}/cppcheck-bdd
          -I ${CMAKE_CURRENT_SOURCE_DIR}/include
          ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/include
      WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
      COMMENT "cppcheck: библиотека (exhaustive)"
      VERBATIM)
endif()

if(CPM_LITE_TESTS)
  enable_testing()
  add_subdirectory(test)
  add_subdirectory(examples)
endif()
