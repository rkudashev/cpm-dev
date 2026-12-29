//=========================================================================//
// ТЕСТЫ: парсер EDS                                                         //
//=========================================================================//

#include <cstdio>

#include "cpm/Eds.hpp"

#include "test_framework.hpp"

using cpm::EdsFile;
using cpm::NodeId;
using cpm::TextView;
using cpm::test::TestCase;
using cpm::test::TestContext;
using namespace cpm::test;

namespace {

const char *kText =
    "; комментарий\n"
    "[1000]\n"
    "ParameterName=Device Type\n"
    "DefaultValue=0x00010191   ; тип устройства\n"
    "\n"
    "[1017]\n"
    "ParameterName=Producer heartbeat time\n"
    "DefaultValue=\"500\"\n"
    "AccessType=rw\n"
    "\n"
    "[1400sub1]\n"
    "DefaultValue=$NODEID+0x200\n"
    "[1800sub1]\n"
    "DefaultValue=0x180+$NodeID\n"
    "[1801sub1]\n"
    "DefaultValue=$NODEID\n"
    "[1802sub1]\n"
    "DefaultValue=abc\n";

std::size_t textLen(const char *s) {
  return cpm::viewOfCString(s, cpm::kEdsTextMax).size();
}

TextView tv(const char *s) {
  return cpm::viewOfCString(s, 64);
}

// Значение ключа равно строке?
bool valueIs(const EdsFile &eds, const char *section, const char *key, const char *expected) {
  TextView v;
  return eds.value(tv(section), tv(key), v) && v == tv(expected);
}

void edsParseSectionsAndValues(TestContext &t) {
  EdsFile eds;
  check(t, EdsFile::parse(kText, textLen(kText), NodeId{7}, eds), "файл разобран");
  check(t, eds.valid(), "файл валиден");
  check(t, valueIs(eds, "1000", "DefaultValue", "0x00010191"), "комментарий после ';' снят");
  check(t, valueIs(eds, "1000", "parametername", "Device Type"), "ключ без учёта регистра");
  check(t, valueIs(eds, "1400SUB1", "defaultvalue", "$NODEID+0x200"), "секция без учёта регистра");
  check(t, valueIs(eds, "1017", "DefaultValue", "500"), "кавычки сняты");
  TextView v;
  check(t, !eds.value(tv("9999"), tv("DefaultValue"), v), "секции нет");
  check(t, !eds.value(tv("1000"), tv("Missing"), v), "ключа нет");
}

void edsNumbersAndNodeid(TestContext &t) {
  EdsFile eds;
  static_cast<void>(EdsFile::parse(kText, textLen(kText), NodeId{7}, eds));
  std::uint32_t n = 0;
  check(t, eds.number(tv("1000"), tv("DefaultValue"), n), "число hex");
  checkEq<std::uint32_t>(t, n, 0x00010191u, "0x00010191");
  check(t, eds.number(tv("1017"), tv("DefaultValue"), n), "число dec");
  checkEq<std::uint32_t>(t, n, 500u, "500");
  check(t, eds.number(tv("1400sub1"), tv("DefaultValue"), n), "$NODEID+0x200");
  checkEq<std::uint32_t>(t, n, 0x207u, "$NODEID+0x200 при узле 7");
  check(t, eds.number(tv("1800sub1"), tv("DefaultValue"), n), "0x180+$NODEID, $NodeID в любом регистре");
  checkEq<std::uint32_t>(t, n, 0x187u, "0x180+$NODEID при узле 7");
  check(t, !eds.number(tv("1801sub1"), tv("DefaultValue"), n), "$NODEID без '+' — не определено");
  check(t, !eds.number(tv("1802sub1"), tv("DefaultValue"), n), "не число");
  check(t, !eds.number(tv("1803sub1"), tv("DefaultValue"), n), "секции нет");
}

void edsEmptyAndGarbageAreInvalid(TestContext &t) {
  EdsFile a;
  EdsFile b;
  check(t, !EdsFile::parse("", 0, NodeId{1}, a) && !a.valid(), "пустой текст не валиден");
  check(t, !EdsFile::parse("just text without sections\n", 27, NodeId{1}, b) && !b.valid(), "текст без секций не валиден");
}

void edsLoadFromFile(TestContext &t) {
  const char *path = "cpm_lite_test_tmp.eds";
  std::FILE *f = std::fopen(path, "wb");
  check(t, f != nullptr, "временный файл создан");
  if (f != nullptr) {
    static_cast<void>(std::fputs("[1000]\nDefaultValue=1\n", f));
    static_cast<void>(std::fclose(f));
  }
  EdsFile eds;
  check(t, EdsFile::load(path, NodeId{3}, eds) && eds.valid(), "файл прочитан");
  std::uint32_t n = 0;
  check(t, eds.number(tv("1000"), tv("DefaultValue"), n), "число из файла");
  checkEq<std::uint32_t>(t, n, 1u, "DefaultValue=1");
  static_cast<void>(std::remove(path));
  EdsFile missing;
  check(t, !EdsFile::load("cpm_lite_no_such_file.eds", NodeId{3}, missing) && !missing.valid(), "нет файла — не валиден");
}

const TestCase kCases[] = {
    {"eds_parse_sections_and_values", &edsParseSectionsAndValues},
    {"eds_numbers_and_nodeid", &edsNumbersAndNodeid},
    {"eds_empty_and_garbage_are_invalid", &edsEmptyAndGarbageAreInvalid},
    {"eds_load_from_file", &edsLoadFromFile},
};

}  // namespace

namespace cpm {
namespace test {
TestSuite edsSuite() {
  return TestSuite{kCases, sizeof(kCases) / sizeof(kCases[0])};
}
}  // namespace test
}  // namespace cpm
