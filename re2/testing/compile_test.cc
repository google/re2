// Copyright 2007 The RE2 Authors.  All Rights Reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

// Test prog.cc, compile.cc

#include <limits.h>
#include <stddef.h>

#include <string>
#include <utility>
#include <vector>

#include "absl/base/macros.h"
#include "absl/log/absl_log.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "gtest/gtest.h"
#include "re2/bitmap256.h"
#include "re2/prog.h"
#include "re2/regexp.h"
#include "re2/sparse_array.h"
#include "re2/sparse_set.h"

namespace re2 {

// Simple input/output tests checking that
// the regexp compiles to the expected code.
// These are just to sanity check the basic implementation.
// The real confidence tests happen by testing the NFA/DFA
// that run the compiled code.

struct Test {
  const char* regexp;
  const char* code;
};

static Test tests[] = {
  { "a",
    "3. byte [61-61] 0 -> 4\n"
    "4. match! 0\n" },
  { "ab",
    "3. byte [61-61] 0 -> 4\n"
    "4. byte [62-62] 0 -> 5\n"
    "5. match! 0\n" },
  { "a|c",
    "3+ byte [61-61] 0 -> 5\n"
    "4. byte [63-63] 0 -> 5\n"
    "5. match! 0\n" },
  { "a|b",
    "3. byte [61-62] 0 -> 4\n"
    "4. match! 0\n" },
  { "[ab]",
    "3. byte [61-62] 0 -> 4\n"
    "4. match! 0\n" },
  { "a+",
    "3. byte [61-61] 0 -> 4\n"
    "4+ nop -> 3\n"
    "5. match! 0\n" },
  { "a+?",
    "3. byte [61-61] 0 -> 4\n"
    "4+ match! 0\n"
    "5. nop -> 3\n" },
  { "a*",
    "3+ byte [61-61] 1 -> 3\n"
    "4. match! 0\n" },
  { "a*?",
    "3+ match! 0\n"
    "4. byte [61-61] 0 -> 3\n" },
  { "a?",
    "3+ byte [61-61] 1 -> 5\n"
    "4. nop -> 5\n"
    "5. match! 0\n" },
  { "a??",
    "3+ nop -> 5\n"
    "4. byte [61-61] 0 -> 5\n"
    "5. match! 0\n" },
  { "a{4}",
    "3. byte [61-61] 0 -> 4\n"
    "4. byte [61-61] 0 -> 5\n"
    "5. byte [61-61] 0 -> 6\n"
    "6. byte [61-61] 0 -> 7\n"
    "7. match! 0\n" },
  { "(a)",
    "3. capture 2 -> 4\n"
    "4. byte [61-61] 0 -> 5\n"
    "5. capture 3 -> 6\n"
    "6. match! 0\n" },
  { "(?:a)",
    "3. byte [61-61] 0 -> 4\n"
    "4. match! 0\n" },
  { "",
    "3. match! 0\n" },
  { ".",
    "3+ byte [00-09] 0 -> 5\n"
    "4. byte [0b-ff] 0 -> 5\n"
    "5. match! 0\n" },
  { "[^ab]",
    "3+ byte [00-09] 0 -> 6\n"
    "4+ byte [0b-60] 0 -> 6\n"
    "5. byte [63-ff] 0 -> 6\n"
    "6. match! 0\n" },
  { "[Aa]",
    "3. byte/i [61-61] 0 -> 4\n"
    "4. match! 0\n" },
  { "\\C+",
    "3. byte [00-ff] 0 -> 4\n"
    "4+ altmatch -> 5 | 6\n"
    "5+ nop -> 3\n"
    "6. match! 0\n" },
  { "\\C*",
    "3+ altmatch -> 4 | 5\n"
    "4+ byte [00-ff] 1 -> 3\n"
    "5. match! 0\n" },
  { "\\C?",
    "3+ byte [00-ff] 1 -> 5\n"
    "4. nop -> 5\n"
    "5. match! 0\n" },
  // Issue 20992936
  { "[[-`]",
    "3. byte [5b-60] 0 -> 4\n"
    "4. match! 0\n" },
  // Issue 310
  { "(?:|a)*",
    "3+ nop -> 7\n"
    "4. nop -> 9\n"
    "5+ nop -> 7\n"
    "6. nop -> 9\n"
    "7+ nop -> 5\n"
    "8. byte [61-61] 0 -> 5\n"
    "9. match! 0\n" },
  { "(?:|a)+",
    "3+ nop -> 5\n"
    "4. byte [61-61] 0 -> 5\n"
    "5+ nop -> 3\n"
    "6. match! 0\n" },
};

TEST(TestRegexpCompileToProg, Simple) {
  int failed = 0;
  for (size_t i = 0; i < ABSL_ARRAYSIZE(tests); i++) {
    const re2::Test& t = tests[i];
    Regexp* re = Regexp::Parse(t.regexp, Regexp::PerlX|Regexp::Latin1, NULL);
    if (re == NULL) {
      ABSL_LOG(ERROR) << "Cannot parse: " << t.regexp;
      failed++;
      continue;
    }
    Prog* prog = re->CompileToProg(0);
    if (prog == NULL) {
      ABSL_LOG(ERROR) << "Cannot compile: " << t.regexp;
      re->Decref();
      failed++;
      continue;
    }
    ASSERT_TRUE(re->CompileToProg(1) == NULL);
    std::string s = prog->Dump();
    if (s != t.code) {
      ABSL_LOG(ERROR) << "Incorrect compiled code for: " << t.regexp;
      ABSL_LOG(ERROR) << "Want:\n" << t.code;
      ABSL_LOG(ERROR) << "Got:\n" << s;
      failed++;
    }
    delete prog;
    re->Decref();
  }
  EXPECT_EQ(failed, 0);
}

static void DumpByteMap(absl::string_view pattern, Regexp::ParseFlags flags,
                        std::string* bytemap) {
  Regexp* re = Regexp::Parse(pattern, flags, NULL);
  EXPECT_TRUE(re != NULL);

  {
    Prog* prog = re->CompileToProg(0);
    EXPECT_TRUE(prog != NULL);
    *bytemap = prog->DumpByteMap();
    delete prog;
  }

  {
    Prog* prog = re->CompileToReverseProg(0);
    EXPECT_TRUE(prog != NULL);
    EXPECT_EQ(*bytemap, prog->DumpByteMap());
    delete prog;
  }

  re->Decref();
}

TEST(TestCompile, Latin1Ranges) {
  // The distinct byte ranges involved in the Latin-1 dot ([^\n]).

  std::string bytemap;

  DumpByteMap(".", Regexp::PerlX|Regexp::Latin1, &bytemap);
  EXPECT_EQ("[00-09] -> 0\n"
            "[0a-0a] -> 1\n"
            "[0b-ff] -> 0\n",
            bytemap);
}

TEST(TestCompile, OtherByteMapTests) {
  std::string bytemap;

  // Test that "absent" ranges are mapped to the same byte class.
  DumpByteMap("[0-9A-Fa-f]+", Regexp::PerlX|Regexp::Latin1, &bytemap);
  EXPECT_EQ("[00-2f] -> 0\n"
            "[30-39] -> 1\n"
            "[3a-40] -> 0\n"
            "[41-46] -> 1\n"
            "[47-60] -> 0\n"
            "[61-66] -> 1\n"
            "[67-ff] -> 0\n",
            bytemap);

  // Test the byte classes for \b.
  DumpByteMap("\\b", Regexp::LikePerl|Regexp::Latin1, &bytemap);
  EXPECT_EQ("[00-2f] -> 0\n"
            "[30-39] -> 1\n"
            "[3a-40] -> 0\n"
            "[41-5a] -> 1\n"
            "[5b-5e] -> 0\n"
            "[5f-5f] -> 1\n"
            "[60-60] -> 0\n"
            "[61-7a] -> 1\n"
            "[7b-ff] -> 0\n",
            bytemap);

  // Bug in the ASCII case-folding optimization created too many byte classes.
  DumpByteMap("[^_]", Regexp::LikePerl|Regexp::Latin1, &bytemap);
  EXPECT_EQ("[00-5e] -> 0\n"
            "[5f-5f] -> 1\n"
            "[60-ff] -> 0\n",
            bytemap);
}

TEST(TestCompile, UTF8Ranges) {
  // The distinct byte ranges involved in the UTF-8 dot ([^\n]).
  // Once, erroneously split between 0x3f and 0x40 because it is
  // a 6-bit boundary.

  std::string bytemap;

  DumpByteMap(".", Regexp::PerlX, &bytemap);
  EXPECT_EQ("[00-09] -> 0\n"
            "[0a-0a] -> 1\n"
            "[0b-7f] -> 0\n"
            "[80-bf] -> 2\n"
            "[c0-c1] -> 1\n"
            "[c2-df] -> 3\n"
            "[e0-ef] -> 4\n"
            "[f0-f4] -> 5\n"
            "[f5-ff] -> 1\n",
            bytemap);
}

TEST(TestCompile, InsufficientMemory) {
  Regexp* re = Regexp::Parse(
      "^(?P<name1>[^\\s]+)\\s+(?P<name2>[^\\s]+)\\s+(?P<name3>.+)$",
      Regexp::LikePerl, NULL);
  EXPECT_TRUE(re != NULL);
  Prog* prog = re->CompileToProg(850);
  // If the memory budget has been exhausted, compilation should fail
  // and return NULL instead of trying to do anything with NoMatch().
  EXPECT_TRUE(prog == NULL);
  re->Decref();
}

static void Dump(absl::string_view pattern, Regexp::ParseFlags flags,
                 std::string* forward, std::string* reverse) {
  Regexp* re = Regexp::Parse(pattern, flags, NULL);
  EXPECT_TRUE(re != NULL);

  if (forward != NULL) {
    Prog* prog = re->CompileToProg(0);
    EXPECT_TRUE(prog != NULL);
    *forward = prog->Dump();
    delete prog;
  }

  if (reverse != NULL) {
    Prog* prog = re->CompileToReverseProg(0);
    EXPECT_TRUE(prog != NULL);
    *reverse = prog->Dump();
    delete prog;
  }

  re->Decref();
}

TEST(TestCompile, Bug26705922) {
  // Bug in the compiler caused inefficient bytecode to be generated for Unicode
  // groups: common suffixes were cached, but common prefixes were not factored.

  std::string forward, reverse;

  Dump("[\\x{10000}\\x{10010}]", Regexp::LikePerl, &forward, &reverse);
  EXPECT_EQ("3. byte [f0-f0] 0 -> 4\n"
            "4. byte [90-90] 0 -> 5\n"
            "5. byte [80-80] 0 -> 6\n"
            "6+ byte [80-80] 0 -> 8\n"
            "7. byte [90-90] 0 -> 8\n"
            "8. match! 0\n",
            forward);
  EXPECT_EQ("3+ byte [80-80] 0 -> 5\n"
            "4. byte [90-90] 0 -> 5\n"
            "5. byte [80-80] 0 -> 6\n"
            "6. byte [90-90] 0 -> 7\n"
            "7. byte [f0-f0] 0 -> 8\n"
            "8. match! 0\n",
            reverse);

  Dump("[\\x{8000}-\\x{10FFF}]", Regexp::LikePerl, &forward, &reverse);
  EXPECT_EQ("3+ byte [e8-ef] 0 -> 5\n"
            "4. byte [f0-f0] 0 -> 8\n"
            "5. byte [80-bf] 0 -> 6\n"
            "6. byte [80-bf] 0 -> 7\n"
            "7. match! 0\n"
            "8. byte [90-90] 0 -> 5\n",
            forward);
  EXPECT_EQ("3. byte [80-bf] 0 -> 4\n"
            "4. byte [80-bf] 0 -> 5\n"
            "5+ byte [e8-ef] 0 -> 7\n"
            "6. byte [90-90] 0 -> 8\n"
            "7. match! 0\n"
            "8. byte [f0-f0] 0 -> 7\n",
            reverse);

  Dump("[\\x{80}-\\x{10FFFF}]", Regexp::LikePerl, &forward, &reverse);
  EXPECT_EQ("3+ byte [c2-df] 0 -> 6\n"
            "4+ byte [e0-ef] 0 -> 8\n"
            "5. byte [f0-f4] 0 -> 9\n"
            "6. byte [80-bf] 0 -> 7\n"
            "7. match! 0\n"
            "8. byte [80-bf] 0 -> 6\n"
            "9. byte [80-bf] 0 -> 8\n",
            forward);
  EXPECT_EQ("3. byte [80-bf] 0 -> 4\n"
            "4+ byte [c2-df] 0 -> 6\n"
            "5. byte [80-bf] 0 -> 7\n"
            "6. match! 0\n"
            "7+ byte [e0-ef] 0 -> 6\n"
            "8. byte [80-bf] 0 -> 9\n"
            "9. byte [f0-f4] 0 -> 6\n",
            reverse);
}

TEST(TestCompile, Bug35237384) {
  // Bug in the compiler caused inefficient bytecode to be generated for
  // nested nullable subexpressions.

  std::string forward;

  Dump("a**{3,}", Regexp::Latin1|Regexp::NeverCapture, &forward, NULL);
  EXPECT_EQ("3+ byte [61-61] 1 -> 3\n"
            "4. nop -> 5\n"
            "5+ byte [61-61] 1 -> 5\n"
            "6. nop -> 7\n"
            "7+ byte [61-61] 1 -> 7\n"
            "8. match! 0\n",
            forward);

  Dump("(a*|b*)*{3,}", Regexp::Latin1|Regexp::NeverCapture, &forward, NULL);
  EXPECT_EQ("3+ nop -> 28\n"
            "4. nop -> 30\n"
            "5+ byte [61-61] 1 -> 5\n"
            "6. nop -> 32\n"
            "7+ byte [61-61] 1 -> 7\n"
            "8. nop -> 26\n"
            "9+ byte [61-61] 1 -> 9\n"
            "10. nop -> 20\n"
            "11+ byte [62-62] 1 -> 11\n"
            "12. nop -> 20\n"
            "13+ byte [62-62] 1 -> 13\n"
            "14. nop -> 26\n"
            "15+ byte [62-62] 1 -> 15\n"
            "16. nop -> 32\n"
            "17+ nop -> 9\n"
            "18. nop -> 11\n"
            "19. match! 0\n"
            "20+ nop -> 17\n"
            "21. nop -> 19\n"
            "22+ nop -> 7\n"
            "23. nop -> 13\n"
            "24+ nop -> 17\n"
            "25. nop -> 19\n"
            "26+ nop -> 22\n"
            "27. nop -> 24\n"
            "28+ nop -> 5\n"
            "29. nop -> 15\n"
            "30+ nop -> 22\n"
            "31. nop -> 24\n"
            "32+ nop -> 28\n"
            "33. nop -> 30\n",
      forward);

  Dump("((|S.+)+|(|S.+)+|){2}", Regexp::Latin1|Regexp::NeverCapture, &forward, NULL);
  EXPECT_EQ("3+ nop -> 36\n"
            "4+ nop -> 31\n"
            "5. nop -> 33\n"
            "6+ byte [00-09] 0 -> 8\n"
            "7. byte [0b-ff] 0 -> 8\n"
            "8+ nop -> 6\n"
            "9+ nop -> 29\n"
            "10. nop -> 28\n"
            "11+ byte [00-09] 0 -> 13\n"
            "12. byte [0b-ff] 0 -> 13\n"
            "13+ nop -> 11\n"
            "14+ nop -> 26\n"
            "15. nop -> 28\n"
            "16+ byte [00-09] 0 -> 18\n"
            "17. byte [0b-ff] 0 -> 18\n"
            "18+ nop -> 16\n"
            "19+ nop -> 36\n"
            "20. nop -> 33\n"
            "21+ byte [00-09] 0 -> 23\n"
            "22. byte [0b-ff] 0 -> 23\n"
            "23+ nop -> 21\n"
            "24+ nop -> 31\n"
            "25. nop -> 33\n"
            "26+ nop -> 28\n"
            "27. byte [53-53] 0 -> 11\n"
            "28. match! 0\n"
            "29+ nop -> 28\n"
            "30. byte [53-53] 0 -> 6\n"
            "31+ nop -> 33\n"
            "32. byte [53-53] 0 -> 21\n"
            "33+ nop -> 29\n"
            "34+ nop -> 26\n"
            "35. nop -> 28\n"
            "36+ nop -> 33\n"
            "37. byte [53-53] 0 -> 16\n",
      forward);
}

TEST(SparseArrayTest, SelfCopyAndSelfMoveAssignment) {
  SparseArray<int> a(8);
  a.set(1, 111);
  a.set(3, 333);
  a.set(7, 777);

  // Self-copy-assignment must preserve all entries without freeing buffers
  // before copying or reading uninitialized memory.
  SparseArray<int>& a_ref = a;
  a = a_ref;
  ASSERT_EQ(a.size(), 3);
  EXPECT_EQ(a.max_size(), 8);
  ASSERT_TRUE(a.has_index(1));
  ASSERT_TRUE(a.has_index(3));
  ASSERT_TRUE(a.has_index(7));
  EXPECT_EQ(a.get_existing(1), 111);
  EXPECT_EQ(a.get_existing(3), 333);
  EXPECT_EQ(a.get_existing(7), 777);

  std::vector<int> indices;
  for (const auto& kv : a.span())
    indices.push_back(kv.index());
  EXPECT_EQ(indices, (std::vector<int>{1, 3, 7}));

  // Self-move-assignment must not wipe size_ or data.
  a = std::move(a_ref);
  ASSERT_EQ(a.size(), 3);
  EXPECT_EQ(a.max_size(), 8);
  ASSERT_TRUE(a.has_index(1));
  ASSERT_TRUE(a.has_index(3));
  ASSERT_TRUE(a.has_index(7));
  EXPECT_EQ(a.get_existing(1), 111);
  EXPECT_EQ(a.get_existing(3), 333);
  EXPECT_EQ(a.get_existing(7), 777);

  // Copy construction and copy assignment from populated and empty arrays.
  SparseArray<int> copy(a);
  ASSERT_EQ(copy.size(), 3);
  EXPECT_EQ(copy.get_existing(3), 333);

  SparseArray<int> empty_src;
  SparseArray<int> empty_copy(empty_src);
  EXPECT_EQ(empty_copy.size(), 0);
  EXPECT_EQ(empty_copy.max_size(), 0);
  EXPECT_TRUE(empty_copy.span().empty());

  copy = empty_src;
  EXPECT_EQ(copy.size(), 0);
  EXPECT_EQ(copy.max_size(), 0);
  EXPECT_TRUE(copy.span().empty());

  // Move assignment empties source and preserves destination.
  SparseArray<int> moved;
  moved = std::move(a);
  EXPECT_EQ(a.size(), 0);
  EXPECT_EQ(a.max_size(), 0);
  EXPECT_TRUE(a.span().empty());
  ASSERT_EQ(moved.size(), 3);
  EXPECT_EQ(moved.get_existing(7), 777);

  // Copying/resizing SparseArray<bool> must only read live dense_ slots.
  SparseArray<bool> flags(16);
  flags.set(2, true);
  flags.set(5, false);
  SparseArray<bool> flags_copy(flags);
  ASSERT_EQ(flags_copy.size(), 2);
  EXPECT_TRUE(flags_copy.get_existing(2));
  EXPECT_FALSE(flags_copy.get_existing(5));
  flags_copy.resize(32);
  ASSERT_EQ(flags_copy.size(), 2);
  EXPECT_TRUE(flags_copy.get_existing(2));
  EXPECT_FALSE(flags_copy.get_existing(5));
}

TEST(SparseArrayTest, NegativeAndZeroSizes) {
  SparseArray<int> neg(-1);
  EXPECT_EQ(neg.size(), 0);
  EXPECT_EQ(neg.max_size(), 0);
  EXPECT_TRUE(neg.empty());
  EXPECT_EQ(neg.begin(), neg.end());
  EXPECT_TRUE(neg.span().empty());

  SparseArray<int> neg_min(INT_MIN);
  EXPECT_EQ(neg_min.size(), 0);
  EXPECT_EQ(neg_min.max_size(), 0);
  EXPECT_TRUE(neg_min.span().empty());

  SparseArray<int> zero(0);
  EXPECT_EQ(zero.size(), 0);
  EXPECT_EQ(zero.max_size(), 0);
  EXPECT_TRUE(zero.span().empty());

  // Negative resize on an empty array must not produce negative size_.
  zero.resize(-1);
  zero.resize(INT_MIN);
  EXPECT_EQ(zero.size(), 0);
  EXPECT_EQ(zero.max_size(), 0);
  zero.resize(8);
  zero.set(0, 10);
  zero.set(2, 20);
  zero.set(5, 50);
  ASSERT_EQ(zero.size(), 3);

  // Negative resize on a populated array clears it safely while maintaining
  // 0 <= size_ <= max_size().
  zero.resize(-1);
  EXPECT_EQ(zero.size(), 0);
  EXPECT_TRUE(zero.empty());
  EXPECT_TRUE(zero.span().empty());
  for (int i = 0; i < zero.max_size(); ++i)
    EXPECT_FALSE(zero.has_index(i));

  zero.set(1, 99);
  zero.set(6, 66);
  ASSERT_EQ(zero.size(), 2);
  EXPECT_EQ(zero.get_existing(1), 99);
  EXPECT_EQ(zero.get_existing(6), 66);

  // Truncate and then grow; only live entries survive.
  zero.resize(1);
  ASSERT_EQ(zero.size(), 1);
  EXPECT_TRUE(zero.has_index(1));
  EXPECT_FALSE(zero.has_index(6));

  zero.resize(16);
  ASSERT_EQ(zero.size(), 1);
  EXPECT_EQ(zero.max_size(), 16);
  EXPECT_TRUE(zero.has_index(1));
  EXPECT_EQ(zero.get_existing(1), 99);
  zero.set(15, 150);
  ASSERT_EQ(zero.size(), 2);
  EXPECT_EQ(zero.get_existing(15), 150);

#if defined(NDEBUG)
  // Release-mode capacity guard against duplicate set_new when full and
  // subsequent set() on an absent index after duplicate set_new fills dense_.
  SparseArray<int> small(2);
  small.set_new(0, 10);
  small.set_new(1, 20);
  small.set_new(0, 30);
  EXPECT_EQ(small.size(), 2);
  EXPECT_EQ(small.get_existing(0), 10);
  EXPECT_EQ(small.get_existing(1), 20);

  SparseArray<int> dup(2);
  dup.set_new(0, 10);
  dup.set_new(0, 20);
  dup.set(1, 30);
  EXPECT_EQ(dup.size(), 2);
  EXPECT_FALSE(dup.has_index(1));
#endif
}

TEST(SparseSetTest, NegativeAndZeroSizesAndGrowth) {
  SparseSet neg(-1);
  EXPECT_EQ(neg.size(), 0);
  EXPECT_EQ(neg.max_size(), 0);
  EXPECT_TRUE(neg.empty());
  EXPECT_EQ(neg.begin(), neg.end());
  EXPECT_TRUE(neg.span().empty());

  SparseSet neg_min(INT_MIN);
  EXPECT_EQ(neg_min.size(), 0);
  EXPECT_EQ(neg_min.max_size(), 0);

  SparseSet s(0);
  EXPECT_EQ(s.size(), 0);
  EXPECT_EQ(s.max_size(), 0);
  s.resize(-1);
  s.resize(INT_MIN);
  EXPECT_EQ(s.size(), 0);

  s.resize(8);
  s.insert(0);
  s.insert(3);
  s.insert(7);
  ASSERT_EQ(s.size(), 3);
  EXPECT_EQ(std::vector<int>(s.span().begin(), s.span().end()),
            (std::vector<int>{0, 3, 7}));

  // Negative resize must clamp size_ to 0 rather than corrupting it.
  s.resize(-1);
  EXPECT_EQ(s.size(), 0);
  EXPECT_TRUE(s.empty());
  EXPECT_TRUE(s.span().empty());
  for (int i = 0; i < s.max_size(); ++i)
    EXPECT_FALSE(s.contains(i));

  s.insert(1);
  s.insert(5);
  ASSERT_EQ(s.size(), 2);
  EXPECT_TRUE(s.contains(1));
  EXPECT_TRUE(s.contains(5));

  // Truncate and grow.
  s.resize(1);
  ASSERT_EQ(s.size(), 1);
  EXPECT_TRUE(s.contains(1));
  EXPECT_FALSE(s.contains(5));

  s.resize(16);
  ASSERT_EQ(s.size(), 1);
  EXPECT_EQ(s.max_size(), 16);
  EXPECT_TRUE(s.contains(1));
  s.insert(12);
  ASSERT_EQ(s.size(), 2);
  EXPECT_TRUE(s.contains(12));

#if defined(NDEBUG)
  // Release-mode capacity guard against duplicate insert_new when full and
  // subsequent insert() on an absent index after duplicate insert_new fills
  // dense_.
  SparseSet small(2);
  small.insert_new(0);
  small.insert_new(1);
  small.insert_new(0);
  EXPECT_EQ(small.size(), 2);
  EXPECT_TRUE(small.contains(0));
  EXPECT_TRUE(small.contains(1));

  SparseSet dup(2);
  dup.insert_new(0);
  dup.insert_new(0);
  dup.insert(1);
  EXPECT_EQ(dup.size(), 2);
  EXPECT_FALSE(dup.contains(1));
#endif
}

TEST(Bitmap256Test, WordBoundariesAndBoundsDefense) {
  Bitmap256 bm;
  EXPECT_EQ(bm.FindNextSetBit(0), -1);
  EXPECT_EQ(bm.FindNextSetBit(255), -1);

  const int bits[] = {0, 63, 64, 127, 128, 191, 192, 255};
  for (int b : bits)
    bm.Set(b);

  for (int c = 0; c < 256; ++c) {
    bool expected = (c == 0 || c == 63 || c == 64 || c == 127 ||
                     c == 128 || c == 191 || c == 192 || c == 255);
    EXPECT_EQ(bm.Test(c), expected) << "c=" << c;
  }

  EXPECT_EQ(bm.FindNextSetBit(0), 0);
  EXPECT_EQ(bm.FindNextSetBit(1), 63);
  EXPECT_EQ(bm.FindNextSetBit(64), 64);
  EXPECT_EQ(bm.FindNextSetBit(65), 127);
  EXPECT_EQ(bm.FindNextSetBit(128), 128);
  EXPECT_EQ(bm.FindNextSetBit(129), 191);
  EXPECT_EQ(bm.FindNextSetBit(192), 192);
  EXPECT_EQ(bm.FindNextSetBit(193), 255);
  EXPECT_EQ(bm.FindNextSetBit(255), 255);

  bm.Clear();
  EXPECT_FALSE(bm.Test(0));
  EXPECT_FALSE(bm.Test(255));
  EXPECT_EQ(bm.FindNextSetBit(0), -1);

#if defined(NDEBUG)
  bm.Set(42);
  bm.Set(-1);
  bm.Set(256);
  EXPECT_FALSE(bm.Test(-1));
  EXPECT_FALSE(bm.Test(INT_MIN));
  EXPECT_FALSE(bm.Test(256));
  EXPECT_FALSE(bm.Test(1000));
  EXPECT_TRUE(bm.Test(42));
  EXPECT_EQ(bm.FindNextSetBit(-1), -1);
  EXPECT_EQ(bm.FindNextSetBit(INT_MIN), -1);
  EXPECT_EQ(bm.FindNextSetBit(256), -1);
  EXPECT_EQ(bm.FindNextSetBit(43), -1);
#endif
}

}  // namespace re2
