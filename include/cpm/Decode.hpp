#ifndef CPM_DECODE_HPP
#define CPM_DECODE_HPP

/// @file cpm/Decode.hpp
/// @brief Разбор ответов.
///
/// decode(): тело готового ответа (Request::data()) -> типизированный
/// результат. Request::get(out) вызывает decode только для ok()-запроса.
///
/// Состав функций — по таблице команд (protocol.md §4). Новый тип результата:
/// одна перегрузка decode() здесь и в src/Decode.cpp.
#include <cstdint>

#include "cpm/Buffer.hpp"
#include "cpm/Config.hpp"
#include "cpm/Event.hpp"
#include "cpm/Link.hpp"
#include "cpm/Pdo.hpp"
#include "cpm/SdoObject.hpp"
#include "cpm/Types.hpp"

namespace cpm {

/// Список узлов (scan, nodeList).
using NodeList = FixedArray<NodeId, kMaxNodeIds>;
/// Список COB-ID PDO узла.
using PdoIdList = FixedArray<CobId, kMaxPdoIds>;

/// @brief Разобрать тело ответа в значение типа out.
///
/// Общее для всех перегрузок:
/// @param d   Тело ответа (Request::data()).
/// @param id  Id запроса (node-id или COB-ID) — нужен там, где ответ не
///            повторяет идентификатор (описание PDO, последнее EMCY).
/// @param ok  Запрос успешен (Request::ok()).
/// @param[out] out Приёмник; не меняется, если возвращено false.
/// @return false — запрос не ok либо ответ короткий или не согласован с собой.

/// Однобайтные ответы: masterMode, canStatus.
bool decode(DataView d, std::uint16_t id, bool ok, std::uint8_t &out);
/// Версия прошивки, LE16.
bool decode(DataView d, std::uint16_t id, bool ok, std::uint16_t &out);
/// COB-ID, LE16 (syncId, emcyId).
bool decode(DataView d, std::uint16_t id, bool ok, CobId &out);
/// NMT-состояние узла.
bool decode(DataView d, std::uint16_t id, bool ok, NmtState &out);
/// Последнее EMCY: 8 байт, node — из id запроса.
bool decode(DataView d, std::uint16_t id, bool ok, EmcyEvent &out);
/// Битовая маска узлов (16 байт) -> список.
bool decode(DataView d, std::uint16_t id, bool ok, NodeList &out);
/// Список COB-ID PDO узла: LE16 подряд.
bool decode(DataView d, std::uint16_t id, bool ok, PdoIdList &out);
/// Данные PDO: тело как есть (readLast, remote).
bool decode(DataView d, std::uint16_t id, bool ok, Bytes &out);
/// Данные объекта SDO.
bool decode(DataView d, std::uint16_t id, bool ok, SdoData &out);
/// Описание PDO: [LE16(PDONo)][RxTx][TxType][LE16(EventTimer)][EntryCnt][map × LE32].
bool decode(DataView d, std::uint16_t id, bool ok, PdoMapping &out);
/// Ответ GetMultiPdoData: [n][IsNew[n]][DLen[n]][данные...]; cobIds заполнен
/// вызывающим, results — здесь.
bool decode(DataView d, std::uint16_t id, bool ok, PdoRead &out);

/// Результат готового запроса (см. Link::Request::get).
template <typename T>
bool Link::Request::get(T &out) const {
  return ok() && decode(data(), slot == nullptr ? 0 : slot->id, true, out);
}

}  // namespace cpm

#endif  // CPM_DECODE_HPP
