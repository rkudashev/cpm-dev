#ifndef CPM_TEST_FRAMEWORK_HPP
#define CPM_TEST_FRAMEWORK_HPP

//=========================================================================//
// МИНИМАЛЬНЫЙ ТЕСТОВЫЙ КАРКАС                                              //
//=========================================================================//
// Без макросов: тест — именованная функция void(TestContext &), набор тестов
// — массив TestCase, который test_main.cpp передаёт runSuite(). Проверки —
// check()/checkEq(): провал печатает сообщение и увеличивает счётчик
// провалов теста. Итог — числом провалов в коде возврата.
// Без исключений и внешних зависимостей.

#include <cstddef>
#include <cstdio>

namespace cpm {
namespace test {

struct TestContext {
  int failures = 0;
};

using TestFn = void (*)(TestContext &t);

struct TestCase {
  const char *name;
  TestFn fn;
};

struct TestSuite {
  const TestCase *cases;
  std::size_t count;
};

inline void check(TestContext &t, bool condition, const char *what) {
  if (!condition) {
    t.failures++;
    std::printf("  FAIL: %s\n", what);
  }
}

// Сравнение с печатью обоих значений (для целых).
template <typename T>
void checkEq(TestContext &t, const T &actual, const T &expected, const char *what) {
  if (!(actual == expected)) {
    t.failures++;
    std::printf("  FAIL: %s: %lld, ожидалось %lld\n", what, static_cast<long long>(actual),
                static_cast<long long>(expected));
  }
}

inline int runSuite(TestSuite suite) {
  int failedCases = 0;
  for (std::size_t i = 0; i < suite.count; i++) {
    TestContext t;
    std::printf("[ RUN  ] %s\n", suite.cases[i].name);
    suite.cases[i].fn(t);
    if (t.failures == 0) {
      std::printf("[  OK  ] %s\n", suite.cases[i].name);
    } else {
      std::printf("[ FAIL ] %s\n", suite.cases[i].name);
      failedCases++;
    }
  }
  return failedCases;
}

}  // namespace test
}  // namespace cpm

#endif  // CPM_TEST_FRAMEWORK_HPP
