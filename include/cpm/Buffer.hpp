#ifndef CPM_BUFFER_HPP
#define CPM_BUFFER_HPP

//=========================================================================//
// ФИКСИРОВАННЫЕ БУФЕРЫ И ПРЕДСТАВЛЕНИЯ                                      //
//=========================================================================//
// FixedArray<T, N> — массив фиксированной ёмкости со счётчиком заполнения
// (замена std::vector): элементы [0, size()). push_back за пределами ёмкости
// не пишет — переполнение исключается проверками в вызывающем коде.
// BasicView<T> — не владеющее представление [data, data + size) (замена пары
// «указатель + длина»): operator[] вместо адресной арифметики. DataView —
// байты протокола, TextView — текст (EDS).
// Bytes — буфер кадра/параметров команды.

#include <array>
#include <cstddef>
#include <cstdint>

#include "cpm/Config.hpp"

namespace cpm {

template <typename T, std::size_t N>
class FixedArray {
 public:
  static constexpr std::size_t kCapacity = N;

  FixedArray() = default;
  FixedArray(const FixedArray &) = default;
  FixedArray &operator=(const FixedArray &) = default;
  FixedArray(FixedArray &&) noexcept = default;
  FixedArray &operator=(FixedArray &&) noexcept = default;
  ~FixedArray() noexcept = default;

  std::size_t size() const {
    return count;
  }
  bool empty() const {
    return count == 0;
  }
  bool full() const {
    return count >= N;
  }
  void clear() {
    count = 0;
  }

  // Добавить в конец. Если ёмкость исчерпана — не делает ничего; вызывающий
  // код обязан проверить size()/full() там, где переполнение возможно.
  void push_back(const T &value) {
    if (count < N) {
      items[count] = value;
      count++;
    }
  }

  const T &operator[](std::size_t i) const {
    return items[i];
  }
  T &operator[](std::size_t i) {
    return items[i];
  }

  const T *data() const {
    return items.data();
  }
  T *data() {
    return items.data();
  }

 private:
  std::array<T, N> items{};
  std::size_t count = 0;
};

// Содержательное сравнение (ёмкость не важна).
template <typename T, std::size_t N, std::size_t M>
bool operator==(const FixedArray<T, N> &a, const FixedArray<T, M> &b) {
  if (a.size() != b.size()) {
    return false;
  }
  bool same = true;
  for (std::size_t i = 0; i < a.size(); i++) {
    same = same && a[i] == b[i];
  }
  return same;
}

template <typename T, std::size_t N, std::size_t M>
bool operator!=(const FixedArray<T, N> &a, const FixedArray<T, M> &b) {
  return !(a == b);
}

template <typename T>
class BasicView {
 public:
  constexpr BasicView() = default;
  constexpr BasicView(const T *data, std::size_t size) : items(data), count(size) {
  }
  template <std::size_t N>
  explicit BasicView(const std::array<T, N> &array) : items(array.data()), count(N) {
  }
  template <std::size_t N>
  explicit BasicView(const FixedArray<T, N> &buffer) : items(buffer.data()), count(buffer.size()) {
  }

  BasicView(const BasicView &) = default;
  BasicView &operator=(const BasicView &) = default;
  BasicView(BasicView &&) noexcept = default;
  BasicView &operator=(BasicView &&) noexcept = default;
  ~BasicView() noexcept = default;

  std::size_t size() const {
    return count;
  }
  bool empty() const {
    return count == 0;
  }
  const T &operator[](std::size_t i) const {
    return items[i];
  }
  // Сырой указатель — только для передачи в транспорт (запись в порт).
  const T *data() const {
    return items;
  }

  // Часть [from, from + n). Границы не проверляются.
  BasicView slice(std::size_t from, std::size_t n) const {
    if (items == nullptr) {
      return BasicView();
    }
    return BasicView(&items[from], n);
  }

  // Первое вхождение символа; size() — нет.
  std::size_t find(T value) const {
    std::size_t i = 0;
    bool found = false;
    while (i < count && !found) {
      found = items[i] == value;
      if (!found) {
        i++;
      }
    }
    return i;
  }

  bool operator==(BasicView other) const {
    bool same = count == other.count;
    for (std::size_t i = 0; same && i < count; i++) {
      same = items[i] == other.items[i];
    }
    return same;
  }
  bool operator!=(BasicView other) const {
    return !(*this == other);
  }

 private:
  const T *items = nullptr;
  std::size_t count = 0;
};

// Строка с завершающим нулом как представление (не длиннее limit символов).
template <typename T>
BasicView<T> viewOfCString(const T *text, std::size_t limit) {
  std::size_t n = 0;
  bool ended = false;
  while (n < limit && !ended) {
    ended = text[n] == static_cast<T>('\0');
    if (!ended) {
      n++;
    }
  }
  return BasicView<T>(text, n);
}

using DataView = BasicView<std::uint8_t>;
using TextView = BasicView<char>;

// Байтовый буфер кадра: команда, отмена, ответ (кроме сегментированного SDO).
using Bytes = FixedArray<std::uint8_t, kFrameBytes>;

// Копирование элементов; false — не влезает в приёмник (приёмник не меняется).
template <typename T, std::size_t N>
bool assignView(FixedArray<T, N> &dst, BasicView<T> src) {
  if (src.size() > N) {
    return false;
  }
  dst.clear();
  for (std::size_t i = 0; i < src.size(); i++) {
    dst.push_back(src[i]);
  }
  return true;
}

// Заполнить счётчиком 0, 1, 2, ... (тесты и маски).
template <typename T, std::size_t N>
void fillCounting(FixedArray<T, N> &dst, std::size_t n) {
  dst.clear();
  for (std::size_t i = 0; i < n && !dst.full(); i++) {
    dst.push_back(static_cast<T>(i));
  }
}

}  // namespace cpm

#endif  // CPM_BUFFER_HPP
