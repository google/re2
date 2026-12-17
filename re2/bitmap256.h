// Copyright 2016 The RE2 Authors.  All Rights Reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

#ifndef RE2_BITMAP256_H_
#define RE2_BITMAP256_H_

#include <stddef.h>
#include <stdint.h>

#include <array>

#include "absl/log/absl_check.h"
#include "absl/log/absl_log.h"

#ifdef _MSC_VER
#include <intrin.h>
#endif

namespace re2 {

class Bitmap256 {
 public:
  Bitmap256() {
    Clear();
  }

  // Clears all of the bits.
  void Clear() {
    words_.fill(0);
  }

  // Tests the bit with index c.
  bool Test(int c) const {
    ABSL_DCHECK_GE(c, 0);
    ABSL_DCHECK_LE(c, 255);
    if (static_cast<unsigned int>(c) >= 256)
      return false;

    size_t word = static_cast<size_t>(c) / 64;
    unsigned int bit = static_cast<unsigned int>(c) % 64;
    return (words_[word] & (uint64_t{1} << bit)) != 0;
  }

  // Sets the bit with index c.
  void Set(int c) {
    ABSL_DCHECK_GE(c, 0);
    ABSL_DCHECK_LE(c, 255);
    if (static_cast<unsigned int>(c) >= 256)
      return;

    size_t word = static_cast<size_t>(c) / 64;
    unsigned int bit = static_cast<unsigned int>(c) % 64;
    words_[word] |= uint64_t{1} << bit;
  }

  // Finds the next non-zero bit with index >= c.
  // Returns -1 if no such bit exists.
  int FindNextSetBit(int c) const;

 private:
  // Finds the least significant non-zero bit in n.
  static int FindLSBSet(uint64_t n) {
    ABSL_DCHECK_NE(n, uint64_t{0});
#if defined(__GNUC__)
    return __builtin_ctzll(n);
#elif defined(_MSC_VER) && defined(_M_X64)
    unsigned long c;
    _BitScanForward64(&c, n);
    return static_cast<int>(c);
#elif defined(_MSC_VER) && defined(_M_IX86)
    unsigned long c;
    if (static_cast<uint32_t>(n) != 0) {
      _BitScanForward(&c, static_cast<uint32_t>(n));
      return static_cast<int>(c);
    } else {
      _BitScanForward(&c, static_cast<uint32_t>(n >> 32));
      return static_cast<int>(c) + 32;
    }
#else
    int c = 63;
    for (int shift = 1 << 5; shift != 0; shift >>= 1) {
      uint64_t word = n << shift;
      if (word != 0) {
        n = word;
        c -= shift;
      }
    }
    return c;
#endif
  }

  std::array<uint64_t, 4> words_;
};

}  // namespace re2

#endif  // RE2_BITMAP256_H_
