#ifndef CPM_FRAMEREADER_HPP
#define CPM_FRAMEREADER_HPP

/// @file cpm/FrameReader.hpp
/// @brief Сборщик кадров.
///
/// Кадр: ':' (0x3A) | LEN | PAYLOAD[LEN]. Байты между кадрами (мусор, остатки
/// рукопожатия) пропускаются до следующего ':'. Недособранный кадр живёт в
/// накопителе до следующего feed()/reset(). Проверки LEN на правдоподобие нет
/// — как в оригинале: ложный ':' посреди кадра разбирает поток до следующего
/// кадра. Накопитель ёмкостью kFrameBytes: более длинный «кадр» — мусор без
/// ':' и отбрасывается.

#include <array>
#include <cstddef>
#include <cstdint>

#include "cpm/Buffer.hpp"
#include "cpm/Frame.hpp"

namespace cpm {

class FrameReader {
 public:
  /// @brief Вызывается для каждого полного кадра: payload = LEN байт после LEN.
  using FrameHandler = void (*)(DataView payload, void *ctx);

  /// Сборщик, вызывающий handler с контекстом ctx для каждого полного кадра.
  FrameReader(FrameHandler handler, void *ctx);

  FrameReader(const FrameReader &) = delete;
  FrameReader &operator=(const FrameReader &) = delete;

  /// @brief Скармливает байты из порта. Может вызвать handler несколько раз.
  void feed(DataView data);

  /// @brief Выбросить недособранный кадр.
  void reset();

 private:
  void emitFrame();

  FrameHandler handler;
  void *ctx;
  std::array<std::uint8_t, kFrameBytes> acc{};  // ':' + LEN + payload
  std::size_t accLen = 0;
};

}  // namespace cpm

#endif  // CPM_FRAMEREADER_HPP
