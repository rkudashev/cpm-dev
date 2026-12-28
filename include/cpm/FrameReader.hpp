#ifndef CPM_FRAMEREADER_HPP
#define CPM_FRAMEREADER_HPP

//=========================================================================//
// СБОРЩИК КАДРОВ (УРОВЕНЬ 2)                                               //
//=========================================================================//
// Кадр: ':' (0x3A) | LEN | PAYLOAD[LEN]. Байты между кадрами (мусор, остатки
// рукопожатия) пропускаются до следующего ':'. Недособранный кадр живёт в
// накопителе до следующего feed(). Проверки LEN на правдоподобие нет — как в
// оригинале: ложный ':' посреди кадра разбирает поток до следующего кадра.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace cpm {

class FrameReader {
 public:
  // Вызывается для каждого полного кадра: len = LEN, payload = LEN байт.
  using FrameHandler = std::function<void(uint16_t len, const uint8_t *payload)>;

  explicit FrameReader(FrameHandler handler);

  // Скармливает байты из порта. Может вызвать handler несколько раз.
  void feed(const uint8_t *data, size_t n);

  // Выбросить недособранный кадр.
  void reset();

 private:
  FrameHandler handler_;
  std::vector<uint8_t> acc_;
};

}  // namespace cpm

#endif  // CPM_FRAMEREADER_HPP
