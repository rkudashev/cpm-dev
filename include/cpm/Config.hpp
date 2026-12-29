#ifndef CPM_CONFIG_HPP
#define CPM_CONFIG_HPP

//=========================================================================//
// ЁМКОСТИ БИБЛИОТЕКИ                                                       //
//=========================================================================//
// Вся память библиотеки фиксирована на этапе компиляции: нет new, vector,
// string, std::function. Если какого-то лимита мало для задачи — править
// здесь (значения должны быть константами).

#include <cstddef>

namespace cpm {

// Максимальная полезная нагрузка кадра (LEN — один байт).
inline constexpr std::size_t kFramePayloadMax = 255;
// Ёмкость байтового буфера кадра/параметров (':' + LEN + payload).
inline constexpr std::size_t kFrameBytes = kFramePayloadMax + 2;
// Число дескрипторов запросов в Link (одновременно в полёте и неосвобождённых).
inline constexpr std::size_t kPoolSize = 16;
// Лимит сегментированного SDO-ответа, байт.
inline constexpr std::size_t kSdoDataMax = 16u * 1024u;
// Одновременных сегментированных чтений SDO (каждое держит буфер kSdoDataMax).
inline constexpr std::size_t kSdoBufferCount = 2;
// Лимит записи SDO (LEN = 1 + 1 + 5 + n <= 255).
inline constexpr std::size_t kMaxSdoWrite = 248;
// Данных одного PDO (CAN-кадр).
inline constexpr std::size_t kPdoDataMax = 8;
// Master::readPdos / setPdoRemotePolling — максимум COB-ID в запросе.
inline constexpr std::size_t kMaxPdosPerRead = 25;
inline constexpr std::size_t kMaxPdosPerPolling = 125;
// Списки узлов (1..127) и COB-ID PDO узла.
inline constexpr std::size_t kMaxNodeIds = 127;
inline constexpr std::size_t kMaxPdoIds = 128;
// Записей mapping в одном PDO (влезает в кадр InstallPdoList).
inline constexpr std::size_t kMaxPdoEntries = 61;
// Буфер одного чтения порта.
inline constexpr std::size_t kPortReadBuf = 512;
// Длина имени порта и пути к EDS-файлу без завершающего нуля.
inline constexpr std::size_t kPortNameMax = 64;
inline constexpr std::size_t kPathMax = 260;
// Максимальный размер текста EDS-файла, байт.
inline constexpr std::size_t kEdsTextMax = 256u * 1024u;

}  // namespace cpm

#endif  // CPM_CONFIG_HPP
