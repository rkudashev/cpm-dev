//=========================================================================//
// ТЕСТЫ: сборщик кадров                                                     //
//=========================================================================//

#include "cpm/FrameReader.hpp"
#include "cpm/Types.hpp"

#include "test_framework.hpp"

using cpm::Bytes;
using cpm::FrameReader;

namespace {

// Собрать кадр ':' LEN payload.
Bytes mk(Bytes payload) {
  Bytes f;
  f.reserve(payload.size() + 2);
  f.push_back(0x3A);
  f.push_back(static_cast<uint8_t>(payload.size()));
  f.insert(f.end(), payload.begin(), payload.end());
  return f;
}

}  // namespace

TEST(frame_reader_single_frame) {
  std::vector<std::pair<uint16_t, Bytes>> got;
  FrameReader r([&](uint16_t len, const uint8_t *p) { got.emplace_back(len, Bytes(p, p + len)); });
  const Bytes f = mk({0x82, 0x00, 0x00, 0x00});
  r.feed(f.data(), f.size());
  CHECK_EQ(got.size(), 1u);
  CHECK_EQ(got[0].first, 4);
  CHECK(got[0].second == (Bytes{0x82, 0x00, 0x00, 0x00}));
}

TEST(frame_reader_split_across_feeds) {
  std::vector<Bytes> got;
  FrameReader r([&](uint16_t, const uint8_t *p) { got.emplace_back(p, p + 3); });
  const Bytes a = mk({1, 2, 3});
  const Bytes b = mk({4, 5, 6});
  Bytes all = a;
  all.insert(all.end(), b.begin(), b.end());
  for (size_t i = 0; i < all.size(); i++)  // по одному байту
    r.feed(all.data() + i, 1);
  CHECK_EQ(got.size(), 2u);
  CHECK(got[0] == (Bytes{1, 2, 3}));
  CHECK(got[1] == (Bytes{4, 5, 6}));
}

TEST(frame_reader_skips_garbage) {
  std::vector<Bytes> got;
  FrameReader r([&](uint16_t, const uint8_t *p) { got.emplace_back(p, p + 2); });
  Bytes all{0x21, 0x30, 0x30, 0x37, 0x0D, 0x0A};  // остаток рукопожатия "!007565CPM\r\n" без начала
  const Bytes f = mk({9, 9});
  all.insert(all.end(), f.begin(), f.end());
  r.feed(all.data(), all.size());
  CHECK_EQ(got.size(), 1u);
  CHECK(got[0] == (Bytes{9, 9}));
}

TEST(frame_reader_max_len_and_reset) {
  std::vector<uint16_t> lens;
  Bytes big(255, 0xAB);
  FrameReader r([&](uint16_t len, const uint8_t *) { lens.push_back(len); });
  const Bytes f = mk(big);
  Bytes half(f.begin(), f.begin() + 10);
  r.feed(half.data(), half.size());  // неполный кадр
  CHECK(lens.empty());
  r.reset();                             // выбросить накопленное
  r.feed(f.data() + 10, f.size() - 10);  // остаток без ':' — мусор, кадра нет
  CHECK(lens.empty());
  r.feed(f.data(), f.size());
  CHECK_EQ(lens.size(), 1u);
  CHECK_EQ(lens[0], 255);
}
