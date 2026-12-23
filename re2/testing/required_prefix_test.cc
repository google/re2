// Copyright 2009 The RE2 Authors.  All Rights Reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

#include "absl/base/macros.h"
#include "absl/strings/string_view.h"
#include "gtest/gtest.h"
#include "re2/prog.h"
#include "re2/regexp.h"

namespace re2 {

struct PrefixTest {
  const char* regexp;
  bool return_value;
  const char* prefix;
  bool foldcase;
  const char* suffix;
};

static PrefixTest tests[] = {
  // Empty cases.
  { "", false },
  { "(?m)^", false },
  { "(?-m)^", false },

  // If the regexp has no ^, there's no required prefix.
  { "abc", false },

  // If the regexp immediately goes into
  // something not a literal match, there's no required prefix.
  { "^a*",  false },
  { "^(abc)", false },

  // Otherwise, it should work.
  { "^abc$", true, "abc", false, "(?-m:$)" },
  { "^abc", true, "abc", false, "" },
  { "^(?i)abc", true, "abc", true, "" },
  { "^abcd*", true, "abc", false, "d*" },
  { "^[Aa][Bb]cd*", true, "ab", true, "cd*" },
  { "^ab[Cc]d*", true, "ab", false, "[Cc]d*" },
  { "^☺abc", true, "☺abc", false, "" },
};

TEST(RequiredPrefix, SimpleTests) {
  for (size_t i = 0; i < ABSL_ARRAYSIZE(tests); i++) {
    const PrefixTest& t = tests[i];
    for (size_t j = 0; j < 2; j++) {
      Regexp::ParseFlags flags = Regexp::LikePerl;
      if (j == 0)
        flags = flags | Regexp::Latin1;
      Regexp* re = Regexp::Parse(t.regexp, flags, NULL);
      ASSERT_TRUE(re != NULL) << " " << t.regexp;

      std::string p;
      bool f;
      Regexp* s;
      ASSERT_EQ(t.return_value, re->RequiredPrefix(&p, &f, &s))
        << " " << t.regexp << " " << (j == 0 ? "latin1" : "utf8")
        << " " << re->Dump();
      if (t.return_value) {
        ASSERT_EQ(p, std::string(t.prefix))
          << " " << t.regexp << " " << (j == 0 ? "latin1" : "utf8");
        ASSERT_EQ(f, t.foldcase)
          << " " << t.regexp << " " << (j == 0 ? "latin1" : "utf8");
        ASSERT_EQ(s->ToString(), std::string(t.suffix))
          << " " << t.regexp << " " << (j == 0 ? "latin1" : "utf8");
        s->Decref();
      }
      re->Decref();
    }
  }
}

static PrefixTest for_accel_tests[] = {
  // Empty cases.
  { "", false },
  { "(?m)^", false },
  { "(?-m)^", false },

  // If the regexp has a ^, there's no required prefix.
  { "^abc", false },

  // If the regexp immediately goes into
  // something not a literal match, there's no required prefix.
  { "a*",  false },

  // Unlike RequiredPrefix(), RequiredPrefixForAccel() can "see through"
  // capturing groups, but doesn't try to glue prefix fragments together.
  { "(a?)def", false },
  { "(ab?)def", true, "a", false },
  { "(abc?)def", true, "ab", false },
  { "(()a)def", false },
  { "((a)b)def", true, "a", false },
  { "((ab)c)def", true, "ab", false },

  // Otherwise, it should work.
  { "abc$", true, "abc", false },
  { "abc", true, "abc", false },
  { "(?i)abc", true, "abc", true },
  { "abcd*", true, "abc", false },
  { "[Aa][Bb]cd*", true, "ab", true },
  { "ab[Cc]d*", true, "ab", false },
  { "☺abc", true, "☺abc", false },
};

TEST(RequiredPrefixForAccel, SimpleTests) {
  for (size_t i = 0; i < ABSL_ARRAYSIZE(for_accel_tests); i++) {
    const PrefixTest& t = for_accel_tests[i];
    for (size_t j = 0; j < 2; j++) {
      Regexp::ParseFlags flags = Regexp::LikePerl;
      if (j == 0)
        flags = flags | Regexp::Latin1;
      Regexp* re = Regexp::Parse(t.regexp, flags, NULL);
      ASSERT_TRUE(re != NULL) << " " << t.regexp;

      std::string p;
      bool f;
      ASSERT_EQ(t.return_value, re->RequiredPrefixForAccel(&p, &f))
        << " " << t.regexp << " " << (j == 0 ? "latin1" : "utf8")
        << " " << re->Dump();
      if (t.return_value) {
        ASSERT_EQ(p, std::string(t.prefix))
          << " " << t.regexp << " " << (j == 0 ? "latin1" : "utf8");
        ASSERT_EQ(f, t.foldcase)
          << " " << t.regexp << " " << (j == 0 ? "latin1" : "utf8");
      }
      re->Decref();
    }
  }
}

TEST(RequiredPrefixForAccel, CaseFoldingForKAndS) {
  Regexp* re;
  std::string p;
  bool f;

  // With Latin-1 encoding, `(?i)` prefixes can include 'k' and 's'.
  re = Regexp::Parse("(?i)KLM", Regexp::LikePerl|Regexp::Latin1, NULL);
  ASSERT_TRUE(re != NULL);
  ASSERT_TRUE(re->RequiredPrefixForAccel(&p, &f));
  ASSERT_EQ(p, "klm");
  ASSERT_EQ(f, true);
  re->Decref();

  re = Regexp::Parse("(?i)STU", Regexp::LikePerl|Regexp::Latin1, NULL);
  ASSERT_TRUE(re != NULL);
  ASSERT_TRUE(re->RequiredPrefixForAccel(&p, &f));
  ASSERT_EQ(p, "stu");
  ASSERT_EQ(f, true);
  re->Decref();

  // With UTF-8 encoding, `(?i)` prefixes can't include 'k' and 's'.
  // This is because they match U+212A and U+017F, respectively, and
  // so the parser ends up emitting character classes, not literals.
  re = Regexp::Parse("(?i)KLM", Regexp::LikePerl, NULL);
  ASSERT_TRUE(re != NULL);
  ASSERT_FALSE(re->RequiredPrefixForAccel(&p, &f));
  re->Decref();

  re = Regexp::Parse("(?i)STU", Regexp::LikePerl, NULL);
  ASSERT_TRUE(re != NULL);
  ASSERT_FALSE(re->RequiredPrefixForAccel(&p, &f));
  re->Decref();
}

static const char* prefix_accel_tests[] = {
    "aababc\\d+",
    "(?i)AABABC\\d+",
};

TEST(PrefixAccel, SimpleTests) {
  for (size_t i = 0; i < ABSL_ARRAYSIZE(prefix_accel_tests); i++) {
    const char* pattern = prefix_accel_tests[i];
    Regexp* re = Regexp::Parse(pattern, Regexp::LikePerl, NULL);
    ASSERT_TRUE(re != NULL);
    Prog* prog = re->CompileToProg(0);
    ASSERT_TRUE(prog != NULL);
    ASSERT_TRUE(prog->can_prefix_accel());
    for (int j = 0; j < 100; j++) {
      std::string text(j, 'a');
      const char* p = reinterpret_cast<const char*>(
          prog->PrefixAccel(text.data(), text.size()));
      EXPECT_TRUE(p == NULL);
      text.append("aababc");
      for (int k = 0; k < 100; k++) {
        text.append(k, 'a');
        p = reinterpret_cast<const char*>(
            prog->PrefixAccel(text.data(), text.size()));
        EXPECT_EQ(j, p - text.data());
      }
    }
    delete prog;
    re->Decref();
  }
}

TEST(PrefixAccel, EmptyAndReconfigure) {
  Prog prog;
  EXPECT_FALSE(prog.can_prefix_accel());

  // Heap-allocated empty string must not trigger OOB read via prefix.back().
  std::string empty_heap(64, 'x');
  empty_heap.clear();
  prog.ConfigurePrefixAccel(empty_heap, false);
  EXPECT_FALSE(prog.can_prefix_accel());

  prog.ConfigurePrefixAccel(empty_heap, true);
  EXPECT_FALSE(prog.can_prefix_accel());

  // Reconfiguring foldcase and non-foldcase prefixes must not leak ShiftDFA.
  prog.ConfigurePrefixAccel("abc", true);
  ASSERT_TRUE(prog.can_prefix_accel());
  std::string haystack = "zzABCzz";
  const char* hit = reinterpret_cast<const char*>(
      prog.PrefixAccel(haystack.data(), haystack.size()));
  ASSERT_NE(hit, nullptr);
  EXPECT_EQ(hit - haystack.data(), 2);

  prog.ConfigurePrefixAccel("def", true);
  ASSERT_TRUE(prog.can_prefix_accel());
  EXPECT_EQ(prog.PrefixAccel(haystack.data(), haystack.size()), nullptr);
  std::string haystack2 = "xxDeFyy";
  hit = reinterpret_cast<const char*>(
      prog.PrefixAccel(haystack2.data(), haystack2.size()));
  ASSERT_NE(hit, nullptr);
  EXPECT_EQ(hit - haystack2.data(), 2);

  prog.ConfigurePrefixAccel("xy", false);
  ASSERT_TRUE(prog.can_prefix_accel());
  std::string haystack3 = "0123456789012345678901234567890123xy";
  hit = reinterpret_cast<const char*>(
      prog.PrefixAccel(haystack3.data(), haystack3.size()));
  ASSERT_NE(hit, nullptr);
  EXPECT_EQ(hit - haystack3.data(), 34);

  prog.ConfigurePrefixAccel("", false);
  EXPECT_FALSE(prog.can_prefix_accel());
}

TEST(PrefixAccel, ShiftDFAUppercaseAndNullEmptyInput) {
  // Single-byte non-foldcase prefix must not invoke memchr(nullptr, ..., 0).
  Prog single;
  single.ConfigurePrefixAccel("a", false);
  ASSERT_TRUE(single.can_prefix_accel());
  EXPECT_EQ(single.PrefixAccel(nullptr, 0), nullptr);
  std::string one = "ba";
  const char* hit = reinterpret_cast<const char*>(
      single.PrefixAccel(one.data(), one.size()));
  ASSERT_NE(hit, nullptr);
  EXPECT_EQ(hit - one.data(), 1);

  // Mixed-case prefixes must normalize ASCII letters before building ShiftDFA.
  struct Case {
    const char* prefix;
    const char* text;
    ptrdiff_t expected_offset;
  };
  static const Case kCases[] = {
      {"Ab", "ab", 0},
      {"Ab", "AB", 0},
      {"baA", "baa", 0},
      {"baA", "baA", 0},
      {"baA", "BAA", 0},
      {"baA", "zzbaab", 2},
      {"aaA", "aaa", 0},
      {"aaA", "aaA", 0},
      {"aaA", "AAA", 0},
      {"aaA", "012345678aaAx", 9},
      {"AbCdEfGhIjK", "0123456789abcdefghiZZ", 10},
  };
  for (const Case& tc : kCases) {
    Prog prog;
    prog.ConfigurePrefixAccel(tc.prefix, true);
    ASSERT_TRUE(prog.can_prefix_accel());
    absl::string_view sv(tc.text);
    EXPECT_EQ(prog.PrefixAccel(nullptr, 0), nullptr);
    const char* p = reinterpret_cast<const char*>(
        prog.PrefixAccel(sv.data(), sv.size()));
    ASSERT_NE(p, nullptr) << "prefix=" << tc.prefix << " text=" << tc.text;
    EXPECT_EQ(p - sv.data(), tc.expected_offset)
        << "prefix=" << tc.prefix << " text=" << tc.text;
  }

  // FrontAndBack across 32-byte AVX2 boundary, false-positive fronts, and
  // high-bit UTF-8 bytes.
  Prog fb;
  fb.ConfigurePrefixAccel("\xE2\x98\xBAz", false);
  ASSERT_TRUE(fb.can_prefix_accel());
  EXPECT_EQ(fb.PrefixAccel(nullptr, 0), nullptr);
  for (size_t pad = 0; pad < 80; ++pad) {
    std::string text(pad, '\xE2');
    text.append("\xE2\x98\xBAz");
    const char* p = reinterpret_cast<const char*>(
        fb.PrefixAccel(text.data(), text.size()));
    ASSERT_NE(p, nullptr);
    EXPECT_EQ(static_cast<size_t>(p - text.data()), pad);
  }
}

TEST(ProgHardening, EmptyProgInitNopInstShiftAndEmptyFlags) {
  Prog empty;
  EXPECT_EQ(empty.Dump(), "");
  EXPECT_EQ(empty.DumpUnanchored(), "");
  empty.Optimize();
  empty.Flatten();
  EXPECT_EQ(empty.size(), 0);
  EXPECT_EQ(empty.bit_state_text_max_size(), size_t{0});
  EXPECT_EQ(empty.inst_count(kInstMatch), 0);
  EXPECT_EQ(empty.DumpByteMap(), "[00-ff] -> 0\n");

  // InitNop must preserve its out parameter.
  Prog::Inst nop{};
  nop.InitNop(42);
  EXPECT_EQ(nop.opcode(), kInstNop);
  EXPECT_EQ(nop.out(), 42);

  // Bit-packing up to kMaxInst (and high-bit uint32_t) must not trigger
  // signed left-shift UB.
  Prog::Inst max_alt{};
  max_alt.InitAlt(static_cast<uint32_t>(Prog::Inst::kMaxInst), 7);
  EXPECT_EQ(max_alt.opcode(), kInstAlt);
  EXPECT_EQ(max_alt.out(), int{Prog::Inst::kMaxInst});
  EXPECT_EQ(max_alt.out1(), 7);

  Prog::Inst high_bit{};
  high_bit.InitAlt(uint32_t{0x80000000u}, 0);
  EXPECT_EQ(high_bit.opcode(), kInstAlt);
  EXPECT_EQ(high_bit.out(), 0);

  // EmptyFlags and EndPtr on null/empty/non-empty string_views.
  absl::string_view null_sv;
  EXPECT_EQ(EndPtr(null_sv), nullptr);
  EXPECT_EQ(Prog::EmptyFlags(null_sv, nullptr),
            static_cast<uint32_t>(kEmptyBeginText | kEmptyBeginLine |
                                  kEmptyEndText | kEmptyEndLine |
                                  kEmptyNonWordBoundary));

  std::string text = "a\nb";
  absl::string_view sv(text);
  EXPECT_EQ(EndPtr(sv), text.data() + text.size());
  EXPECT_EQ(Prog::EmptyFlags(sv, sv.data()),
            static_cast<uint32_t>(kEmptyBeginText | kEmptyBeginLine |
                                  kEmptyWordBoundary));
  EXPECT_EQ(Prog::EmptyFlags(sv, sv.data() + 1),
            static_cast<uint32_t>(kEmptyEndLine | kEmptyWordBoundary));
  EXPECT_EQ(Prog::EmptyFlags(sv, sv.data() + 2),
            static_cast<uint32_t>(kEmptyBeginLine | kEmptyWordBoundary));
  EXPECT_EQ(Prog::EmptyFlags(sv, EndPtr(sv)),
            static_cast<uint32_t>(kEmptyEndText | kEmptyEndLine |
                                  kEmptyWordBoundary));

#ifdef NDEBUG
  // Release-mode defensive guards when ABSL_DCHECK is compiled out.
  std::string buf(16, '\0');
  EXPECT_EQ(empty.PrefixAccel(buf.data(), buf.size()), nullptr);
  EXPECT_EQ(empty.PrefixAccel_FrontAndBack(buf.data(), buf.size()), nullptr);
  EXPECT_EQ(empty.inst_count(kNumInst), 0);
  EXPECT_EQ(Prog::EmptyFlags(sv, nullptr),
            static_cast<uint32_t>(kEmptyNonWordBoundary));
  EXPECT_EQ(Prog::EmptyFlags(sv, text.data() + text.size() + 1),
            static_cast<uint32_t>(kEmptyNonWordBoundary));

  std::vector<Prog::Inst> insts(2);
  empty.ComputeHints(&insts, 0, 100);
  empty.ComputeHints(&insts, -1, 1);
  empty.ComputeHints(nullptr, 0, 0);
#endif
}

TEST(ProgHardening, BitStateTextMaxSizeNoUnderflow) {
  // Exceeding kBitStateBitmapMaxSize (256 * 1024) lists must saturate
  // bit_state_text_max_size_ to 0 rather than underflowing to SIZE_MAX.
  std::string pattern(270000, 'a');
  Regexp* re = Regexp::Parse(pattern, Regexp::LikePerl, NULL);
  ASSERT_NE(re, nullptr);
  Prog* prog = re->CompileToProg(int64_t{128} << 20);
  ASSERT_NE(prog, nullptr);
  EXPECT_GT(prog->list_count(), 256 * 1024);
  EXPECT_FALSE(prog->CanBitState());
  EXPECT_EQ(prog->bit_state_text_max_size(), size_t{0});
  delete prog;
  re->Decref();
}

}  // namespace re2
