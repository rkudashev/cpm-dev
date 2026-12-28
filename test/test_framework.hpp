#ifndef CPM_TEST_FRAMEWORK_HPP
#define CPM_TEST_FRAMEWORK_HPP

//=========================================================================//
// МИНИМАЛЬНЫЙ ТЕСТОВЫЙ КАРКАС                                              //
//=========================================================================//
// TEST(name) регистрирует функцию; CHECK(cond) и CHECK_EQ(a, b) внутри
// проверяют условие и печатают файл:строку при провале. Итог — числом
// провалов в коде возврата процесса. Без исключений и внешних зависимостей.

#include <cstdio>
#include <string>
#include <vector>

namespace cpm {
namespace test {

struct Registry {
  struct Case {
    const char *name;
    void (*fn)();
  };
  static std::vector<Case> &cases() {
    static std::vector<Case> c;
    return c;
  }
  static int &failures() {
    static int f = 0;
    return f;
  }
};

struct Registrar {
  Registrar(const char *name, void (*fn)()) {
    Registry::cases().push_back(Registry::Case{name, fn});
  }
};

inline int runAll() {
  int failedCases = 0;
  for (const auto &c : Registry::cases()) {
    const int before = Registry::failures();
    std::printf("[ RUN  ] %s\n", c.name);
    c.fn();
    if (Registry::failures() == before) {
      std::printf("[  OK  ] %s\n", c.name);
    } else {
      std::printf("[ FAIL ] %s\n", c.name);
      failedCases++;
    }
  }
  std::printf("\n%d тест(ов), %d провал(ов) проверок, %d провал(ов) тестов\n", static_cast<int>(Registry::cases().size()),
              Registry::failures(), failedCases);
  return failedCases == 0 ? 0 : 1;
}

}  // namespace test
}  // namespace cpm

#define TEST(name)                                             \
  void name();                                                 \
  static ::cpm::test::Registrar registrar_##name(#name, name); \
  void name()

#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      ::cpm::test::Registry::failures()++;                                   \
      std::printf("  %s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
    }                                                                        \
  } while (false)

// Сравнение с печатью обоих значений (для чисел и указателей).
#define CHECK_EQ(a, b)                                                                            \
  do {                                                                                            \
    auto va_ = (a);                                                                               \
    auto vb_ = (b);                                                                               \
    if (!(va_ == vb_)) {                                                                          \
      ::cpm::test::Registry::failures()++;                                                        \
      std::printf("  %s:%d: CHECK_EQ(%s, %s) failed: %lld vs %lld\n", __FILE__, __LINE__, #a, #b, \
                  static_cast<long long>(va_), static_cast<long long>(vb_));                      \
    }                                                                                             \
  } while (false)

#endif  // CPM_TEST_FRAMEWORK_HPP
