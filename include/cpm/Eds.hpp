#ifndef CPM_EDS_HPP
#define CPM_EDS_HPP

/// @file cpm/Eds.hpp
/// @brief EDS-файл.
///
/// Чтение EDS-файла узла (стандартный INI-подобный формат CANopen: секции
/// [xxxx], [xxxxsubn], ключи слева, значения справа). Используется
/// EdsSequence. Значения с $NODEID разворачиваются под узел.
/// Синтаксис: hex с префиксом 0x, иначе десятичное; слагаемое после '+' к
/// $NODEID прибавляется (формы "$NODEID+0x600", "0x600+$NODEID" и др.).
///
/// Текст хранится в буфере kEdsTextMax без разбора; поиск секции/ключа —
/// проход по строкам при каждом запросе (запросов немного — только при
/// настройке узла). Объект большой: для стека разместить статически.
#include <array>
#include <cstddef>
#include <cstdint>

#include "cpm/Buffer.hpp"
#include "cpm/Config.hpp"
#include "cpm/Types.hpp"

namespace cpm {

/// EDS-файл узла: текст целиком плюс поиск по секциям.
class EdsFile {
 public:
  EdsFile() = default;
  /// Объект большой (kEdsTextMax): не копируется и не перемещается — передавать по ссылке.
  EdsFile(const EdsFile &) = delete;
  EdsFile &operator=(const EdsFile &) = delete;
  EdsFile(EdsFile &&) = delete;
  EdsFile &operator=(EdsFile &&) = delete;
  ~EdsFile() = default;

  /// @brief Скопировать и разобрать текст EDS.
  ///
  /// Текст не должен указывать в out.
  /// @param text  Текст файла, len байт (без требования завершающего нуля).
  /// @param len   Длина текста, байт.
  /// @param node  Узел, под который разворачивается $NODEID.
  /// @param[out] out Приёмник.
  /// @return false — текст не влезает в буфер или в нём нет ни одной секции
  ///         (тогда out.valid() == false).
  static bool parse(const char *text, std::size_t len, NodeId node, EdsFile &out);
  /// @brief Прочитать файл с диска.
  ///
  /// @param path Строка с завершающим нулом не длиннее kPathMax.
  /// @param node Узел, под который разворачивается $NODEID.
  /// @param[out] out Приёмник.
  /// @return false — не прочитан, велик или без секций.
  static bool load(const char *path, NodeId node, EdsFile &out);

  /// Файл прочитан и в нём есть хотя бы одна секция.
  bool valid() const {
    return parsed;
  }
  /// Узел, под который разворачивается $NODEID.
  NodeId node() const {
    return owner;
  }

  /// @brief Значение ключа секции (без кавычек и комментария).
  ///
  /// Имена секции и ключа — без учёта регистра.
  /// @param section Имя секции (например "1400sub1").
  /// @param key     Ключ.
  /// @param[out] out Указывает в текст файла и живёт, пока жив EdsFile.
  /// @return false — нет секции/ключа.
  bool value(TextView section, TextView key, TextView &out) const;

  /// @brief Значение как число с разворотом $NODEID.
  ///
  /// "$NODEID" без '+' считается не разбирающимся.
  /// @param section Имя секции.
  /// @param key     Ключ.
  /// @return false — нет значения или оно не число.
  /// @param[out] out Число; не меняется при false.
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
