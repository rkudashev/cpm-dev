#ifndef CPM_EDS_HPP
#define CPM_EDS_HPP

//=========================================================================//
// EDS-ФАЙЛ                                                                 //
//=========================================================================//
// Чтение EDS-файла узла (стандартный INI-подобный формат CANopen: секции
// [xxxx], [xxxxsubn], ключи слева, значения справа). Используется
// Master::configureFromEds. Значения с $NODEID разворачиваются под узел.
// Синтаксис: hex с префиксом 0x, иначе десятичное; слагаемое после '+' к
// $NODEID прибавляется (формы "$NODEID+0x600", "0x600+$NODEID" и др.).
//
// Текст хранится в буфере kEdsTextMax без разбора; поиск секции/ключа —
// проход по строкам при каждом запросе (запросов немного — только при
// configureFromEds). Объект большой: для стека разместить статически.

#include <array>
#include <cstddef>
#include <cstdint>

#include "cpm/Buffer.hpp"
#include "cpm/Config.hpp"
#include "cpm/Types.hpp"

namespace cpm {

class EdsFile {
 public:
  EdsFile() = default;
  // Объект большой (kEdsTextMax): не копируется и не перемещается — передавать по ссылке.
  EdsFile(const EdsFile &) = delete;
  EdsFile &operator=(const EdsFile &) = delete;
  EdsFile(EdsFile &&) = delete;
  EdsFile &operator=(EdsFile &&) = delete;
  ~EdsFile() = default;

  // Скопировать и разобрать текст EDS. false — текст не влезает в буфер или
  // в нём нет ни одной секции (тогда out.valid() == false).
  static bool parse(const char *text, std::size_t len, NodeId node, EdsFile &out);
  // Прочитать файл с диска (путь — строка с завершающим нулом не длиннее
  // kPathMax). false — не прочитан, велик или пуст.
  static bool load(const char *path, NodeId node, EdsFile &out);

  bool valid() const {
    return parsed;
  }
  NodeId node() const {
    return owner;
  }

  // Значение ключа секции (без кавычек и комментария); out указывает в текст
  // файла и живёт, пока жив EdsFile. false — нет секции/ключа.
  bool value(TextView section, TextView key, TextView &out) const;

  // Значение как число с разворотом $NODEID. false — нет или не разбирается.
  bool number(TextView section, TextView key, std::uint32_t &out) const;

 private:
  // Пустое состояние под узел node (сам текст не стирается — читается [0, textLen)).
  void reset(NodeId node);

  std::array<char, kEdsTextMax> text{};
  std::size_t textLen = 0;
  NodeId owner{0};
  bool parsed = false;
};

}  // namespace cpm

#endif  // CPM_EDS_HPP
