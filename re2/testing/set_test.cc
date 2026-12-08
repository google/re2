// Copyright 2010 The RE2 Authors.  All Rights Reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

#include "re2/set.h"

#include <stddef.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "re2/re2.h"

namespace re2 {

TEST(Set, Unanchored) {
  RE2::Set s(RE2::DefaultOptions, RE2::UNANCHORED);

  ASSERT_EQ(s.Size(), 0);
  ASSERT_EQ(s.Add("foo", NULL), 0);
  ASSERT_EQ(s.Size(), 1);
  ASSERT_EQ(s.Add("(", NULL), -1);
  ASSERT_EQ(s.Size(), 1);
  ASSERT_EQ(s.Add("bar", NULL), 1);
  ASSERT_EQ(s.Size(), 2);
  ASSERT_EQ(s.Compile(), true);
  ASSERT_EQ(s.Size(), 2);

  ASSERT_EQ(s.Match("foobar", NULL), true);
  ASSERT_EQ(s.Match("fooba", NULL), true);
  ASSERT_EQ(s.Match("oobar", NULL), true);

  std::vector<int> v;
  ASSERT_EQ(s.Match("foobar", &v), true);
  ASSERT_EQ(v.size(), size_t{2});
  ASSERT_EQ(v[0], 0);
  ASSERT_EQ(v[1], 1);

  ASSERT_EQ(s.Match("fooba", &v), true);
  ASSERT_EQ(v.size(), size_t{1});
  ASSERT_EQ(v[0], 0);

  ASSERT_EQ(s.Match("oobar", &v), true);
  ASSERT_EQ(v.size(), size_t{1});
  ASSERT_EQ(v[0], 1);
}

TEST(Set, UnanchoredFactored) {
  RE2::Set s(RE2::DefaultOptions, RE2::UNANCHORED);

  ASSERT_EQ(s.Add("foo", NULL), 0);
  ASSERT_EQ(s.Add("(", NULL), -1);
  ASSERT_EQ(s.Add("foobar", NULL), 1);
  ASSERT_EQ(s.Compile(), true);

  ASSERT_EQ(s.Match("foobar", NULL), true);
  ASSERT_EQ(s.Match("obarfoobaroo", NULL), true);
  ASSERT_EQ(s.Match("fooba", NULL), true);
  ASSERT_EQ(s.Match("oobar", NULL), false);

  std::vector<int> v;
  ASSERT_EQ(s.Match("foobar", &v), true);
  ASSERT_EQ(v.size(), size_t{2});
  ASSERT_EQ(v[0], 0);
  ASSERT_EQ(v[1], 1);

  ASSERT_EQ(s.Match("obarfoobaroo", &v), true);
  ASSERT_EQ(v.size(), size_t{2});
  ASSERT_EQ(v[0], 0);
  ASSERT_EQ(v[1], 1);

  ASSERT_EQ(s.Match("fooba", &v), true);
  ASSERT_EQ(v.size(), size_t{1});
  ASSERT_EQ(v[0], 0);

  ASSERT_EQ(s.Match("oobar", &v), false);
  ASSERT_EQ(v.size(), size_t{0});
}

TEST(Set, UnanchoredDollar) {
  RE2::Set s(RE2::DefaultOptions, RE2::UNANCHORED);

  ASSERT_EQ(s.Add("foo$", NULL), 0);
  ASSERT_EQ(s.Compile(), true);

  ASSERT_EQ(s.Match("foo", NULL), true);
  ASSERT_EQ(s.Match("foobar", NULL), false);

  std::vector<int> v;
  ASSERT_EQ(s.Match("foo", &v), true);
  ASSERT_EQ(v.size(), size_t{1});
  ASSERT_EQ(v[0], 0);

  ASSERT_EQ(s.Match("foobar", &v), false);
  ASSERT_EQ(v.size(), size_t{0});
}

TEST(Set, UnanchoredWordBoundary) {
  RE2::Set s(RE2::DefaultOptions, RE2::UNANCHORED);

  ASSERT_EQ(s.Add("foo\\b", NULL), 0);
  ASSERT_EQ(s.Compile(), true);

  ASSERT_EQ(s.Match("foo", NULL), true);
  ASSERT_EQ(s.Match("foobar", NULL), false);
  ASSERT_EQ(s.Match("foo bar", NULL), true);

  std::vector<int> v;
  ASSERT_EQ(s.Match("foo", &v), true);
  ASSERT_EQ(v.size(), size_t{1});
  ASSERT_EQ(v[0], 0);

  ASSERT_EQ(s.Match("foobar", &v), false);
  ASSERT_EQ(v.size(), size_t{0});

  ASSERT_EQ(s.Match("foo bar", &v), true);
  ASSERT_EQ(v.size(), size_t{1});
  ASSERT_EQ(v[0], 0);
}

TEST(Set, Anchored) {
  RE2::Set s(RE2::DefaultOptions, RE2::ANCHOR_BOTH);

  ASSERT_EQ(s.Add("foo", NULL), 0);
  ASSERT_EQ(s.Add("(", NULL), -1);
  ASSERT_EQ(s.Add("bar", NULL), 1);
  ASSERT_EQ(s.Compile(), true);

  ASSERT_EQ(s.Match("foobar", NULL), false);
  ASSERT_EQ(s.Match("fooba", NULL), false);
  ASSERT_EQ(s.Match("oobar", NULL), false);
  ASSERT_EQ(s.Match("foo", NULL), true);
  ASSERT_EQ(s.Match("bar", NULL), true);

  std::vector<int> v;
  ASSERT_EQ(s.Match("foobar", &v), false);
  ASSERT_EQ(v.size(), size_t{0});

  ASSERT_EQ(s.Match("fooba", &v), false);
  ASSERT_EQ(v.size(), size_t{0});

  ASSERT_EQ(s.Match("oobar", &v), false);
  ASSERT_EQ(v.size(), size_t{0});

  ASSERT_EQ(s.Match("foo", &v), true);
  ASSERT_EQ(v.size(), size_t{1});
  ASSERT_EQ(v[0], 0);

  ASSERT_EQ(s.Match("bar", &v), true);
  ASSERT_EQ(v.size(), size_t{1});
  ASSERT_EQ(v[0], 1);
}

TEST(Set, EmptyUnanchored) {
  RE2::Set s(RE2::DefaultOptions, RE2::UNANCHORED);

  ASSERT_EQ(s.Compile(), true);

  ASSERT_EQ(s.Match("", NULL), false);
  ASSERT_EQ(s.Match("foobar", NULL), false);

  std::vector<int> v;
  ASSERT_EQ(s.Match("", &v), false);
  ASSERT_EQ(v.size(), size_t{0});

  ASSERT_EQ(s.Match("foobar", &v), false);
  ASSERT_EQ(v.size(), size_t{0});
}

TEST(Set, EmptyAnchored) {
  RE2::Set s(RE2::DefaultOptions, RE2::ANCHOR_BOTH);

  ASSERT_EQ(s.Compile(), true);

  ASSERT_EQ(s.Match("", NULL), false);
  ASSERT_EQ(s.Match("foobar", NULL), false);

  std::vector<int> v;
  ASSERT_EQ(s.Match("", &v), false);
  ASSERT_EQ(v.size(), size_t{0});

  ASSERT_EQ(s.Match("foobar", &v), false);
  ASSERT_EQ(v.size(), size_t{0});
}

TEST(Set, Prefix) {
  RE2::Set s(RE2::DefaultOptions, RE2::ANCHOR_BOTH);

  ASSERT_EQ(s.Add("/prefix/\\d*", NULL), 0);
  ASSERT_EQ(s.Compile(), true);

  ASSERT_EQ(s.Match("/prefix", NULL), false);
  ASSERT_EQ(s.Match("/prefix/", NULL), true);
  ASSERT_EQ(s.Match("/prefix/42", NULL), true);

  std::vector<int> v;
  ASSERT_EQ(s.Match("/prefix", &v), false);
  ASSERT_EQ(v.size(), size_t{0});

  ASSERT_EQ(s.Match("/prefix/", &v), true);
  ASSERT_EQ(v.size(), size_t{1});
  ASSERT_EQ(v[0], 0);

  ASSERT_EQ(s.Match("/prefix/42", &v), true);
  ASSERT_EQ(v.size(), size_t{1});
  ASSERT_EQ(v[0], 0);
}

namespace {

int g_failure_hook_calls = 0;
const RE2* g_failure_hook_context = NULL;
std::string g_failure_hook_pattern;

void ResetHookState() {
  g_failure_hook_calls = 0;
  g_failure_hook_context = NULL;
  g_failure_hook_pattern.clear();
}

void RecordDFASearchFailure(const hooks::DFASearchFailure&) {
  ++g_failure_hook_calls;
#ifdef RE2_HAVE_THREAD_LOCAL
  g_failure_hook_context = hooks::context;
  if (hooks::context != NULL)
    g_failure_hook_pattern = hooks::context->pattern();
#endif
}

struct ScopedDFASearchFailureHook {
  explicit ScopedDFASearchFailureHook(hooks::DFASearchFailureCallback* cb)
      : prev_(hooks::GetDFASearchFailureHook()) {
    hooks::SetDFASearchFailureHook(cb);
  }
  ~ScopedDFASearchFailureHook() {
    hooks::SetDFASearchFailureHook(prev_);
#ifdef RE2_HAVE_THREAD_LOCAL
    hooks::context = NULL;
#endif
  }
  hooks::DFASearchFailureCallback* prev_;
};

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void MatchWithStackRE2() {
  RE2 local("hello (\\w+)");
  ASSERT_TRUE(RE2::FullMatch("hello world", local));
}

}  // namespace

TEST(Set, CompileClearsDanglingHookContext) {
  ScopedDFASearchFailureHook hook(&RecordDFASearchFailure);

  // Heap-allocated RE2 destroyed before RE2::Set::Compile() triggers the
  // internal SearchDFA memory probe failure.
  ResetHookState();
  {
    std::unique_ptr<RE2> re(new RE2("hello (\\w+)"));
    ASSERT_TRUE(RE2::FullMatch("hello world", *re));
  }
#ifdef RE2_HAVE_THREAD_LOCAL
  EXPECT_EQ(hooks::context, nullptr);
#endif
  {
    RE2::Options opts;
    opts.set_max_mem(1024);
    opts.set_log_errors(false);
    RE2::Set s(opts, RE2::UNANCHORED);
    ASSERT_EQ(s.Add("a[ab]{6}b", NULL), 0);
    EXPECT_FALSE(s.Compile());
  }
  EXPECT_EQ(g_failure_hook_calls, 1);
  EXPECT_EQ(g_failure_hook_context, nullptr);
  EXPECT_TRUE(g_failure_hook_pattern.empty());

  // Stack-allocated RE2 destroyed on helper return before RE2::Set::Compile().
  ResetHookState();
  MatchWithStackRE2();
#ifdef RE2_HAVE_THREAD_LOCAL
  EXPECT_EQ(hooks::context, nullptr);
#endif
  {
    RE2::Options opts;
    opts.set_max_mem(1024);
    opts.set_log_errors(false);
    RE2::Set s(opts, RE2::UNANCHORED);
    ASSERT_EQ(s.Add("a[ab]{6}b", NULL), 0);
    EXPECT_FALSE(s.Compile());
  }
  EXPECT_EQ(g_failure_hook_calls, 1);
  EXPECT_EQ(g_failure_hook_context, nullptr);
  EXPECT_TRUE(g_failure_hook_pattern.empty());

  // Live unrelated RE2 must not leak into hooks::context after Match() returns
  // on any return path, nor during a subsequent RE2::Set::Compile().
  RE2 live("hello (\\w+)");
  ASSERT_TRUE(RE2::FullMatch("hello world", live));
#ifdef RE2_HAVE_THREAD_LOCAL
  EXPECT_EQ(hooks::context, nullptr);
#endif
  ASSERT_FALSE(RE2::FullMatch("goodbye", live));
#ifdef RE2_HAVE_THREAD_LOCAL
  EXPECT_EQ(hooks::context, nullptr);
#endif
  ASSERT_TRUE(RE2::PartialMatch("xx hello world yy", live));
#ifdef RE2_HAVE_THREAD_LOCAL
  EXPECT_EQ(hooks::context, nullptr);
#endif
  ASSERT_FALSE(RE2::PartialMatch("zzz", live));
#ifdef RE2_HAVE_THREAD_LOCAL
  EXPECT_EQ(hooks::context, nullptr);
#endif

  ResetHookState();
  {
    RE2::Options opts;
    opts.set_max_mem(1024);
    opts.set_log_errors(false);
    RE2::Set s(opts, RE2::UNANCHORED);
    ASSERT_EQ(s.Add("a[ab]{6}b", NULL), 0);
    EXPECT_FALSE(s.Compile());
  }
  EXPECT_EQ(g_failure_hook_calls, 1);
  EXPECT_EQ(g_failure_hook_context, nullptr);
  EXPECT_TRUE(g_failure_hook_pattern.empty());

#ifdef RE2_HAVE_THREAD_LOCAL
  // Even if hooks::context is non-null on entry to RE2::Set::Compile(),
  // Compiler::CompileSet() must clear it before its SearchDFA probe.
  ResetHookState();
  hooks::context = &live;
  {
    RE2::Options opts;
    opts.set_max_mem(1024);
    opts.set_log_errors(false);
    RE2::Set s(opts, RE2::UNANCHORED);
    ASSERT_EQ(s.Add("a[ab]{6}b", NULL), 0);
    EXPECT_FALSE(s.Compile());
  }
  EXPECT_EQ(g_failure_hook_calls, 1);
  EXPECT_EQ(g_failure_hook_context, nullptr);
  EXPECT_TRUE(g_failure_hook_pattern.empty());
  EXPECT_EQ(hooks::context, nullptr);
#endif
}

TEST(Set, MatchHookContextPreservedAndBenignCompileSucceeds) {
  ScopedDFASearchFailureHook hook(&RecordDFASearchFailure);

  // During RE2::Match(), a DFA search failure hook still sees the matching RE2
  // as hooks::context, and hooks::context is cleared once Match() returns.
  ResetHookState();
  {
    RE2::Options opts;
    opts.set_max_mem(2048);
    opts.set_log_errors(false);
    RE2 re("a[ab]{10}b", opts);
    ASSERT_TRUE(re.ok());
    ASSERT_TRUE(RE2::PartialMatch("xx aabababababbb yy", re));
    EXPECT_GE(g_failure_hook_calls, 1);
#ifdef RE2_HAVE_THREAD_LOCAL
    EXPECT_EQ(g_failure_hook_context, &re);
    EXPECT_EQ(g_failure_hook_pattern, re.pattern());
    EXPECT_EQ(hooks::context, nullptr);
#endif
  }

  // Benign control: normal RE2::Set::Compile() and Match() after a destroyed
  // RE2 succeed without firing the failure hook.
  ResetHookState();
  {
    std::unique_ptr<RE2> re(new RE2("hello (\\w+)"));
    ASSERT_TRUE(RE2::FullMatch("hello world", *re));
  }
  RE2::Set s(RE2::DefaultOptions, RE2::UNANCHORED);
  ASSERT_EQ(s.Add("foo", NULL), 0);
  ASSERT_EQ(s.Add("bar", NULL), 1);
  ASSERT_TRUE(s.Compile());
  EXPECT_EQ(g_failure_hook_calls, 0);
  std::vector<int> v;
  ASSERT_TRUE(s.Match("foobar", &v));
  ASSERT_EQ(v.size(), size_t{2});
  EXPECT_EQ(v[0], 0);
  EXPECT_EQ(v[1], 1);
}

TEST(Set, MoveSemantics) {
  RE2::Set s1(RE2::DefaultOptions, RE2::UNANCHORED);
  ASSERT_EQ(s1.Add("foo\\d+", NULL), 0);
  ASSERT_EQ(s1.Compile(), true);
  ASSERT_EQ(s1.Match("abc foo1 xyz", NULL), true);
  ASSERT_EQ(s1.Match("abc bar2 xyz", NULL), false);

  // The moved-to object should do what the moved-from object did.
  RE2::Set s2 = std::move(s1);
  ASSERT_EQ(s2.Match("abc foo1 xyz", NULL), true);
  ASSERT_EQ(s2.Match("abc bar2 xyz", NULL), false);

  // The moved-from object should have been reset and be reusable.
  ASSERT_EQ(s1.Add("bar\\d+", NULL), 0);
  ASSERT_EQ(s1.Compile(), true);
  ASSERT_EQ(s1.Match("abc foo1 xyz", NULL), false);
  ASSERT_EQ(s1.Match("abc bar2 xyz", NULL), true);

  // Verify that "overwriting" works and also doesn't leak memory.
  // (The latter will need a leak detector such as LeakSanitizer.)
  s1 = std::move(s2);
  ASSERT_EQ(s1.Match("abc foo1 xyz", NULL), true);
  ASSERT_EQ(s1.Match("abc bar2 xyz", NULL), false);
}

}  // namespace re2
