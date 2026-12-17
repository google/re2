// Copyright 2006 The RE2 Authors.  All Rights Reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

// Test parse.cc, dump.cc, and tostring.cc.

#include "re2/regexp.h"

#include <stddef.h>

#include <map>
#include <string>
#include <vector>

#include "gtest/gtest.h"

namespace re2 {

// Test that overflowed ref counts work.
TEST(Regexp, BigRef) {
  Regexp* re;
  re = Regexp::Parse("x", Regexp::NoParseFlags, NULL);
  for (int i = 0; i < 100000; i++)
    re->Incref();
  for (int i = 0; i < 100000; i++)
    re->Decref();
  ASSERT_EQ(re->Ref(), 1);
  re->Decref();
}

// Test that very large Concats work.
// Depends on overflowed ref counts working.
TEST(Regexp, BigConcat) {
  Regexp* x;
  x = Regexp::Parse("x", Regexp::NoParseFlags, NULL);
  std::vector<Regexp*> v(90000, x);  // ToString bails out at 100000
  for (size_t i = 0; i < v.size(); i++)
    x->Incref();
  ASSERT_EQ(x->Ref(), 1 + static_cast<int>(v.size())) << x->Ref();
  Regexp* re = Regexp::Concat(v.data(), static_cast<int>(v.size()),
                              Regexp::NoParseFlags);
  ASSERT_EQ(re->ToString(), std::string(v.size(), 'x'));
  re->Decref();
  ASSERT_EQ(x->Ref(), 1) << x->Ref();
  x->Decref();
}

TEST(Regexp, NamedCaptures) {
  Regexp* x;
  RegexpStatus status;
  x = Regexp::Parse(
      "(?P<g1>a+)|(e)(?P<g2>w*)+(?P<g1>b+)", Regexp::PerlX, &status);
  EXPECT_TRUE(status.ok());
  EXPECT_EQ(4, x->NumCaptures());
  const std::map<std::string, int>* have = x->NamedCaptures();
  EXPECT_TRUE(have != NULL);
  // there are only two named groups in the regexp: 'g1' and 'g2'.
  EXPECT_EQ(size_t{2}, have->size());
  std::map<std::string, int> want;
  want["g1"] = 1;
  want["g2"] = 3;
  EXPECT_EQ(want, *have);
  x->Decref();
  delete have;
}

TEST(Regexp, CaptureNames) {
  Regexp* x;
  RegexpStatus status;
  x = Regexp::Parse(
      "(?P<g1>a+)|(e)(?P<g2>w*)+(?P<g1>b+)", Regexp::PerlX, &status);
  EXPECT_TRUE(status.ok());
  EXPECT_EQ(4, x->NumCaptures());
  const std::map<int, std::string>* have = x->CaptureNames();
  EXPECT_TRUE(have != NULL);
  EXPECT_EQ(size_t{3}, have->size());
  std::map<int, std::string> want;
  want[1] = "g1";
  want[3] = "g2";
  want[4] = "g1";

  EXPECT_EQ(want, *have);
  x->Decref();
  delete have;
}

TEST(Regexp, FactorAlternationSharedSubChild) {
  Regexp* shared = Regexp::Parse("b", Regexp::NoParseFlags, NULL);
  ASSERT_TRUE(shared != NULL);
  Regexp* a1 = Regexp::Parse("a", Regexp::NoParseFlags, NULL);
  ASSERT_TRUE(a1 != NULL);
  Regexp* c1_subs[2] = {a1, shared->Incref()};
  Regexp* c1 = Regexp::Concat(c1_subs, 2, Regexp::NoParseFlags);
  Regexp* c2 = Regexp::Parse("ac", Regexp::NoParseFlags, NULL);
  ASSERT_TRUE(c2 != NULL);
  Regexp* alt_subs[2] = {c1, c2};
  Regexp* alt = Regexp::Alternate(alt_subs, 2, Regexp::NoParseFlags);
  ASSERT_TRUE(alt != NULL);
  EXPECT_EQ(alt->ToString(), "a[b-c]");
  // Factoring must not invalidate or free the caller's reference to shared.
  EXPECT_EQ(shared->ToString(), "b");
  EXPECT_EQ(shared->Ref(), 1);
  alt->Decref();
  shared->Decref();
}

TEST(Regexp, FactorAlternationSharedSubChildOverflowRef) {
  Regexp* shared = Regexp::Parse("(b)", Regexp::NoParseFlags, NULL);
  ASSERT_TRUE(shared != NULL);
  // Push shared into the overflow ref_map (ref_ == kMaxRef).
  constexpr int kExtraRefs = 70000;
  for (int i = 0; i < kExtraRefs; i++)
    shared->Incref();
  Regexp* a1 = Regexp::Parse("a", Regexp::NoParseFlags, NULL);
  ASSERT_TRUE(a1 != NULL);
  Regexp* c1_subs[2] = {a1, shared->Incref()};
  Regexp* c1 = Regexp::Concat(c1_subs, 2, Regexp::NoParseFlags);
  Regexp* c2 = Regexp::Parse("a(c)", Regexp::NoParseFlags, NULL);
  ASSERT_TRUE(c2 != NULL);
  Regexp* alt_subs[2] = {c1, c2};
  Regexp* alt = Regexp::Alternate(alt_subs, 2, Regexp::NoParseFlags);
  ASSERT_TRUE(alt != NULL);
  EXPECT_EQ(alt->ToString(), "a(?:(b)|(c))");
  EXPECT_EQ(shared->ToString(), "(b)");
  EXPECT_EQ(shared->Ref(), 2 + kExtraRefs);
  alt->Decref();
  EXPECT_EQ(shared->Ref(), 1 + kExtraRefs);
  for (int i = 0; i < kExtraRefs; i++)
    shared->Decref();
  EXPECT_EQ(shared->Ref(), 1);
  shared->Decref();
}

TEST(Regexp, FactorAlternationSharedConcatLeadingString) {
  Regexp* r = Regexp::Parse("(?:a(b)){2}", Regexp::LikePerl, NULL);
  ASSERT_TRUE(r != NULL);
  Regexp* s = r->Simplify();
  r->Decref();
  ASSERT_TRUE(s != NULL);
  ASSERT_EQ(s->op(), kRegexpConcat);
  ASSERT_EQ(s->nsub(), 2);
  // Both children point to the same shared Concat(a, (b)).
  EXPECT_EQ(s->sub()[0], s->sub()[1]);
  EXPECT_GT(s->sub()[0]->Ref(), 1);

  Regexp* alt_subs[2] = {s->sub()[0]->Incref(), s->sub()[1]->Incref()};
  Regexp* alt = Regexp::Alternate(alt_subs, 2, Regexp::LikePerl);
  ASSERT_TRUE(alt != NULL);
  EXPECT_EQ(alt->ToString(), "a(?:(b)|(b))");
  // Original simplified DAG must remain intact.
  EXPECT_EQ(s->ToString(), "a(b)a(b)");
  alt->Decref();
  s->Decref();
}

TEST(Regexp, FactorAlternationSharedLiteralString) {
  // Partial prefix removal (leaves single literal) on shared LiteralString.
  {
    Regexp* shared = Regexp::Parse("abc", Regexp::NoParseFlags, NULL);
    ASSERT_TRUE(shared != NULL);
    Regexp* other = Regexp::Parse("abd", Regexp::NoParseFlags, NULL);
    ASSERT_TRUE(other != NULL);
    Regexp* alt_subs[2] = {shared->Incref(), other};
    Regexp* alt = Regexp::Alternate(alt_subs, 2, Regexp::NoParseFlags);
    ASSERT_TRUE(alt != NULL);
    EXPECT_EQ(alt->ToString(), "ab[c-d]");
    // Shared LiteralString must remain untouched.
    EXPECT_EQ(shared->ToString(), "abc");
    EXPECT_EQ(shared->Ref(), 1);
    alt->Decref();
    shared->Decref();
  }

  // Full prefix removal and multi-rune remainder on shared LiteralString.
  {
    Regexp* shared = Regexp::Parse("abcd", Regexp::NoParseFlags, NULL);
    ASSERT_TRUE(shared != NULL);
    Regexp* other = Regexp::Parse("abef", Regexp::NoParseFlags, NULL);
    ASSERT_TRUE(other != NULL);
    Regexp* alt_subs[2] = {shared->Incref(), other};
    Regexp* alt = Regexp::Alternate(alt_subs, 2, Regexp::NoParseFlags);
    ASSERT_TRUE(alt != NULL);
    EXPECT_EQ(alt->ToString(), "ab(?:cd|ef)");
    EXPECT_EQ(shared->ToString(), "abcd");
    EXPECT_EQ(shared->Ref(), 1);
    alt->Decref();
    shared->Decref();
  }

  // Shared 3-child Concat starting with literal string.
  {
    Regexp* c1 = Regexp::Parse("ab(c)(d)", Regexp::NoParseFlags, NULL);
    Regexp* c2 = Regexp::Parse("ab(e)", Regexp::NoParseFlags, NULL);
    ASSERT_TRUE(c1 != NULL && c2 != NULL);
    Regexp* alt_subs[2] = {c1->Incref(), c2};
    Regexp* alt = Regexp::Alternate(alt_subs, 2, Regexp::NoParseFlags);
    ASSERT_TRUE(alt != NULL);
    EXPECT_EQ(alt->ToString(), "ab(?:(c)(d)|(e))");
    EXPECT_EQ(c1->ToString(), "ab(c)(d)");
    EXPECT_EQ(c1->Ref(), 1);
    alt->Decref();
    c1->Decref();
  }
}

TEST(Regexp, FactorAlternationSharedConcatLeadingRegexp) {
  // 2-child shared Concat: Round 2 factors common leading [a-z].
  {
    Regexp* c1 = Regexp::Parse("[a-z]x", Regexp::NoParseFlags, NULL);
    Regexp* c2 = Regexp::Parse("[a-z]y", Regexp::NoParseFlags, NULL);
    ASSERT_TRUE(c1 != NULL && c2 != NULL);
    Regexp* alt_subs[2] = {c1->Incref(), c2};
    Regexp* alt = Regexp::Alternate(alt_subs, 2, Regexp::NoParseFlags);
    ASSERT_TRUE(alt != NULL);
    EXPECT_EQ(alt->ToString(), "[a-z][x-y]");
    EXPECT_EQ(c1->ToString(), "[a-z]x");
    EXPECT_EQ(c1->Ref(), 1);
    alt->Decref();
    c1->Decref();
  }

  // 3-child shared Concat passed twice into Alternate.
  {
    Regexp* c1 = Regexp::Parse("[a-z](b)(c)", Regexp::NoParseFlags, NULL);
    ASSERT_TRUE(c1 != NULL);
    Regexp* alt_subs[2] = {c1->Incref(), c1->Incref()};
    Regexp* alt = Regexp::Alternate(alt_subs, 2, Regexp::NoParseFlags);
    ASSERT_TRUE(alt != NULL);
    EXPECT_EQ(alt->ToString(), "[a-z](?:(b)(c)|(b)(c))");
    EXPECT_EQ(c1->ToString(), "[a-z](b)(c)");
    EXPECT_EQ(c1->Ref(), 1);
    alt->Decref();
    c1->Decref();
  }
}

TEST(Regexp, FactorAlternationDeepNestedConcat) {
  Regexp* a = Regexp::Parse("a", Regexp::NoParseFlags, NULL);
  Regexp* b = Regexp::Parse("b", Regexp::NoParseFlags, NULL);
  ASSERT_TRUE(a != NULL && b != NULL);
  Regexp* c = a;
  for (int i = 0; i < 6; i++) {
    Regexp* pair[2] = {c, b->Incref()};
    c = Regexp::Concat(pair, 2, Regexp::NoParseFlags);
  }
  b->Decref();
  Regexp* c2 = Regexp::Parse("az", Regexp::NoParseFlags, NULL);
  ASSERT_TRUE(c2 != NULL);
  Regexp* alt_subs[2] = {c, c2};
  Regexp* alt = Regexp::Alternate(alt_subs, 2, Regexp::NoParseFlags);
  ASSERT_TRUE(alt != NULL);
  EXPECT_EQ(alt->ToString(), "a(?:bbbbbb|z)");
  alt->Decref();
}

TEST(Regexp, ToStringTruncatedAlternate) {
  // 99,999 nested {1} repeats place the inner alternation right at
  // ToStringWalker's 100,000-visit cutoff so its children are short-visited.
  std::string pat;
  pat.reserve(7 * 99999 + 7);
  for (int i = 0; i < 99999; i++)
    pat += "(?:";
  pat += "(a)|(b)";
  for (int i = 0; i < 99999; i++)
    pat += "){1}";
  RegexpStatus status;
  Regexp* re = Regexp::Parse(pat, Regexp::LikePerl, &status);
  ASSERT_TRUE(re != NULL) << status.Text();
  std::string s = re->ToString();
  EXPECT_FALSE(s.empty());
  EXPECT_NE(s.find(" [truncated]"), std::string::npos);
  re->Decref();
}

}  // namespace re2
