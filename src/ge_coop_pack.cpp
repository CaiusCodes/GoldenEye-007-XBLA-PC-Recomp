#include "ge_coop_pack.h"

#include <cstring>

namespace ge::coop {
namespace {

constexpr int kProbBits = 11, kMove = 4;
constexpr uint32_t kTop = 1u << 24;
constexpr size_t kMaxWords = 128;  // words in a record at most
// Zero bytes the writer may have left off the end (Flush): seldom over 5, 22 at
// most in tests. A reader further past the end is reading garbage.
constexpr size_t kMaxPast = 64;

using Prob = uint16_t;
constexpr Prob kHalf = 1 << (kProbBits - 1);

struct Encoder {
  std::vector<uint8_t>& out;
  uint64_t low = 0;
  uint32_t range = 0xFFFFFFFFu;
  uint8_t cache = 0;
  uint64_t cached = 1;

  void Shift() {
    if (uint32_t(low) < 0xFF000000u || (low >> 32) != 0) {
      uint8_t b = cache;
      do {
        out.push_back(uint8_t(b + uint8_t(low >> 32)));
        b = 0xFF;
      } while (--cached != 0);
      cache = uint8_t(low >> 24);
    }
    ++cached;
    low = (low & 0x00FFFFFFu) << 8;
  }
  bool Bit(Prob& p, bool bit) {
    const uint32_t bound = (range >> kProbBits) * p;
    if (!bit) {
      range = bound;
      p = Prob(p + (((1 << kProbBits) - p) >> kMove));
    } else {
      low += bound;
      range -= bound;
      p = Prob(p - (p >> kMove));
    }
    while (range < kTop) {
      range <<= 8;
      Shift();
    }
    return bit;
  }
  void Flush() {
    for (int i = 0; i < 5; ++i) Shift();
    while (!out.empty() && out.back() == 0) out.pop_back();  // the reader takes missing bytes as 0
  }
};

struct Decoder {
  const uint8_t* p;
  const uint8_t* end;
  uint32_t range = 0xFFFFFFFFu, code = 0;
  size_t past = 0;  // bytes read after the end

  uint8_t Next() {
    if (p < end) return *p++;
    ++past;
    return 0;
  }
  Decoder(const uint8_t* data, size_t size) : p(data), end(data + size) {
    for (int i = 0; i < 5; ++i) code = (code << 8) | Next();
  }
  bool Bit(Prob& prob, bool) {
    const uint32_t bound = (range >> kProbBits) * prob;
    bool bit;
    if (code < bound) {
      range = bound;
      prob = Prob(prob + (((1 << kProbBits) - prob) >> kMove));
      bit = false;
    } else {
      code -= bound;
      range -= bound;
      prob = Prob(prob - (prob >> kMove));
      bit = true;
    }
    while (range < kTop) {
      range <<= 8;
      code = (code << 8) | Next();
    }
    return bit;
  }
};

struct Model {
  Prob more, next_key, changed, word[kMaxWords], repeat, which[16], byte[4][256], raw[256];
  Model() {
    Prob* all = reinterpret_cast<Prob*>(this);
    for (size_t i = 0; i < sizeof(Model) / sizeof(Prob); ++i) all[i] = kHalf;
  }
};

template <class Coder>
uint32_t Tree(Coder& c, Prob* probs, int bits, uint32_t value) {
  uint32_t node = 1;
  for (int i = bits - 1; i >= 0; --i) node = node << 1 | uint32_t(c.Bit(probs[node], (value >> i & 1) != 0));
  return node - (1u << bits);
}

uint32_t Word(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}

// The same steps for writing and reading: `now` holds the values to write, or
// takes the ones read.
template <class Coder>
void Record(Coder& c, Model& m, uint8_t* now, const uint8_t* before, size_t size) {
  const size_t words = size / 4;
  if (!c.Bit(m.changed, std::memcmp(now + 8, before + 8, size - 8) != 0)) {
    std::memcpy(now + 8, before + 8, size - 8);
    return;
  }
  uint32_t recent[8] = {};  // the last changed values: a position is in a guard's record several times
  size_t count = 0;
  for (size_t w = 2; w < words; ++w) {
    const uint32_t old = Word(before + 4 * w);
    uint32_t value = Word(now + 4 * w);
    if (!c.Bit(m.word[w], value != old)) {
      std::memcpy(now + 4 * w, &old, 4);
      continue;
    }
    size_t at = 8;
    for (size_t k = 0; k < 8 && k < count; ++k)
      if (recent[k] == value) at = k;
    if (c.Bit(m.repeat, at < 8)) {
      value = recent[Tree(c, m.which, 3, uint32_t(at))];
    } else {
      uint8_t bytes[4], was[4];
      std::memcpy(bytes, &value, 4);
      std::memcpy(was, &old, 4);
      for (int k = 0; k < 4; ++k) bytes[k] = uint8_t(Tree(c, m.byte[k], 8, uint8_t(bytes[k] ^ was[k])) ^ was[k]);
      std::memcpy(&value, bytes, 4);
      recent[count++ % 8] = value;
    }
    std::memcpy(now + 4 * w, &value, 4);
  }
}

// A record's base: the one with its key in the earlier list, else the record
// before it, else nothing.
const uint8_t* Find(const PackList& list, size_t size, const uint8_t* key, size_t hint) {
  if (hint < list.count && std::memcmp(list.data + hint * size, key, 8) == 0) return list.data + hint * size;
  for (size_t i = 0; i < list.count; ++i)
    if (std::memcmp(list.data + i * size, key, 8) == 0) return list.data + i * size;
  return nullptr;
}

template <class Coder>
const uint8_t* KeyAndBase(Coder& c, Model& m, uint8_t* now, const uint8_t* prev, const PackList& before, size_t size,
                          size_t& hint) {
  static constexpr uint8_t kNone[kMaxWords * 4] = {};
  const bool follows = hint < before.count && std::memcmp(before.data + hint * size, now, 8) == 0;
  if (c.Bit(m.next_key, follows)) {
    if (hint >= before.count) return nullptr;  // (reading nonsense)
    std::memcpy(now, before.data + hint * size, 8);
  } else {
    for (int k = 0; k < 8; ++k) now[k] = uint8_t(Tree(c, m.raw, 8, now[k]));
  }
  const uint8_t* base = Find(before, size, now, hint);
  if (base) hint = size_t(base - before.data) / size + 1;
  return base ? base : prev ? prev : kNone;
}

}  // namespace

std::vector<uint8_t> PackLists(const PackList* now, const PackList* before, const size_t* record_size, size_t lists) {
  std::vector<uint8_t> out;
  Encoder c{out};
  for (size_t l = 0; l < lists; ++l) {
    Model m;
    const size_t size = record_size[l];
    size_t hint = 0;
    uint8_t rec[kMaxWords * 4];
    for (size_t i = 0; i < now[l].count; ++i) {
      c.Bit(m.more, true);
      std::memcpy(rec, now[l].data + i * size, size);
      const uint8_t* base =
          KeyAndBase(c, m, rec, i ? now[l].data + (i - 1) * size : nullptr, before[l], size, hint);
      Record(c, m, rec, base, size);
    }
    c.Bit(m.more, false);
  }
  c.Flush();
  return out;
}

bool UnpackLists(const uint8_t* in, size_t size, const PackList* before, const size_t* record_size, size_t lists,
                 size_t max_count, std::vector<uint8_t>* out) {
  Decoder c(in, size);
  for (size_t l = 0; l < lists; ++l) {
    Model m;
    const size_t rs = record_size[l];
    size_t hint = 0, count = 0;
    out[l].clear();
    while (c.Bit(m.more, false)) {
      if (++count > max_count || c.past > kMaxPast) return false;
      uint8_t rec[kMaxWords * 4] = {};
      const uint8_t* prev = count > 1 ? out[l].data() + (count - 2) * rs : nullptr;
      const uint8_t* base = KeyAndBase(c, m, rec, prev, before[l], rs, hint);
      if (base == nullptr) return false;
      Record(c, m, rec, base, rs);
      out[l].insert(out[l].end(), rec, rec + rs);
    }
  }
  return c.past <= kMaxPast;
}

uint32_t PackHash(const uint8_t* data, size_t size, uint32_t hash) {
  for (size_t i = 0; i < size; ++i) hash = (hash ^ data[i]) * 16777619u;
  return hash;
}

}  // namespace ge::coop
