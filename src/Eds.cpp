//=========================================================================//
// EDS-ФАЙЛ (реализация)                                                     //
//=========================================================================//
// Текст хранится как есть. Каждый запрос (секция, ключ) — проход по строкам:
// имя секции и ключ сравниваются без учёта регистра. Значение обрезается от
// пробелов и кавычек, комментарий (';' или '%') с конца строки снимается.
// Числа: 0x — hex, иначе десятичное; $NODEID (в любом регистре) заменяется на
// node-id, слагаемое после '+' или до него прибавляется.

#include "cpm/Eds.hpp"

#include <array>
#include <cstdio>

namespace cpm {

namespace {

constexpr std::size_t kReadChunk = 1024;
constexpr std::uint32_t kUint32Max = 0xFFFFFFFFu;
constexpr std::uint32_t kCaseOffset = 32u;  // 'a' - 'A'

bool isSpace(char c) {
  return c == ' ' || c == '\t' || c == '\r';
}

char toLower(char c) {
  char result = c;
  if (c >= 'A' && c <= 'Z') {
    result = static_cast<char>(static_cast<std::uint32_t>(c) + kCaseOffset);
  }
  return result;
}

TextView trim(TextView s) {
  std::size_t b = 0;
  std::size_t e = s.size();
  bool scanning = true;
  while (b < e && scanning) {
    if (isSpace(s[b])) {
      b++;
    } else {
      scanning = false;
    }
  }
  scanning = true;
  while (e > b && scanning) {
    if (isSpace(s[e - 1])) {
      e--;
    } else {
      scanning = false;
    }
  }
  return s.slice(b, e - b);
}

bool iEquals(TextView a, TextView b) {
  bool same = a.size() == b.size();
  for (std::size_t i = 0; same && i < a.size(); i++) {
    same = toLower(a[i]) == toLower(b[i]);
  }
  return same;
}

// Регистронезависимый поиск подстроки; size() — не найдено.
std::size_t findCi(TextView s, TextView pat) {
  std::size_t result = s.size();
  bool found = false;
  for (std::size_t i = 0; i + pat.size() <= s.size() && !found; i++) {
    found = iEquals(s.slice(i, pat.size()), pat);
    if (found) {
      result = i;
    }
  }
  return result;
}

// Значение без кавычек и комментария.
TextView cleanValue(TextView v) {
  std::size_t comment = v.find(';');
  const std::size_t percent = v.find('%');
  if (percent < comment) {
    comment = percent;
  }
  TextView t = trim(comment < v.size() ? v.slice(0, comment) : v);
  if (t.size() >= 2 && (t[0] == '"' || t[0] == '\'') && t[t.size() - 1] == t[0]) {
    t = trim(t.slice(1, t.size() - 2));
  }
  return t;
}

// Число без $NODEID: 0x — hex, иначе десятичное. false — не разбирается.
bool parseNumber(TextView t, std::uint32_t &out) {
  const TextView s = trim(t);
  bool ok = !s.empty();
  std::uint32_t base = 10;
  std::size_t i = 0;
  if (ok && s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
    base = 16;
    i = 2;
  }
  std::uint32_t v = 0;
  for (; ok && i < s.size(); i++) {
    const char c = s[i];
    std::uint32_t digit = 0;
    if (c >= '0' && c <= '9') {
      digit = static_cast<std::uint32_t>(c) - static_cast<std::uint32_t>('0');
    } else if (c >= 'a' && c <= 'f') {
      digit = static_cast<std::uint32_t>(c) - static_cast<std::uint32_t>('a') + 10u;
    } else if (c >= 'A' && c <= 'F') {
      digit = static_cast<std::uint32_t>(c) - static_cast<std::uint32_t>('A') + 10u;
    } else {
      ok = false;
    }
    if (ok && digit >= base) {
      ok = false;
    }
    if (ok) {
      if (v > (kUint32Max - digit) / base) {
        ok = false;  // переполнение
      } else {
        v = v * base + digit;
      }
    }
  }
  if (ok) {
    out = v;
  }
  return ok;
}

// Строка с позиции pos; возврат — позиция начала следующей (size() — строка последняя).
std::size_t nextLine(TextView text, std::size_t pos, TextView &line) {
  const TextView rest = text.slice(pos, text.size() - pos);
  const std::size_t eol = rest.find('\n');
  std::size_t after = text.size();
  if (eol >= rest.size()) {
    line = rest;
  } else {
    line = rest.slice(0, eol);
    after = pos + eol + 1;
  }
  return after;
}

bool isCommentOrEmpty(TextView line) {
  return line.empty() || line[0] == ';' || line[0] == '%';
}

// Есть ли в строке имя секции [name] (непустое); name — содержимое скобок.
bool sectionName(TextView line, TextView &name) {
  bool isSection = false;
  if (!line.empty() && line[0] == '[') {
    const std::size_t close = line.find(']');
    if (close < line.size()) {
      name = trim(line.slice(1, close - 1));
      isSection = !name.empty();
    }
  }
  return isSection;
}

// Есть ли в тексте хоть одна секция с именем.
bool hasSection(TextView content) {
  bool found = false;
  std::size_t pos = 0;
  while (pos < content.size() && !found) {
    TextView line;
    TextView name;
    pos = nextLine(content, pos, line);
    found = sectionName(trim(line), name);
  }
  return found;
}

}  // namespace

void EdsFile::reset(NodeId node) {
  textLen = 0;
  owner = node;
  parsed = false;
}

bool EdsFile::parse(const char *text, std::size_t len, NodeId node, EdsFile &out) {
  bool ok = len <= kEdsTextMax;
  if (ok) {
    out.reset(node);
    for (std::size_t i = 0; i < len; i++) {
      out.text[i] = text[i];
    }
    out.textLen = len;
    out.parsed = hasSection(TextView(out.text.data(), out.textLen));
    ok = out.parsed;
  }
  return ok;
}

bool EdsFile::load(const char *path, NodeId node, EdsFile &out) {
  bool ok = false;
  std::FILE *file = std::fopen(path, "rb");
  if (file != nullptr) {
    out.reset(node);
    std::array<char, kReadChunk> chunk{};
    std::size_t total = 0;
    bool reading = true;
    while (reading) {
      const std::size_t n = std::fread(chunk.data(), 1, chunk.size(), file);
      for (std::size_t i = 0; i < n; i++) {
        out.text[total + i] = chunk[i];
      }
      total += n;
      // n < размера порции — конец файла; порция заполнена целиком — читаем дальше
      reading = n == chunk.size() && total < kEdsTextMax;
    }
    const bool whole = std::feof(file) != 0;
    static_cast<void>(std::fclose(file));
    out.textLen = total;
    out.parsed = whole && hasSection(TextView(out.text.data(), out.textLen));
    ok = out.parsed;
  }
  return ok;
}

bool EdsFile::value(TextView section, TextView key, TextView &out) const {
  const TextView content(text.data(), textLen);
  bool present = false;
  bool inSection = false;
  std::size_t pos = 0;
  while (pos < content.size() && !present) {
    TextView line;
    pos = nextLine(content, pos, line);
    line = trim(line);
    TextView name;
    if (sectionName(line, name)) {
      inSection = iEquals(name, section);
    } else if (inSection && !isCommentOrEmpty(line)) {
      const std::size_t eq = line.find('=');
      if (eq < line.size() && iEquals(trim(line.slice(0, eq)), key)) {
        out = cleanValue(line.slice(eq + 1, line.size() - eq - 1));
        present = true;
      }
    }
  }
  return present;
}

bool EdsFile::number(TextView section, TextView key, std::uint32_t &out) const {
  TextView v;
  bool ok = value(section, key, v);
  if (ok) {
    const std::size_t dollar = findCi(v, TextView("$NODEID", 6));
    if (dollar >= v.size()) {
      ok = parseNumber(v, out);
    } else {
      // "$NODEID" без '+' не задаёт смещения — значение не определено.
      const std::size_t plus = v.find('+');
      std::uint32_t base = 0;
      if (plus >= v.size()) {
        ok = false;
      } else if (dollar > 0) {  // "<число>+$NODEID"
        ok = parseNumber(v.slice(0, plus), base);
      } else if (plus + 1 < v.size()) {  // "$NODEID+<число>"
        ok = parseNumber(v.slice(plus + 1, v.size() - plus - 1), base);
      }
      if (ok) {
        out = base + owner.value;
      }
    }
  }
  return ok;
}

}  // namespace cpm
