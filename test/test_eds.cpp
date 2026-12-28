//=========================================================================//
// ТЕСТЫ: парсер EDS                                                         //
//=========================================================================//

#include <cstdio>
#include <fstream>
#include <string>

#include "cpm/Eds.hpp"

#include "test_framework.hpp"

using cpm::EdsFile;
using cpm::NodeId;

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

std::string writeTemp(const std::string &text) {
  const char *path = "cpm_lite_test_tmp.eds";
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  f << text;
  return path;
}

}  // namespace

TEST(eds_parse_sections_and_values) {
  const EdsFile eds = EdsFile::parse(kText, NodeId{7});
  CHECK(eds.valid());
  std::string v;
  CHECK(eds.value("1000", "DefaultValue", v));
  CHECK(v == "0x00010191");                      // комментарий после ';' снят
  CHECK(eds.value("1000", "parametername", v));  // ключ без учёта регистра
  CHECK(v == "Device Type");
  CHECK(eds.value("1400SUB1", "defaultvalue", v));  // секция без учёта регистра
  CHECK(v == "$NODEID+0x200");
  CHECK(eds.value("1017", "DefaultValue", v));
  CHECK(v == "500");  // кавычки сняты
  CHECK(!eds.value("9999", "DefaultValue", v));
  CHECK(!eds.value("1000", "Missing", v));
}

TEST(eds_numbers_and_nodeid) {
  const EdsFile eds = EdsFile::parse(kText, NodeId{7});
  uint32_t n = 0;
  CHECK(eds.number("1000", "DefaultValue", n));
  CHECK_EQ(n, 0x00010191u);
  CHECK(eds.number("1017", "DefaultValue", n));
  CHECK_EQ(n, 500u);
  CHECK(eds.number("1400sub1", "DefaultValue", n));  // $NODEID+0x200
  CHECK_EQ(n, 0x207u);
  CHECK(eds.number("1800sub1", "DefaultValue", n));  // 0x180+$NODEID, $NodeID в любом регистре
  CHECK_EQ(n, 0x187u);
  CHECK(!eds.number("1801sub1", "DefaultValue", n));  // $NODEID без '+' — не определено
  CHECK(!eds.number("1802sub1", "DefaultValue", n));  // не число
  CHECK(!eds.number("1803sub1", "DefaultValue", n));  // секции нет
}

TEST(eds_empty_and_garbage_are_invalid) {
  CHECK(!EdsFile::parse("", NodeId{1}).valid());
  CHECK(!EdsFile::parse("just text without sections\n", NodeId{1}).valid());
}

TEST(eds_load_from_file) {
  const std::string path = writeTemp("[1000]\nDefaultValue=1\n");
  const EdsFile eds = EdsFile::load(path, NodeId{3});
  std::remove(path.c_str());
  CHECK(eds.valid());
  uint32_t n = 0;
  CHECK(eds.number("1000", "DefaultValue", n));
  CHECK_EQ(n, 1u);
  CHECK(!EdsFile::load("cpm_lite_no_such_file.eds", NodeId{3}).valid());
}
