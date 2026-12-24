// Copyright 2006-2008 The RE2 Authors.  All Rights Reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <limits>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include "absl/base/macros.h"
#include "absl/flags/flag.h"
#include "absl/log/absl_log.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "gtest/gtest.h"
#include "re2/prog.h"
#include "re2/re2.h"
#include "re2/regexp.h"
#include "re2/sparse_set.h"
#include "re2/testing/string_generator.h"
#include "util/malloc_counter.h"

static const bool UsingMallocCounter = false;

ABSL_FLAG(int, size, 8, "log2(number of DFA nodes)");
ABSL_FLAG(int, repeat, 2, "Repetition count.");
ABSL_FLAG(int, threads, 4, "number of threads");

namespace re2 {

static int state_cache_resets = 0;
static int search_failures = 0;

struct SetHooks {
  SetHooks() {
    hooks::SetDFAStateCacheResetHook([](const hooks::DFAStateCacheReset&) {
      ++state_cache_resets;
    });
    hooks::SetDFASearchFailureHook([](const hooks::DFASearchFailure&) {
      ++search_failures;
    });
  }
} set_hooks;

// Check that multithreaded access to DFA class works.

// Helper function: builds entire DFA for prog.
static void DoBuild(Prog* prog) {
  ASSERT_TRUE(prog->BuildEntireDFA(Prog::kFirstMatch, nullptr));
}

TEST(Multithreaded, BuildEntireDFA) {
  // Create regexp with 2^FLAGS_size states in DFA.
  std::string s = "a";
  for (int i = 0; i < absl::GetFlag(FLAGS_size); i++)
    s += "[ab]";
  s += "b";
  Regexp* re = Regexp::Parse(s, Regexp::LikePerl, NULL);
  ASSERT_TRUE(re != NULL);

  // Check that single-threaded code works.
  {
    Prog* prog = re->CompileToProg(0);
    ASSERT_TRUE(prog != NULL);

    std::thread t(DoBuild, prog);
    t.join();

    delete prog;
  }

  // Build the DFA simultaneously in a bunch of threads.
  for (int i = 0; i < absl::GetFlag(FLAGS_repeat); i++) {
    Prog* prog = re->CompileToProg(0);
    ASSERT_TRUE(prog != NULL);

    std::vector<std::thread> threads;
    for (int j = 0; j < absl::GetFlag(FLAGS_threads); j++)
      threads.emplace_back(DoBuild, prog);
    for (int j = 0; j < absl::GetFlag(FLAGS_threads); j++)
      threads[j].join();

    // One more compile, to make sure everything is okay.
    prog->BuildEntireDFA(Prog::kFirstMatch, nullptr);
    delete prog;
  }

  re->Decref();
}

// Check that DFA size requirements are followed.
// BuildEntireDFA will, like SearchDFA, stop building out
// the DFA once the memory limits are reached.
TEST(SingleThreaded, BuildEntireDFA) {
  // Create regexp with 2^30 states in DFA.
  Regexp* re = Regexp::Parse("a[ab]{30}b", Regexp::LikePerl, NULL);
  ASSERT_TRUE(re != NULL);

  for (int i = 17; i < 24; i++) {
    int64_t limit = int64_t{1}<<i;
    int64_t usage;
    //int64_t progusage, dfamem;
    {
      testing::MallocCounter m(testing::MallocCounter::THIS_THREAD_ONLY);
      Prog* prog = re->CompileToProg(limit);
      ASSERT_TRUE(prog != NULL);
      //progusage = m.HeapGrowth();
      //dfamem = prog->dfa_mem();
      prog->BuildEntireDFA(Prog::kFirstMatch, nullptr);
      prog->BuildEntireDFA(Prog::kLongestMatch, nullptr);
      usage = m.HeapGrowth();
      delete prog;
    }
    if (UsingMallocCounter) {
      //ABSL_LOG(INFO) << "limit " << limit << ", "
      //               << "prog usage " << progusage << ", "
      //               << "DFA budget " << dfamem << ", "
      //               << "total " << usage;
      // Tolerate +/- 10%.
      ASSERT_GT(usage, limit*9/10);
      ASSERT_LT(usage, limit*11/10);
    }
  }
  re->Decref();
}

// Test that the DFA gets the right result even if it runs
// out of memory during a search.  The regular expression
// 0[01]{n}$ matches a binary string of 0s and 1s only if
// the (n+1)th-to-last character is a 0.  Matching this in
// a single forward pass (as done by the DFA) requires
// keeping one bit for each of the last n+1 characters
// (whether each was a 0), or 2^(n+1) possible states.
// If we run this regexp to search in a string that contains
// every possible n-character binary string as a substring,
// then it will have to run through at least 2^n states.
// States are big data structures -- certainly more than 1 byte --
// so if the DFA can search correctly while staying within a
// 2^n byte limit, it must be handling out-of-memory conditions
// gracefully.
TEST(SingleThreaded, SearchDFA) {
  // The De Bruijn string is the worst case input for this regexp.
  // By default, the DFA will notice that it is flushing its cache
  // too frequently and will bail out early, so that RE2 can use the
  // NFA implementation instead.  (The DFA loses its speed advantage
  // if it can't get a good cache hit rate.)
  // Tell the DFA to trudge along instead.
  Prog::TESTING_ONLY_set_dfa_should_bail_when_slow(false);
  state_cache_resets = 0;
  search_failures = 0;

  // Choice of n is mostly arbitrary, except that:
  //   * making n too big makes the test run for too long.
  //   * making n too small makes the DFA refuse to run,
  //     because it has so little memory compared to the program size.
  // Empirically, n = 18 is a good compromise between the two.
  const int n = 18;

  Regexp* re = Regexp::Parse(absl::StrFormat("0[01]{%d}$", n),
                             Regexp::LikePerl, NULL);
  ASSERT_TRUE(re != NULL);

  // The De Bruijn string for n ends with a 1 followed by n 0s in a row,
  // which is not a match for 0[01]{n}$.  Adding one more 0 is a match.
  std::string no_match = DeBruijnString(n);
  std::string match = no_match + "0";

  int64_t usage;
  int64_t peak_usage;
  {
    testing::MallocCounter m(testing::MallocCounter::THIS_THREAD_ONLY);
    Prog* prog = re->CompileToProg(1<<n);
    ASSERT_TRUE(prog != NULL);
    for (int i = 0; i < 10; i++) {
      bool matched = false;
      bool failed = false;
      matched =
          prog->SearchDFA(match, absl::string_view(), Prog::kUnanchored,
                          Prog::kFirstMatch, NULL, &failed, NULL);
      ASSERT_FALSE(failed);
      ASSERT_TRUE(matched);
      matched =
          prog->SearchDFA(no_match, absl::string_view(), Prog::kUnanchored,
                          Prog::kFirstMatch, NULL, &failed, NULL);
      ASSERT_FALSE(failed);
      ASSERT_FALSE(matched);
    }
    usage = m.HeapGrowth();
    peak_usage = m.PeakHeapGrowth();
    delete prog;
  }
  if (UsingMallocCounter) {
    //ABSL_LOG(INFO) << "usage " << usage << ", "
    //               << "peak usage " << peak_usage;
    ASSERT_LT(usage, 1<<n);
    ASSERT_LT(peak_usage, 1<<n);
  }
  re->Decref();

  // Reset to original behaviour.
  Prog::TESTING_ONLY_set_dfa_should_bail_when_slow(true);
  ASSERT_GT(state_cache_resets, 0);
  ASSERT_EQ(search_failures, 0);
}

// Helper function: searches for match, which should match,
// and no_match, which should not.
static void DoSearch(Prog* prog, absl::string_view match,
                     absl::string_view no_match) {
  for (int i = 0; i < 2; i++) {
    bool matched = false;
    bool failed = false;
    matched =
        prog->SearchDFA(match, absl::string_view(), Prog::kUnanchored,
                        Prog::kFirstMatch, NULL, &failed, NULL);
    ASSERT_FALSE(failed);
    ASSERT_TRUE(matched);
    matched =
        prog->SearchDFA(no_match, absl::string_view(), Prog::kUnanchored,
                        Prog::kFirstMatch, NULL, &failed, NULL);
    ASSERT_FALSE(failed);
    ASSERT_FALSE(matched);
  }
}

TEST(Multithreaded, SearchDFA) {
  Prog::TESTING_ONLY_set_dfa_should_bail_when_slow(false);
  state_cache_resets = 0;
  search_failures = 0;

  // Same as single-threaded test above.
  const int n = 18;
  Regexp* re = Regexp::Parse(absl::StrFormat("0[01]{%d}$", n),
                             Regexp::LikePerl, NULL);
  ASSERT_TRUE(re != NULL);
  std::string no_match = DeBruijnString(n);
  std::string match = no_match + "0";

  // Check that single-threaded code works.
  {
    Prog* prog = re->CompileToProg(1<<n);
    ASSERT_TRUE(prog != NULL);

    std::thread t(DoSearch, prog, match, no_match);
    t.join();

    delete prog;
  }

  // Run the search simultaneously in a bunch of threads.
  // Reuse same flags for Multithreaded.BuildDFA above.
  for (int i = 0; i < absl::GetFlag(FLAGS_repeat); i++) {
    Prog* prog = re->CompileToProg(1<<n);
    ASSERT_TRUE(prog != NULL);

    std::vector<std::thread> threads;
    for (int j = 0; j < absl::GetFlag(FLAGS_threads); j++)
      threads.emplace_back(DoSearch, prog, match, no_match);
    for (int j = 0; j < absl::GetFlag(FLAGS_threads); j++)
      threads[j].join();

    delete prog;
  }

  re->Decref();

  // Reset to original behaviour.
  Prog::TESTING_ONLY_set_dfa_should_bail_when_slow(true);
  ASSERT_GT(state_cache_resets, 0);
  ASSERT_EQ(search_failures, 0);
}

struct ReverseTest {
  const char* regexp;
  const char* text;
  bool match;
};

// Test that reverse DFA handles anchored/unanchored correctly.
// It's in the DFA interface but not used by RE2.
ReverseTest reverse_tests[] = {
  { "\\A(a|b)", "abc", true },
  { "(a|b)\\z", "cba", true },
  { "\\A(a|b)", "cba", false },
  { "(a|b)\\z", "abc", false },
};

TEST(DFA, ReverseMatch) {
  int nfail = 0;
  for (size_t i = 0; i < ABSL_ARRAYSIZE(reverse_tests); i++) {
    const ReverseTest& t = reverse_tests[i];
    Regexp* re = Regexp::Parse(t.regexp, Regexp::LikePerl, NULL);
    ASSERT_TRUE(re != NULL);
    Prog* prog = re->CompileToReverseProg(0);
    ASSERT_TRUE(prog != NULL);
    bool failed = false;
    bool matched =
        prog->SearchDFA(t.text, absl::string_view(), Prog::kUnanchored,
                        Prog::kFirstMatch, NULL, &failed, NULL);
    if (matched != t.match) {
      ABSL_LOG(ERROR) << t.regexp << " on " << t.text << ": want " << t.match;
      nfail++;
    }
    delete prog;
    re->Decref();
  }
  EXPECT_EQ(nfail, 0);
}

struct CallbackTest {
  const char* regexp;
  const char* dump;
};

// Test that DFA::BuildAllStates() builds the expected DFA states
// and issues the expected callbacks. These test cases reflect the
// very compact encoding of the callbacks, but that also makes them
// very difficult to understand, so let's work through "\\Aa\\z".
// There are three slots per DFA state because the bytemap has two
// equivalence classes and there is a third slot for kByteEndText:
//   0: all bytes that are not 'a'
//   1: the byte 'a'
//   2: kByteEndText
// -1 means that there is no transition from that DFA state to any
// other DFA state for that slot. The valid transitions are thus:
//   state 0 --slot 1--> state 1
//   state 1 --slot 2--> state 2
// The double brackets indicate that state 2 is a matching state.
// Putting it together, this means that the DFA must consume the
// byte 'a' and then hit end of text. Q.E.D.
CallbackTest callback_tests[] = {
  { "\\Aa\\z", "[-1,1,-1] [-1,-1,2] [[-1,-1,-1]]" },
  { "\\Aab\\z", "[-1,1,-1,-1] [-1,-1,2,-1] [-1,-1,-1,3] [[-1,-1,-1,-1]]" },
  { "\\Aa*b\\z", "[-1,0,1,-1] [-1,-1,-1,2] [[-1,-1,-1,-1]]" },
  { "\\Aa+b\\z", "[-1,1,-1,-1] [-1,1,2,-1] [-1,-1,-1,3] [[-1,-1,-1,-1]]" },
  { "\\Aa?b\\z", "[-1,1,2,-1] [-1,-1,2,-1] [-1,-1,-1,3] [[-1,-1,-1,-1]]" },
  { "\\Aa\\C*\\z", "[-1,1,-1] [1,1,2] [[-1,-1,-1]]" },
  { "\\Aa\\C*", "[-1,1,-1] [2,2,3] [[2,2,2]] [[-1,-1,-1]]" },
  { "a\\C*", "[0,1,-1] [2,2,3] [[2,2,2]] [[-1,-1,-1]]" },
  { "\\C*", "[1,2] [[1,1]] [[-1,-1]]" },
  { "a", "[0,1,-1] [2,2,2] [[-1,-1,-1]]"} ,
};

TEST(DFA, Callback) {
  int nfail = 0;
  for (size_t i = 0; i < ABSL_ARRAYSIZE(callback_tests); i++) {
    const CallbackTest& t = callback_tests[i];
    Regexp* re = Regexp::Parse(t.regexp, Regexp::LikePerl, NULL);
    ASSERT_TRUE(re != NULL);
    Prog* prog = re->CompileToProg(0);
    ASSERT_TRUE(prog != NULL);
    std::string dump;
    prog->BuildEntireDFA(Prog::kLongestMatch, [&](const int* next, bool match) {
      ASSERT_TRUE(next != NULL);
      if (!dump.empty())
        dump += " ";
      dump += match ? "[[" : "[";
      for (int b = 0; b < prog->bytemap_range() + 1; b++)
        dump += absl::StrFormat("%d,", next[b]);
      dump.pop_back();
      dump += match ? "]]" : "]";
    });
    if (dump != t.dump) {
      ABSL_LOG(ERROR) << t.regexp << " bytemap:\n" << prog->DumpByteMap();
      ABSL_LOG(ERROR) << t.regexp << " dump:\n" << "got " << dump << "\n"
                      << "want " << t.dump;
      nfail++;
    }
    delete prog;
    re->Decref();
  }
  EXPECT_EQ(nfail, 0);
}

namespace {

std::unique_ptr<Prog> CompileTestProg(const char* pattern,
                                      bool reversed = false,
                                      int64_t max_mem = 0) {
  Regexp* re = Regexp::Parse(pattern, Regexp::LikePerl, NULL);
  if (re == NULL)
    return NULL;
  std::unique_ptr<Prog> prog(
      reversed ? re->CompileToReverseProg(max_mem)
               : re->CompileToProg(max_mem));
  re->Decref();
  return prog;
}

std::unique_ptr<Prog> CompileTestSetProg(
    const std::vector<std::string>& patterns, RE2::Anchor anchor) {
  std::vector<Regexp*> subs;
  subs.reserve(patterns.size());
  for (size_t i = 0; i < patterns.size(); ++i) {
    Regexp* re = Regexp::Parse(patterns[i], Regexp::LikePerl, NULL);
    if (re == NULL) {
      for (Regexp* s : subs)
        s->Decref();
      return NULL;
    }
    Regexp* m = Regexp::HaveMatch(static_cast<int>(i), Regexp::LikePerl);
    Regexp* pair[2] = {re, m};
    subs.push_back(Regexp::Concat(pair, 2, Regexp::LikePerl));
  }
  Regexp* all = Regexp::AlternateNoFactor(
      subs.data(), static_cast<int>(subs.size()), Regexp::LikePerl);
  std::unique_ptr<Prog> prog(Prog::CompileSet(all, anchor, 0));
  all->Decref();
  return prog;
}

}  // namespace

TEST(DFAHardening, NegativeMaxMemDoesNotWrapBudget) {
  const int64_t bad_budgets[] = {
      std::numeric_limits<int64_t>::min(),
      std::numeric_limits<int64_t>::min() + 1,
      std::numeric_limits<int64_t>::min() + 128,
      -1,
      0,
  };
  for (int64_t budget : bad_budgets) {
    // kManyMatch passes dfa_mem_ directly (unhalved) to DFA::DFA().
    std::unique_ptr<Prog> prog = CompileTestProg("a[ab]{8}b");
    ASSERT_TRUE(prog != NULL);
    prog->set_dfa_mem(budget);
    bool failed = false;
    EXPECT_FALSE(prog->SearchDFA("aaaaaaaaab", "aaaaaaaaab", Prog::kUnanchored,
                                 Prog::kManyMatch, NULL, &failed, NULL));
    EXPECT_TRUE(failed);

    // Reversed kLongestMatch also passes dfa_mem_ directly to DFA::DFA().
    std::unique_ptr<Prog> rprog = CompileTestProg("a[ab]{8}b", true);
    ASSERT_TRUE(rprog != NULL);
    rprog->set_dfa_mem(budget);
    failed = false;
    EXPECT_FALSE(rprog->SearchDFA("aaaaaaaaab", "aaaaaaaaab", Prog::kUnanchored,
                                  Prog::kLongestMatch, NULL, &failed, NULL));
    EXPECT_TRUE(failed);

    // Forward kFirstMatch halves dfa_mem_.
    std::unique_ptr<Prog> fprog = CompileTestProg("a[ab]{8}b");
    ASSERT_TRUE(fprog != NULL);
    fprog->set_dfa_mem(budget);
    failed = false;
    absl::string_view m;
    EXPECT_FALSE(fprog->SearchDFA("aaaaaaaaab", "aaaaaaaaab", Prog::kUnanchored,
                                  Prog::kFirstMatch, &m, &failed, NULL));
    EXPECT_TRUE(failed);
  }
}

TEST(DFAHardening, ReversedProgWithPrefixAccelDoesNotReadOOB) {
  std::unique_ptr<Prog> prog = CompileTestProg("abc.*def");
  ASSERT_TRUE(prog != NULL);
  ASSERT_TRUE(prog->can_prefix_accel());
  prog->set_reversed(true);

  std::unique_ptr<char[]> buf(new char[4]);
  memcpy(buf.get(), "xyz!", 4);
  absl::string_view text(buf.get(), 4);

  bool failed = false;
  absl::string_view match;
  EXPECT_FALSE(prog->SearchDFA(text, text, Prog::kUnanchored,
                               Prog::kLongestMatch, &match, &failed, NULL));
  EXPECT_FALSE(failed);
  EXPECT_FALSE(prog->SearchDFA(text, text, Prog::kUnanchored,
                               Prog::kFirstMatch, NULL, &failed, NULL));
  EXPECT_FALSE(failed);
}

TEST(DFAHardening, EmptyUncompiledProgFailsGracefully) {
  alignas(Prog) unsigned char raw[sizeof(Prog)];
  memset(raw, 0xAA, sizeof(raw));
  Prog* prog = new (raw) Prog();
  prog->set_dfa_mem(1 << 20);

  bool failed = false;
  absl::string_view match;
  EXPECT_FALSE(prog->SearchDFA("abc", "abc", Prog::kUnanchored,
                               Prog::kFirstMatch, &match, &failed, NULL));
  EXPECT_TRUE(failed);
  EXPECT_EQ(prog->BuildEntireDFA(Prog::kFirstMatch, NULL), 0);

  std::string min, max;
  EXPECT_FALSE(prog->PossibleMatchRange(&min, &max, 10));
  prog->~Prog();

  // Also test zero-filled default-constructed Prog.
  memset(raw, 0x00, sizeof(raw));
  prog = new (raw) Prog();
  prog->set_dfa_mem(1 << 20);
  failed = false;
  EXPECT_FALSE(prog->SearchDFA("abc", "abc", Prog::kUnanchored,
                               Prog::kLongestMatch, &match, &failed, NULL));
  EXPECT_TRUE(failed);
  EXPECT_EQ(prog->BuildEntireDFA(Prog::kLongestMatch, NULL), 0);
  EXPECT_FALSE(prog->PossibleMatchRange(&min, &max, 10));
  prog->~Prog();
}

TEST(DFAHardening, KindMismatchAndMatchesValidation) {
  // 1. Passing non-null matches with non-kManyMatch kinds must fail cleanly
  // without aborting or leaking instruction IDs into matches.
  {
    std::unique_ptr<Prog> prog = CompileTestProg("a+b+");
    ASSERT_TRUE(prog != NULL);
    SparseSet matches(100);
    bool failed = false;
    absl::string_view m;
    EXPECT_FALSE(prog->SearchDFA("aabb", "aabb", Prog::kUnanchored,
                                 Prog::kFirstMatch, &m, &failed, &matches));
    EXPECT_TRUE(failed);
    EXPECT_TRUE(matches.empty());

    failed = false;
    EXPECT_FALSE(prog->SearchDFA("aabb", "aabb", Prog::kUnanchored,
                                 Prog::kLongestMatch, &m, &failed, &matches));
    EXPECT_TRUE(failed);
    EXPECT_TRUE(matches.empty());

    failed = false;
    EXPECT_FALSE(prog->SearchDFA("aabb", "aabb", Prog::kAnchored,
                                 Prog::kFullMatch, &m, &failed, &matches));
    EXPECT_TRUE(failed);
    EXPECT_TRUE(matches.empty());
  }

  // 2. kFirstMatch followed by kManyMatch on the same Prog must detect the
  // aliased dfa_first_ kind mismatch and fail cleanly.
  {
    std::unique_ptr<Prog> prog = CompileTestProg("a+b+");
    ASSERT_TRUE(prog != NULL);
    bool failed = false;
    absl::string_view m;
    ASSERT_TRUE(prog->SearchDFA("aabb", "aabb", Prog::kUnanchored,
                                Prog::kFirstMatch, &m, &failed, NULL));
    ASSERT_FALSE(failed);

    SparseSet matches(100);
    EXPECT_FALSE(prog->SearchDFA("aabb", "aabb", Prog::kUnanchored,
                                 Prog::kManyMatch, NULL, &failed, &matches));
    EXPECT_TRUE(failed);
    EXPECT_TRUE(matches.empty());
  }

  // 3. kManyMatch followed by kFirstMatch on the same Prog must also detect
  // the kind mismatch and fail cleanly.
  {
    std::unique_ptr<Prog> prog = CompileTestProg("a+b+");
    ASSERT_TRUE(prog != NULL);
    bool failed = false;
    SparseSet matches(10);
    ASSERT_TRUE(prog->SearchDFA("aabb", "aabb", Prog::kUnanchored,
                                Prog::kManyMatch, NULL, &failed, &matches));
    ASSERT_FALSE(failed);

    absl::string_view m;
    EXPECT_FALSE(prog->SearchDFA("aabb", "aabb", Prog::kUnanchored,
                                 Prog::kFirstMatch, &m, &failed, NULL));
    EXPECT_TRUE(failed);
  }

  // 4. Undersized SparseSet in kManyMatch must never trigger OOB writes or
  // assertion aborts; in-range match IDs are still recorded cleanly.
  {
    std::unique_ptr<Prog> prog =
        CompileTestSetProg({"a", "b", "c", "d", "e"}, RE2::ANCHOR_START);
    ASSERT_TRUE(prog != NULL);
    bool failed = false;
    SparseSet small_matches(1);  // Only room for match ID 0.
    EXPECT_TRUE(prog->SearchDFA("e", "e", Prog::kAnchored, Prog::kManyMatch,
                                NULL, &failed, &small_matches));
    EXPECT_FALSE(failed);
    EXPECT_TRUE(small_matches.empty());

    EXPECT_TRUE(prog->SearchDFA("a", "a", Prog::kAnchored, Prog::kManyMatch,
                                NULL, &failed, &small_matches));
    EXPECT_FALSE(failed);
    EXPECT_EQ(small_matches.size(), 1);
    EXPECT_TRUE(small_matches.contains(0));
  }
}

TEST(DFAHardening, NullOutPointersAndNegativeMaxLen) {
  std::unique_ptr<Prog> prog = CompileTestProg("abc");
  ASSERT_TRUE(prog != NULL);

  // Null failed pointer must not dereference NULL.
  absl::string_view match;
  EXPECT_TRUE(prog->SearchDFA("xxabcyy", "xxabcyy", Prog::kUnanchored,
                              Prog::kFirstMatch, &match, NULL, NULL));
  EXPECT_EQ(match, "xxabc");
  EXPECT_FALSE(prog->SearchDFA("xyz", "xyz", Prog::kUnanchored,
                               Prog::kFirstMatch, &match, NULL, NULL));

  // PossibleMatchRange with null min/max or negative maxlen must return false.
  std::string min = "keep_min", max = "keep_max";
  EXPECT_FALSE(prog->PossibleMatchRange(NULL, &max, 10));
  EXPECT_FALSE(prog->PossibleMatchRange(&min, NULL, 10));
  EXPECT_FALSE(prog->PossibleMatchRange(&min, &max, -1));

  std::unique_ptr<Prog> nomatch = CompileTestProg("[^\\s\\S]");
  ASSERT_TRUE(nomatch != NULL);
  EXPECT_FALSE(nomatch->PossibleMatchRange(&min, &max, -1));
  EXPECT_TRUE(nomatch->PossibleMatchRange(&min, &max, 0));
  EXPECT_EQ(min, "");
  EXPECT_EQ(max, "");

#ifdef NDEBUG
  // Release-mode guards for disjoint context and null-with-nonzero-size views.
  std::unique_ptr<Prog> wb = CompileTestProg("\\ba\\b");
  ASSERT_TRUE(wb != NULL);
  std::unique_ptr<char[]> ctx_buf(new char[1]);
  ctx_buf[0] = 'x';
  std::unique_ptr<char[]> txt_buf(new char[1]);
  txt_buf[0] = 'a';
  absl::string_view ctx(ctx_buf.get(), 1);
  absl::string_view txt(txt_buf.get(), 1);
  bool failed = false;
  EXPECT_FALSE(wb->SearchDFA(txt, ctx, Prog::kUnanchored,
                             Prog::kFirstMatch, &match, &failed, NULL));
  EXPECT_FALSE(wb->SearchDFA(absl::string_view(NULL, 4),
                             absl::string_view(), Prog::kUnanchored,
                             Prog::kFirstMatch, &match, &failed, NULL));
  EXPECT_FALSE(wb->SearchDFA(txt, absl::string_view(NULL, 4), Prog::kUnanchored,
                             Prog::kFirstMatch, &match, &failed, NULL));
#endif
}

TEST(DFAHardening, DifferentialEquivalenceWithNFA) {
  const char* patterns[] = {
      "",
      ".*",
      "abc",
      "abc.*def",
      "(?i)foo|bar|baz",
      "^hello$",
      "(?m)^line[0-9]+$",
      "\\bword\\b",
      "\\Bmid\\B",
      "a+b+c?",
      "(a|aa)+b",
      "[^\\s\\S]",
      "\\Astart",
      "end\\z",
  };
  const std::string inputs[] = {
      "",
      "a",
      "abc",
      "xxabc123defyy",
      "FOO",
      "hello\nline42\nworld",
      "a word here and amida there",
      "aaabbc",
      "aaaaaaaaab",
      "start middle end",
  };

  for (const char* pat : patterns) {
    std::unique_ptr<Prog> prog = CompileTestProg(pat);
    ASSERT_TRUE(prog != NULL) << pat;
    for (const std::string& ctx_str : inputs) {
      absl::string_view ctx(ctx_str);
      // Test full text and a subwindow inside context to cover boundary flags.
      std::vector<absl::string_view> windows = {ctx};
      if (ctx.size() >= 3) {
        absl::string_view sub = ctx;
        sub.remove_prefix(1);
        sub.remove_suffix(1);
        windows.push_back(sub);
      }
      for (absl::string_view text : windows) {
        for (Prog::Anchor anchor : {Prog::kUnanchored, Prog::kAnchored}) {
          for (Prog::MatchKind kind :
               {Prog::kFirstMatch, Prog::kLongestMatch, Prog::kFullMatch}) {
            absl::string_view dfa_m;
            bool dfa_failed = false;
            bool dfa_ok = prog->SearchDFA(text, ctx, anchor, kind, &dfa_m,
                                          &dfa_failed, NULL);
            ASSERT_FALSE(dfa_failed) << pat;

            absl::string_view nfa_m;
            bool nfa_ok = prog->SearchNFA(text, ctx, anchor, kind, &nfa_m, 1);
            EXPECT_EQ(dfa_ok, nfa_ok) << pat << " on " << text;
            if (dfa_ok && nfa_ok) {
              // DFA sets match0 to [text.begin(), match.end()).
              EXPECT_EQ(dfa_m.data(), text.data()) << pat;
              EXPECT_EQ(dfa_m.size(),
                        static_cast<size_t>(nfa_m.data() - text.data()) +
                            nfa_m.size())
                  << pat << " on " << text;
            }
          }
        }
      }
    }
  }

  // Verify reverse DFA matches start offset of anchored forward matches.
  std::unique_ptr<Prog> fwd = CompileTestProg("foo[0-9]+bar");
  std::unique_ptr<Prog> rev = CompileTestProg("foo[0-9]+bar", true);
  ASSERT_TRUE(fwd != NULL && rev != NULL);
  const std::string hay = "prefix foo12345bar suffix";
  absl::string_view fwd_m, rev_m;
  bool failed = false;
  ASSERT_TRUE(fwd->SearchDFA(hay, hay, Prog::kUnanchored, Prog::kFirstMatch,
                             &fwd_m, &failed, NULL));
  ASSERT_FALSE(failed);
  EXPECT_EQ(fwd_m, "prefix foo12345bar");
  ASSERT_TRUE(rev->SearchDFA(fwd_m, hay, Prog::kAnchored, Prog::kLongestMatch,
                             &rev_m, &failed, NULL));
  ASSERT_FALSE(failed);
  EXPECT_EQ(rev_m, "foo12345bar");
}

}  // namespace re2
