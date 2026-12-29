#ifndef CPM_PDO_HPP
#define CPM_PDO_HPP

/// @file cpm/Pdo.hpp
/// @brief Процесс данных (PDO).
///
/// Лёгкий дескриптор процесса данных по COB-ID. Создаётся Master::pdo().
/// Данные PDO устройство хранит у себя: readLast()/remote() читают последний
/// образ (remote() — после RTR).

#include "cpm/Buffer.hpp"
#include "cpm/Config.hpp"
#include "cpm/Link.hpp"
#include "cpm/Types.hpp"

namespace cpm {

class Master;

/// PDO по COB-ID (дескриптор: Master + COB-ID).
class Pdo {
 public:
  Pdo(Master &master, CobId cobId);

  /// COB-ID PDO.
  CobId id() const {
    return cob;
  }

  /// @brief Последние данные PDO из устройства (класс 0x38).
  ///
  /// Результат — request.get(Bytes &). Пока PDO не приходил — Error::NoData.
  Request readLast();

  /// @brief Записать data по смещению offset в образ PDO с подтверждением (класс 0x30).
  Request write(DataView data, std::uint8_t offset = 0);

  /// @brief То же без подтверждения (бывший PDOWrite_Fast).
  /// @return false — порт не открыт или запись не удалась.
  bool writeFast(DataView data, std::uint8_t offset = 0);

  /// @brief RTR-запрос: устройство шлёт запрос и возвращает ответ PDO (класс 0x31).
  ///
  /// Результат — request.get(Bytes &).
  Request remote();

  /// @brief RTR-запрос без ожидания ответа (бывший PDORemote_Fast).
  /// @return false — порт не открыт или запись не удалась.
  bool remoteFast();

  /// @brief Тип передачи PDO в устройстве (класс 0x35).
  Request setTxType(std::uint8_t txType);

  /// @brief Event timer TPDO, мс (класс 0x36).
  Request setEventTimer(milliseconds timer);

  /// @brief Inhibit time PDO, мс (класс 0x3A).
  Request setInhibitTime(milliseconds time);

  /// @brief Число используемых mapping-записей (класс 0x34).
  Request setUsedEntries(std::uint8_t entry);

  /// @brief Заменить COB-ID PDO (класс 0x32); ответ адресуется новому COB-ID.
  Request changeId(CobId newId);

  /// @brief Описание PDO: номер, направление, тип передачи, event timer, mapping (класс 0x37).
  ///
  /// Результат — request.get(PdoMapping &); cobId в результате — из запроса.
  Request info();

 private:
  Master &master;
  CobId cob;
};

/// Данные одного PDO из ответа Cmd::GetMultiPdoData.
struct PdoData {
  CobId cobId{0};                              ///< COB-ID, под которым запрошены данные.
  std::uint8_t isNew = 0;                      ///< 1 — данные пришли с прошлого запроса.
  FixedArray<std::uint8_t, kPdoDataMax> data;  ///< Данные PDO.
};

/// Запрос-результат Master::readPdos.
///
/// cobIds заполняет вызывающий (1..kMaxPdosPerRead) до отправки; results
/// заполняет request.get(io) после готовности.
struct PdoRead {
  FixedArray<CobId, kMaxPdosPerRead> cobIds;     ///< Что запросить.
  FixedArray<PdoData, kMaxPdosPerRead> results;  ///< Что получено.
};

}  // namespace cpm

#endif  // CPM_PDO_HPP
