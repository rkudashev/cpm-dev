//=========================================================================//
// ТЕСТЫ: точка входа                                                        //
//=========================================================================//

#include <cstdio>

#include "test_framework.hpp"

namespace cpm {
namespace test {
TestSuite frameReaderSuite();
TestSuite linkSuite();
TestSuite masterSuite();
TestSuite edsSuite();
}  // namespace test
}  // namespace cpm

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);  // провалы видны и при падении процесса
  const int failed = ::cpm::test::runSuite(::cpm::test::frameReaderSuite()) +
                     ::cpm::test::runSuite(::cpm::test::linkSuite()) + ::cpm::test::runSuite(::cpm::test::masterSuite()) +
                     ::cpm::test::runSuite(::cpm::test::edsSuite());
  std::printf("\n%d провал(ов) тестов\n", failed);
  return failed == 0 ? 0 : 1;
}
