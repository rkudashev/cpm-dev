//=========================================================================//
// EDS-ФАЙЛ (реализация)                                                     //
//=========================================================================//
// Разбор: секции [имя] -> ключи -> значения; имена секций и ключи приводятся
// к нижнему регистру. Значение обрезается от пробелов и кавычек, комментарий
// (';' или '%') с конца строки снимается. Числа: 0x — hex, иначе десятичное;
// $NODEID (в любом регистре) заменяется на node-id, слагаемое после '+' или
// до него прибавляется.

#include "cpm/Eds.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace cpm {

namespace {

std::string toLower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string trim(const std::string &s) {
  size_t b = 0;
  size_t e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b])))
    b++;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])))
    e--;
  return s.substr(b, e - b);
}

// Значение без кавычек и комментария.
std::string cleanValue(std::string v) {
  const size_t comment = v.find_first_of(std::string(";%"));
  if (comment != std::string::npos)
    v.resize(comment);
  v = trim(v);
  if (v.size() >= 2 && (v.front() == '"' || v.front() == '\'') && v.back() == v.front())
    v = v.substr(1, v.size() - 2);
  return trim(v);
}

// Число без $NODEID: 0x — hex, иначе десятичное. false — не разбирается.
bool parseNumber(const std::string &s, uint32_t &out) {
  const std::string t = trim(s);
  if (t.empty())
    return false;
  const bool hex = t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X');
  char *end = nullptr;
  const unsigned long v = std::strtoul(hex ? t.c_str() + 2 : t.c_str(), &end, hex ? 16 : 10);
  if (end == nullptr || *end != '\0')
    return false;
  out = static_cast<uint32_t>(v);
  return true;
}

}  // namespace

EdsFile EdsFile::parse(const std::string &text, NodeId node) {
  EdsFile eds;
  eds.node_ = node;
  std::string section;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    line = trim(line);
    if (line.empty() || line[0] == ';' || line[0] == '%')
      continue;
    if (line.back() == '\r')
      line.pop_back();
    if (line.empty())
      continue;
    if (line[0] == '[') {
      const size_t close = line.find(']');
      section = close == std::string::npos ? std::string() : toLower(trim(line.substr(1, close - 1)));
      if (!section.empty())
        eds.sections_[section];  // секция существует даже без ключей
      continue;
    }
    const size_t eq = line.find('=');
    if (eq == std::string::npos || section.empty())
      continue;
    const std::string key = toLower(trim(line.substr(0, eq)));
    if (!key.empty())
      eds.sections_[section][key] = cleanValue(line.substr(eq + 1));
  }
  eds.valid_ = !eds.sections_.empty();
  return eds;
}

EdsFile EdsFile::load(const std::string &path, NodeId node) {
  std::ifstream f(path, std::ios::binary);
  if (!f)
    return EdsFile();
  std::ostringstream ss;
  ss << f.rdbuf();
  return parse(ss.str(), node);
}

bool EdsFile::value(const std::string &section, const std::string &key, std::string &out) const {
  const auto s = sections_.find(toLower(section));
  if (s == sections_.end())
    return false;
  const auto k = s->second.find(toLower(key));
  if (k == s->second.end())
    return false;
  out = k->second;
  return true;
}

bool EdsFile::number(const std::string &section, const std::string &key, uint32_t &out) const {
  std::string v;
  if (!value(section, key, v))
    return false;

  const std::string low = toLower(v);
  const size_t dollar = low.find("$nodeid");
  if (dollar == std::string::npos)
    return parseNumber(v, out);

  // "$NODEID" без '+' не задаёт смещения — значение не определено.
  const size_t plus = low.find('+');
  if (plus == std::string::npos)
    return false;
  uint32_t base = 0;
  if (dollar > 0) {  // "<число>+$NODEID"
    if (!parseNumber(v.substr(0, plus), base))
      return false;
  } else if (plus + 1 < v.size()) {  // "$NODEID+<число>"
    if (!parseNumber(v.substr(plus + 1), base))
      return false;
  }
  out = base + node_.value;
  return true;
}

}  // namespace cpm
