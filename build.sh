#!/bin/sh
# Сборка и тесты I7565CPM_lite в образе cpm-dev (см. ../re_scripts/Dockerfile.cpm-dev).
# Использование (из любого места):
#   sh build.sh              # linux64: configure + build + тесты + пример
#   sh build.sh linux64      # то же
#   sh build.sh win64        # кросс mingw-w64 x64: библиотека + тесты + пример (без запуска)
#   sh build.sh cppcheck     # статанализ (cppcheck 2.17 из образа)
#   sh build.sh format       # проверка стиля clang-format (--dry-run -Werror)
#   sh build.sh format-fix   # переформатировать исходники
#
# Тесты для win64 собираются, но не запускаются: в образе нет wine.
# Docker нужен только для сборки и анализа; Python не используется.
set -e
MSYS_NO_PATHCONV=1                            # Git Bash: не превращать /p в P:/
export MSYS_NO_PATHCONV
ROOT="$(cd "$(dirname "$0")" && pwd)"

WHAT="${1:-linux64}"

docker image inspect cpm-dev >/dev/null 2>&1 || {
    echo "образ cpm-dev не найден: соберите его командой" >&2
    echo "  docker build -t cpm-dev -f <vc 64-bit lib>/re_scripts/Dockerfile.cpm-dev <vc 64-bit lib>/re_scripts" >&2
    exit 2
}

case "$WHAT" in
    linux64|win64)
        docker run --rm -v "$ROOT:/p" -w /p cpm-dev bash -c '
            set -e
            cmake --preset '"$WHAT"'
            cmake --build build/'"$WHAT"'
            if [ "'"$WHAT"'" = linux64 ]; then
                ctest --test-dir build/linux64 --output-on-failure
                echo "--- пример:"
                ./build/linux64/examples/cpm_lite_demo
            else
                echo "(тесты win64 не запускаются: в образе нет wine)"
            fi
        '
        ;;
    cppcheck)
        [ -d "$ROOT/build/linux64" ] || cmake_not_configured=1
        docker run --rm -v "$ROOT:/p" -w /p cpm-dev bash -c '
            set -e
            [ -d build/linux64 ] || cmake --preset linux64 >/dev/null
            cmake --build build/linux64 --target cppcheck
        '
        ;;
    format)
        docker run --rm -v "$ROOT:/p" -w /p cpm-dev \
            clang-format --dry-run -Werror include/cpm/*.hpp src/*.cpp src/platform/*/*.cpp test_support/*.hpp test/*.hpp test/*.cpp examples/*.cpp
        ;;
    format-fix)
        docker run --rm -v "$ROOT:/p" -w /p cpm-dev \
            clang-format -i include/cpm/*.hpp src/*.cpp src/platform/*/*.cpp test_support/*.hpp test/*.hpp test/*.cpp examples/*.cpp
        ;;
    *)
        echo "неизвестная цель '$WHAT' (доступны: linux64, win64, cppcheck, format, format-fix)" >&2
        exit 2
        ;;
esac
