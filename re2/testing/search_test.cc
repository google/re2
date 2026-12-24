// Copyright 2006-2007 The RE2 Authors.  All Rights Reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <limits>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "absl/base/macros.h"
#include "absl/strings/string_view.h"
#include "gtest/gtest.h"
#include "re2/prog.h"
#include "re2/regexp.h"
#include "re2/sparse_array.h"
#include "re2/testing/exhaustive_tester.h"
#include "re2/testing/tester.h"

// For target `log' in the Makefile.
#ifndef LOGGING
#define LOGGING 0
#endif

namespace re2 {

struct RegexpTest {
  const char* regexp;
  const char* text;
};

RegexpTest simple_tests[] = {
  { "a", "a" },
  { "a", "zyzzyva" },
  { "a+", "aa" },
  { "(a+|b)+", "ab" },
  { "ab|cd", "xabcdx" },
  { "h.*od?", "hello\ngoodbye\n" },
  { "h.*o", "hello\ngoodbye\n" },
  { "h.*o", "goodbye\nhello\n" },
  { "h.*o", "hello world" },
  { "h.*o", "othello, world" },
  { "[^\\s\\S]", "aaaaaaa" },
  { "a", "aaaaaaa" },
  { "a*", "aaaaaaa" },
  { "a*", "" },
  { "ab|cd", "xabcdx" },
  { "a", "cab" },
  { "a*b", "cab" },
  { "((((((((((((((((((((x))))))))))))))))))))", "x" },
  { "[abcd]", "xxxabcdxxx" },
  { "[^x]", "xxxabcdxxx" },
  { "[abcd]+", "xxxabcdxxx" },
  { "[^x]+", "xxxabcdxxx" },
  { "(fo|foo)", "fo" },
  { "(foo|fo)", "foo" },

  { "aa", "aA" },
  { "a", "Aa" },
  { "a", "A" },
  { "ABC", "abc" },
  { "abc", "XABCY" },
  { "ABC", "xabcy" },

  // Make sure ^ and $ work.
  // The pathological cases didn't work
  // in the original grep code.
  { "foo|bar|[A-Z]", "foo" },
  { "^(foo|bar|[A-Z])", "foo" },
  { "(foo|bar|[A-Z])$", "foo\n" },
  { "(foo|bar|[A-Z])$", "foo" },
  { "^(foo|bar|[A-Z])$", "foo\n" },
  { "^(foo|bar|[A-Z])$", "foo" },
  { "^(foo|bar|[A-Z])$", "bar" },
  { "^(foo|bar|[A-Z])$", "X" },
  { "^(foo|bar|[A-Z])$", "XY" },
  { "^(fo|foo)$", "fo" },
  { "^(fo|foo)$", "foo" },
  { "^^(fo|foo)$", "fo" },
  { "^^(fo|foo)$", "foo" },
  { "^$", "" },
  { "^$", "x" },
  { "^^$", "" },
  { "^$$", "" },
  { "^^$", "x" },
  { "^$$", "x" },
  { "^^$$", "" },
  { "^^$$", "x" },
  { "^^^^^^^^$$$$$$$$", "" },
  { "^", "x" },
  { "$", "x" },

  // Word boundaries.
  { "\\bfoo\\b", "nofoo foo that" },
  { "a\\b", "faoa x" },
  { "\\bbar", "bar x" },
  { "\\bbar", "foo\nbar x" },
  { "bar\\b", "foobar" },
  { "bar\\b", "foobar\nxxx" },
  { "(foo|bar|[A-Z])\\b", "foo" },
  { "(foo|bar|[A-Z])\\b", "foo\n" },
  { "\\b", "" },
  { "\\b", "x" },
  { "\\b(foo|bar|[A-Z])", "foo" },
  { "\\b(foo|bar|[A-Z])\\b", "X" },
  { "\\b(foo|bar|[A-Z])\\b", "XY" },
  { "\\b(foo|bar|[A-Z])\\b", "bar" },
  { "\\b(foo|bar|[A-Z])\\b", "foo" },
  { "\\b(foo|bar|[A-Z])\\b", "foo\n" },
  { "\\b(foo|bar|[A-Z])\\b", "ffoo bbar N x" },
  { "\\b(fo|foo)\\b", "fo" },
  { "\\b(fo|foo)\\b", "foo" },
  { "\\b\\b", "" },
  { "\\b\\b", "x" },
  { "\\b$", "" },
  { "\\b$", "x" },
  { "\\b$", "y x" },
  { "\\b.$", "x" },
  { "^\\b(fo|foo)\\b", "fo" },
  { "^\\b(fo|foo)\\b", "foo" },
  { "^\\b", "" },
  { "^\\b", "x" },
  { "^\\b\\b", "" },
  { "^\\b\\b", "x" },
  { "^\\b$", "" },
  { "^\\b$", "x" },
  { "^\\b.$", "x" },
  { "^\\b.\\b$", "x" },
  { "^^^^^^^^\\b$$$$$$$", "" },
  { "^^^^^^^^\\b.$$$$$$", "x" },
  { "^^^^^^^^\\b$$$$$$$", "x" },

  // Non-word boundaries.
  { "\\Bfoo\\B", "n foo xfoox that" },
  { "a\\B", "faoa x" },
  { "\\Bbar", "bar x" },
  { "\\Bbar", "foo\nbar x" },
  { "bar\\B", "foobar" },
  { "bar\\B", "foobar\nxxx" },
  { "(foo|bar|[A-Z])\\B", "foox" },
  { "(foo|bar|[A-Z])\\B", "foo\n" },
  { "\\B", "" },
  { "\\B", "x" },
  { "\\B(foo|bar|[A-Z])", "foo" },
  { "\\B(foo|bar|[A-Z])\\B", "xXy" },
  { "\\B(foo|bar|[A-Z])\\B", "XY" },
  { "\\B(foo|bar|[A-Z])\\B", "XYZ" },
  { "\\B(foo|bar|[A-Z])\\B", "abara" },
  { "\\B(foo|bar|[A-Z])\\B", "xfoo_" },
  { "\\B(foo|bar|[A-Z])\\B", "xfoo\n" },
  { "\\B(foo|bar|[A-Z])\\B", "foo bar vNx" },
  { "\\B(fo|foo)\\B", "xfoo" },
  { "\\B(foo|fo)\\B", "xfooo" },
  { "\\B\\B", "" },
  { "\\B\\B", "x" },
  { "\\B$", "" },
  { "\\B$", "x" },
  { "\\B$", "y x" },
  { "\\B.$", "x" },
  { "^\\B(fo|foo)\\B", "fo" },
  { "^\\B(fo|foo)\\B", "foo" },
  { "^\\B", "" },
  { "^\\B", "x" },
  { "^\\B\\B", "" },
  { "^\\B\\B", "x" },
  { "^\\B$", "" },
  { "^\\B$", "x" },
  { "^\\B.$", "x" },
  { "^\\B.\\B$", "x" },
  { "^^^^^^^^\\B$$$$$$$", "" },
  { "^^^^^^^^\\B.$$$$$$", "x" },
  { "^^^^^^^^\\B$$$$$$$", "x" },

  // PCRE uses only ASCII for \b computation.
  // All non-ASCII are *not* word characters.
  { "\\bx\\b", "x" },
  { "\\bx\\b", "x>" },
  { "\\bx\\b", "<x" },
  { "\\bx\\b", "<x>" },
  { "\\bx\\b", "ax" },
  { "\\bx\\b", "xb" },
  { "\\bx\\b", "axb" },
  { "\\bx\\b", "«x" },
  { "\\bx\\b", "x»" },
  { "\\bx\\b", "«x»" },
  { "\\bx\\b", "axb" },
  { "\\bx\\b", "áxβ" },
  { "\\Bx\\B", "axb" },
  { "\\Bx\\B", "áxβ" },

  // Weird boundary cases.
  { "^$^$", "" },
  { "^$^", "" },
  { "$^$", "" },

  { "^$^$", "x" },
  { "^$^", "x" },
  { "$^$", "x" },

  { "^$^$", "x\ny" },
  { "^$^", "x\ny" },
  { "$^$", "x\ny" },

  { "^$^$", "x\n\ny" },
  { "^$^", "x\n\ny" },
  { "$^$", "x\n\ny" },

  { "^(foo\\$)$", "foo$bar" },
  { "(foo\\$)", "foo$bar" },
  { "^...$", "abc" },

  // UTF-8
  { "^\xe6\x9c\xac$", "\xe6\x9c\xac" },
  { "^...$", "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e" },
  { "^...$", ".\xe6\x9c\xac." },

  { "^\\C\\C\\C$", "\xe6\x9c\xac" },
  { "^\\C$", "\xe6\x9c\xac" },
  { "^\\C\\C\\C$", "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e" },

  // Latin1
  { "^...$", "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e" },
  { "^.........$", "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e" },
  { "^...$", ".\xe6\x9c\xac." },
  { "^.....$", ".\xe6\x9c\xac." },

  // Perl v Posix
  { "\\B(fo|foo)\\B", "xfooo" },
  { "(fo|foo)", "foo" },

  // Octal escapes.
  { "\\141", "a" },
  { "\\060", "0" },
  { "\\0600", "00" },
  { "\\608", "08" },
  { "\\01", "\01" },
  { "\\018", "\01" "8" },

  // Hexadecimal escapes
  { "\\x{61}", "a" },
  { "\\x61", "a" },
  { "\\x{00000061}", "a" },

  // Unicode scripts.
  { "\\p{Greek}+", "aαβb" },
  { "\\P{Greek}+", "aαβb" },
  { "\\p{^Greek}+", "aαβb" },
  { "\\P{^Greek}+", "aαβb" },

  // Unicode properties.  Nd is decimal number.  N is any number.
  { "[^0-9]+",  "abc123" },
  { "\\p{Nd}+", "abc123²³¼½¾₀₉" },
  { "\\p{^Nd}+", "abc123²³¼½¾₀₉" },
  { "\\P{Nd}+", "abc123²³¼½¾₀₉" },
  { "\\P{^Nd}+", "abc123²³¼½¾₀₉" },
  { "\\pN+", "abc123²³¼½¾₀₉" },
  { "\\p{N}+", "abc123²³¼½¾₀₉" },
  { "\\p{^N}+", "abc123²³¼½¾₀₉" },

  { "\\p{Any}+", "abc123" },

  // Character classes & case folding.
  { "(?i)[@-A]+", "@AaB" },  // matches @Aa but not B
  { "(?i)[A-Z]+", "aAzZ" },
  { "(?i)[^\\\\]+", "Aa\\" },  // \\ is between A-Z and a-z -
                               // splits the ranges in an interesting way.

  // would like to use, but PCRE mishandles in full-match, non-greedy mode
  // { "(?i)[\\\\]+", "Aa" },

  { "(?i)[acegikmoqsuwy]+", "acegikmoqsuwyACEGIKMOQSUWY" },

  // Character classes & case folding.
  { "[@-A]+", "@AaB" },
  { "[A-Z]+", "aAzZ" },
  { "[^\\\\]+", "Aa\\" },
  { "[acegikmoqsuwy]+", "acegikmoqsuwyACEGIKMOQSUWY" },

  // Anchoring.  (^abc in aabcdef was a former bug)
  // The tester checks for a match in the text and
  // subpieces of the text with a byte removed on either side.
  { "^abc", "abcdef" },
  { "^abc", "aabcdef" },
  { "^[ay]*[bx]+c", "abcdef" },
  { "^[ay]*[bx]+c", "aabcdef" },
  { "def$", "abcdef" },
  { "def$", "abcdeff" },
  { "d[ex][fy]$", "abcdef" },
  { "d[ex][fy]$", "abcdeff" },
  { "[dz][ex][fy]$", "abcdef" },
  { "[dz][ex][fy]$", "abcdeff" },
  { "(?m)^abc", "abcdef" },
  { "(?m)^abc", "aabcdef" },
  { "(?m)^[ay]*[bx]+c", "abcdef" },
  { "(?m)^[ay]*[bx]+c", "aabcdef" },
  { "(?m)def$", "abcdef" },
  { "(?m)def$", "abcdeff" },
  { "(?m)d[ex][fy]$", "abcdef" },
  { "(?m)d[ex][fy]$", "abcdeff" },
  { "(?m)[dz][ex][fy]$", "abcdef" },
  { "(?m)[dz][ex][fy]$", "abcdeff" },
  { "^", "a" },
  { "^^", "a" },

  // Context.
  // The tester checks for a match in the text and
  // subpieces of the text with a byte removed on either side.
  { "a", "a" },
  { "ab*", "a" },
  { "a\\C*", "a" },
  { "a\\C+", "a" },
  { "a\\C?", "a" },
  { "a\\C*?", "a" },
  { "a\\C+?", "a" },
  { "a\\C??", "a" },

  // Former bugs.
  { "a\\C*|ba\\C", "baba" },
  { "\\w*I\\w*", "Inc." },
  { "(?:|a)*", "aaa" },
  { "(?:|a)+", "aaa" },
};

TEST(Regexp, SearchTests) {
  int failures = 0;
  for (size_t i = 0; i < ABSL_ARRAYSIZE(simple_tests); i++) {
    const RegexpTest& t = simple_tests[i];
    if (!TestRegexpOnText(t.regexp, t.text))
      failures++;

    if (LOGGING) {
      // Build a dummy ExhaustiveTest call that will trigger just
      // this one test, so that we log the test case.
      std::vector<std::string> atom, alpha, ops;
      atom.push_back(t.regexp);
      alpha.push_back(t.text);
      ExhaustiveTest(1, 0, atom, ops, 1, alpha, "", "");
    }
  }
  EXPECT_EQ(failures, 0);
}

static std::unique_ptr<Prog> CompileTestProg(const std::string& pattern) {
  Regexp* re = Regexp::Parse(pattern, Regexp::LikePerl, NULL);
  if (re == NULL)
    return nullptr;
  std::unique_ptr<Prog> prog(re->CompileToProg(0));
  re->Decref();
  return prog;
}

TEST(BitStateHardening, EmptyAndLargeProgAndInvalidArgs) {
  absl::string_view text = "a";
  absl::string_view m;

  // Empty Prog has start() == 0 and list_heads() == NULL.
  Prog empty_prog;
  EXPECT_FALSE(empty_prog.CanBitState());
  EXPECT_FALSE(empty_prog.SearchBitState(text, text, Prog::kAnchored,
                                         Prog::kFirstMatch, &m, 1));
  EXPECT_FALSE(empty_prog.SearchBitState(text, text, Prog::kUnanchored,
                                         Prog::kFullMatch, &m, 1));

  // Programs with size() > 512 do not populate list_heads_.
  std::string long_pat(600, 'a');
  std::unique_ptr<Prog> big_prog = CompileTestProg(long_pat);
  ASSERT_TRUE(big_prog != nullptr);
  ASSERT_FALSE(big_prog->CanBitState());
  EXPECT_FALSE(big_prog->SearchBitState(long_pat, long_pat, Prog::kAnchored,
                                        Prog::kFirstMatch, &m, 1));

  // Invalid nmatch / null match pointer checks across match kinds.
  std::unique_ptr<Prog> prog = CompileTestProg("a");
  ASSERT_TRUE(prog != nullptr);
  ASSERT_TRUE(prog->CanBitState());
  EXPECT_FALSE(prog->SearchBitState(text, text, Prog::kAnchored,
                                    Prog::kFirstMatch, &m, -1));
  EXPECT_FALSE(prog->SearchBitState(text, text, Prog::kAnchored,
                                    Prog::kLongestMatch, &m, -1));
  EXPECT_FALSE(prog->SearchBitState(text, text, Prog::kAnchored,
                                    Prog::kFullMatch, &m, -1));
  EXPECT_FALSE(prog->SearchBitState(
      text, text, Prog::kAnchored, Prog::kFirstMatch, &m,
      (std::numeric_limits<int>::max() / 2) + 2));
  EXPECT_FALSE(prog->SearchBitState(text, text, Prog::kAnchored,
                                    Prog::kFirstMatch, NULL, 1));
  EXPECT_FALSE(prog->SearchBitState(text, text, Prog::kAnchored,
                                    Prog::kFullMatch, NULL, 1));

  // Valid zero-submatch calls with NULL match buffer must still work.
  EXPECT_TRUE(prog->SearchBitState(text, text, Prog::kAnchored,
                                   Prog::kFirstMatch, NULL, 0));
  EXPECT_TRUE(prog->SearchBitState(text, text, Prog::kAnchored,
                                   Prog::kFullMatch, NULL, 0));
  EXPECT_FALSE(prog->SearchBitState("b", "b", Prog::kAnchored,
                                    Prog::kFirstMatch, NULL, 0));

#ifdef NDEBUG
  // Release-mode guard when context does not contain text.
  std::unique_ptr<Prog> wb_prog = CompileTestProg("\\ba");
  ASSERT_TRUE(wb_prog != nullptr);
  std::unique_ptr<char[]> ctx_buf(new char[1]);
  ctx_buf[0] = 'x';
  std::unique_ptr<char[]> txt_buf(new char[1]);
  txt_buf[0] = 'a';
  absl::string_view ctx(ctx_buf.get(), 1);
  absl::string_view txt(txt_buf.get(), 1);
  EXPECT_FALSE(wb_prog->SearchBitState(txt, ctx, Prog::kUnanchored,
                                       Prog::kFirstMatch, &m, 1));
#endif
}

TEST(BitStateHardening, VisitedBitmapNoIntOverflow) {
  if (sizeof(size_t) < 8)
    return;
  std::string pat(490, 'a');
  std::unique_ptr<Prog> prog = CompileTestProg(pat);
  ASSERT_TRUE(prog != nullptr);
  ASSERT_TRUE(prog->CanBitState());
  const size_t lc = static_cast<size_t>(prog->list_count());
  ASSERT_GT(lc, size_t{0});

  // Choose text_len so list_count * (text_len + 1) > INT_MAX.
  const size_t text_len =
      static_cast<size_t>(std::numeric_limits<int>::max()) / lc + 2;
  ASSERT_GT(lc * (text_len + 1),
            static_cast<size_t>(std::numeric_limits<int>::max()));

  std::string matching_text(text_len, 'a');
  absl::string_view m;
  EXPECT_TRUE(prog->SearchBitState(matching_text, matching_text,
                                   Prog::kAnchored, Prog::kFirstMatch, &m, 1));
  EXPECT_EQ(m.data(), matching_text.data());
  EXPECT_EQ(m.size(), pat.size());

  std::string nonmatching_text(text_len, 'b');
  EXPECT_FALSE(prog->SearchBitState(nonmatching_text, nonmatching_text,
                                    Prog::kAnchored, Prog::kFirstMatch,
                                    &m, 1));
}

TEST(BitStateHardening, NullEmptyViewsCapturesAndRLE) {
  std::unique_ptr<Prog> alt_prog = CompileTestProg("(a*)|(b*)");
  ASSERT_TRUE(alt_prog != nullptr);
  ASSERT_TRUE(alt_prog->CanBitState());

  // Default-constructed null empty string_view across modes.
  absl::string_view null_sv;
  absl::string_view caps[3];
  for (Prog::Anchor anchor : {Prog::kAnchored, Prog::kUnanchored}) {
    for (Prog::MatchKind kind :
         {Prog::kFirstMatch, Prog::kLongestMatch, Prog::kFullMatch}) {
      EXPECT_TRUE(alt_prog->SearchBitState(null_sv, null_sv, anchor, kind,
                                           caps, 3));
      EXPECT_EQ(caps[0].data(), nullptr);
      EXPECT_EQ(caps[0].size(), size_t{0});
    }
  }

  // Non-null empty string_view preserves first-alternative capture semantics.
  absl::string_view empty_sv("", 0);
  EXPECT_TRUE(alt_prog->SearchBitState(empty_sv, empty_sv, Prog::kAnchored,
                                       Prog::kFirstMatch, caps, 3));
  EXPECT_EQ(caps[0].data(), empty_sv.data());
  EXPECT_EQ(caps[1].data(), empty_sv.data());
  EXPECT_EQ(caps[2].data(), nullptr);

  // Exercise BitState::Push RLE coalescing and stack growth near text end.
  std::unique_ptr<Prog> rle_prog = CompileTestProg("(a*)*b");
  ASSERT_TRUE(rle_prog != nullptr);
  ASSERT_TRUE(rle_prog->CanBitState());
  std::string a_run(200, 'a');
  EXPECT_FALSE(rle_prog->SearchBitState(a_run, a_run, Prog::kUnanchored,
                                        Prog::kFirstMatch, caps, 2));
  a_run.push_back('b');
  EXPECT_TRUE(rle_prog->SearchBitState(a_run, a_run, Prog::kUnanchored,
                                       Prog::kFirstMatch, caps, 2));
  EXPECT_EQ(caps[0], a_run);
}

TEST(NFAHardening, EmptyProgInvalidArgsNullEmptyAndFanout) {
  absl::string_view text = "a";
  absl::string_view m;

  // Placement-construct empty Prog in non-zeroed memory to verify SearchNFA
  // returns early without reading uninitialized inst_count_.
  void* mem = malloc(sizeof(Prog));
  ASSERT_TRUE(mem != NULL);
  memset(mem, 0xAA, sizeof(Prog));
  Prog* empty_prog = new (mem) Prog();
  EXPECT_FALSE(empty_prog->SearchNFA(text, text, Prog::kAnchored,
                                     Prog::kFirstMatch, &m, 1));
  SparseArray<int> empty_fanout(0);
  empty_prog->Fanout(&empty_fanout);
  EXPECT_EQ(empty_fanout.size(), 0);
  empty_prog->~Prog();
  free(mem);

  std::unique_ptr<Prog> prog = CompileTestProg("a");
  ASSERT_TRUE(prog != nullptr);
  EXPECT_FALSE(prog->SearchNFA(
      text, text, Prog::kAnchored, Prog::kFirstMatch, &m,
      (std::numeric_limits<int>::max() / 2) + 2));
  EXPECT_FALSE(prog->SearchNFA(text, text, Prog::kAnchored,
                               Prog::kFirstMatch, NULL, 1));
  EXPECT_FALSE(prog->SearchNFA(text, text, Prog::kAnchored,
                               Prog::kFullMatch, NULL, 1));
  EXPECT_TRUE(prog->SearchNFA(text, text, Prog::kAnchored,
                              Prog::kFirstMatch, NULL, 0));
  EXPECT_TRUE(prog->SearchNFA(text, text, Prog::kAnchored,
                              Prog::kFullMatch, NULL, 0));

  // Null empty and non-null empty string_view capture handling.
  std::unique_ptr<Prog> alt_prog = CompileTestProg("(a*)|(b*)");
  ASSERT_TRUE(alt_prog != nullptr);
  absl::string_view null_sv;
  absl::string_view caps[3];
  for (Prog::Anchor anchor : {Prog::kAnchored, Prog::kUnanchored}) {
    for (Prog::MatchKind kind :
         {Prog::kFirstMatch, Prog::kLongestMatch, Prog::kFullMatch}) {
      EXPECT_TRUE(alt_prog->SearchNFA(null_sv, null_sv, anchor, kind,
                                      caps, 3));
      EXPECT_EQ(caps[0].data(), nullptr);
      EXPECT_EQ(caps[0].size(), size_t{0});
    }
  }
  absl::string_view empty_sv("", 0);
  EXPECT_TRUE(alt_prog->SearchNFA(empty_sv, empty_sv, Prog::kAnchored,
                                  Prog::kFirstMatch, caps, 3));
  EXPECT_EQ(caps[0].data(), empty_sv.data());
  EXPECT_EQ(caps[1].data(), empty_sv.data());
  EXPECT_EQ(caps[2].data(), nullptr);

  // Prog::Fanout null pointer and valid prog checks.
  prog->Fanout(NULL);
  SparseArray<int> fanout(prog->size());
  prog->Fanout(&fanout);
  EXPECT_GT(fanout.size(), 0);

#ifdef NDEBUG
  EXPECT_FALSE(prog->SearchNFA(text, text, Prog::kAnchored,
                               Prog::kFirstMatch, &m, -1));
  std::unique_ptr<Prog> abc_prog = CompileTestProg("abcdef");
  ASSERT_TRUE(abc_prog != nullptr);
  SparseArray<int> small_fanout(1);
  abc_prog->Fanout(&small_fanout);
  EXPECT_EQ(small_fanout.size(), 0);
#endif
}

}  // namespace re2
