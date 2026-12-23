// Copyright 2007 The RE2 Authors.  All Rights Reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

// Compiled regular expression representation.
// Tested by compile_test.cc

#include "re2/prog.h"

#include <stddef.h>
#include <stdint.h>

#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/absl_check.h"
#include "absl/log/absl_log.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "re2/bitmap256.h"
#include "re2/pod_array.h"
#include "re2/sparse_array.h"
#include "re2/sparse_set.h"

#if defined(__AVX2__)
#include <immintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#endif

namespace re2 {

// Constructors per Inst opcode

void Prog::Inst::InitAlt(uint32_t out, uint32_t out1) {
  ABSL_DCHECK_EQ(out_opcode_, uint32_t{0});
  set_out_opcode(out, kInstAlt);
  out1_ = out1;
}

void Prog::Inst::InitByteRange(int lo, int hi, int foldcase, uint32_t out) {
  ABSL_DCHECK_EQ(out_opcode_, uint32_t{0});
  set_out_opcode(out, kInstByteRange);
  lo_ = static_cast<uint8_t>(lo & 0xFF);
  hi_ = static_cast<uint8_t>(hi & 0xFF);
  hint_foldcase_ = static_cast<uint16_t>(foldcase & 1);
}

void Prog::Inst::InitCapture(int cap, uint32_t out) {
  ABSL_DCHECK_EQ(out_opcode_, uint32_t{0});
  set_out_opcode(out, kInstCapture);
  cap_ = cap;
}

void Prog::Inst::InitEmptyWidth(EmptyOp empty, uint32_t out) {
  ABSL_DCHECK_EQ(out_opcode_, uint32_t{0});
  set_out_opcode(out, kInstEmptyWidth);
  empty_ = empty;
}

void Prog::Inst::InitMatch(int32_t id) {
  ABSL_DCHECK_EQ(out_opcode_, uint32_t{0});
  set_opcode(kInstMatch);
  match_id_ = id;
}

void Prog::Inst::InitNop(uint32_t out) {
  ABSL_DCHECK_EQ(out_opcode_, uint32_t{0});
  set_out_opcode(out, kInstNop);
}

void Prog::Inst::InitFail() {
  ABSL_DCHECK_EQ(out_opcode_, uint32_t{0});
  set_opcode(kInstFail);
}

std::string Prog::Inst::Dump() {
  switch (opcode()) {
    default:
      return absl::StrFormat("opcode %d", static_cast<int>(opcode()));

    case kInstAlt:
      return absl::StrFormat("alt -> %d | %d", out(), out1_);

    case kInstAltMatch:
      return absl::StrFormat("altmatch -> %d | %d", out(), out1_);

    case kInstByteRange:
      return absl::StrFormat("byte%s [%02x-%02x] %d -> %d",
                             foldcase() ? "/i" : "",
                             lo_, hi_, hint(), out());

    case kInstCapture:
      return absl::StrFormat("capture %d -> %d", cap_, out());

    case kInstEmptyWidth:
      return absl::StrFormat("emptywidth %#x -> %d",
                             static_cast<int>(empty_), out());

    case kInstMatch:
      return absl::StrFormat("match! %d", match_id());

    case kInstNop:
      return absl::StrFormat("nop -> %d", out());

    case kInstFail:
      return absl::StrFormat("fail");
  }
}

Prog::Prog()
  : anchor_start_(false),
    anchor_end_(false),
    reversed_(false),
    did_flatten_(false),
    did_onepass_(false),
    start_(0),
    start_unanchored_(0),
    size_(0),
    bytemap_range_(0),
    prefix_foldcase_(false),
    prefix_size_(0),
    list_count_(0),
    bit_state_text_max_size_(0),
    dfa_mem_(0),
    dfa_first_(NULL),
    dfa_longest_(NULL) {
}

Prog::~Prog() {
  DeleteDFA(dfa_longest_);
  DeleteDFA(dfa_first_);
}

typedef SparseSet Workq;

static inline void AddToQueue(Workq* q, int id) {
  if (id != 0)
    q->insert(id);
}

static std::string ProgToString(Prog* prog, Workq* q) {
  std::string s;
  for (size_t i = 0; i < static_cast<size_t>(q->size()); ++i) {
    int id = absl::MakeConstSpan(
        q->begin(), static_cast<size_t>(q->size()))[i];
    Prog::Inst* ip = prog->inst(id);
    s += absl::StrFormat("%d. %s\n", id, ip->Dump());
    AddToQueue(q, ip->out());
    if (ip->opcode() == kInstAlt || ip->opcode() == kInstAltMatch)
      AddToQueue(q, ip->out1());
  }
  return s;
}

static std::string FlattenedProgToString(Prog* prog, int start) {
  std::string s;
  for (int id = start; id < prog->size(); id++) {
    Prog::Inst* ip = prog->inst(id);
    if (ip->last())
      s += absl::StrFormat("%d. %s\n", id, ip->Dump());
    else
      s += absl::StrFormat("%d+ %s\n", id, ip->Dump());
  }
  return s;
}

std::string Prog::Dump() {
  if (size_ <= 0)
    return "";
  if (did_flatten_)
    return FlattenedProgToString(this, start_);

  Workq q(size_);
  AddToQueue(&q, start_);
  return ProgToString(this, &q);
}

std::string Prog::DumpUnanchored() {
  if (size_ <= 0)
    return "";
  if (did_flatten_)
    return FlattenedProgToString(this, start_unanchored_);

  Workq q(size_);
  AddToQueue(&q, start_unanchored_);
  return ProgToString(this, &q);
}

std::string Prog::DumpByteMap() {
  absl::Span<const uint8_t> bytemap(bytemap_);
  std::string map;
  for (size_t c = 0; c < bytemap.size(); c++) {
    int b = bytemap[c];
    size_t lo = c;
    while (c < bytemap.size() - 1 && bytemap[c + 1] == b)
      c++;
    size_t hi = c;
    map += absl::StrFormat("[%02x-%02x] -> %d\n",
                           static_cast<unsigned int>(lo),
                           static_cast<unsigned int>(hi), b);
  }
  return map;
}

// Is ip a guaranteed match at end of text, perhaps after some capturing?
static bool IsMatch(Prog* prog, Prog::Inst* ip) {
  for (;;) {
    switch (ip->opcode()) {
      default:
        ABSL_LOG(DFATAL) << "Unexpected opcode in IsMatch: " << ip->opcode();
        return false;

      case kInstAlt:
      case kInstAltMatch:
      case kInstByteRange:
      case kInstFail:
      case kInstEmptyWidth:
        return false;

      case kInstCapture:
      case kInstNop:
        ip = prog->inst(ip->out());
        break;

      case kInstMatch:
        return true;
    }
  }
}

// Peep-hole optimizer.
void Prog::Optimize() {
  if (size_ <= 0)
    return;

  Workq q(size_);

  // Eliminate nops.  Most are taken out during compilation
  // but a few are hard to avoid.
  q.clear();
  AddToQueue(&q, start_);
  for (size_t i = 0; i < static_cast<size_t>(q.size()); ++i) {
    int id = absl::MakeConstSpan(
        q.begin(), static_cast<size_t>(q.size()))[i];

    Inst* ip = inst(id);
    int j = ip->out();
    Inst* jp;
    while (j != 0 && (jp=inst(j))->opcode() == kInstNop) {
      j = jp->out();
    }
    ip->set_out(j);
    AddToQueue(&q, ip->out());

    if (ip->opcode() == kInstAlt) {
      j = ip->out1();
      while (j != 0 && (jp=inst(j))->opcode() == kInstNop) {
        j = jp->out();
      }
      ip->out1_ = static_cast<uint32_t>(j);
      AddToQueue(&q, ip->out1());
    }
  }

  // Insert kInstAltMatch instructions
  // Look for
  //   ip: Alt -> j | k
  //	  j: ByteRange [00-FF] -> ip
  //    k: Match
  // or the reverse (the above is the greedy one).
  // Rewrite Alt to AltMatch.
  q.clear();
  AddToQueue(&q, start_);
  for (size_t i = 0; i < static_cast<size_t>(q.size()); ++i) {
    int id = absl::MakeConstSpan(
        q.begin(), static_cast<size_t>(q.size()))[i];
    Inst* ip = inst(id);
    AddToQueue(&q, ip->out());
    if (ip->opcode() == kInstAlt)
      AddToQueue(&q, ip->out1());

    if (ip->opcode() == kInstAlt) {
      Inst* j = inst(ip->out());
      Inst* k = inst(ip->out1());
      if (j->opcode() == kInstByteRange && j->out() == id &&
          j->lo() == 0x00 && j->hi() == 0xFF &&
          IsMatch(this, k)) {
        ip->set_opcode(kInstAltMatch);
        continue;
      }
      if (IsMatch(this, j) &&
          k->opcode() == kInstByteRange && k->out() == id &&
          k->lo() == 0x00 && k->hi() == 0xFF) {
        ip->set_opcode(kInstAltMatch);
      }
    }
  }
}

uint32_t Prog::EmptyFlags(absl::string_view text, const char* p) {
  const char* const begin = text.data();
  const char* const end = EndPtr(text);
  ABSL_DCHECK(!std::less<const char*>()(p, begin));
  ABSL_DCHECK(!std::greater<const char*>()(p, end));
  if (std::less<const char*>()(p, begin) ||
      std::greater<const char*>()(p, end)) {
    return kEmptyNonWordBoundary;
  }
  const size_t pos = static_cast<size_t>(p - begin);
  uint32_t flags = 0;

  // ^ and \A
  if (pos == 0)
    flags |= kEmptyBeginText | kEmptyBeginLine;
  else if (text[pos - 1] == '\n')
    flags |= kEmptyBeginLine;

  // $ and \z
  if (pos == text.size())
    flags |= kEmptyEndText | kEmptyEndLine;
  else if (text[pos] == '\n')
    flags |= kEmptyEndLine;

  // \b and \B
  if (text.empty()) {
    // no word boundary here
  } else if (pos == 0) {
    if (IsWordChar(static_cast<uint8_t>(text[0])))
      flags |= kEmptyWordBoundary;
  } else if (pos == text.size()) {
    if (IsWordChar(static_cast<uint8_t>(text[pos - 1])))
      flags |= kEmptyWordBoundary;
  } else {
    if (IsWordChar(static_cast<uint8_t>(text[pos - 1])) !=
        IsWordChar(static_cast<uint8_t>(text[pos])))
      flags |= kEmptyWordBoundary;
  }
  if (!(flags & kEmptyWordBoundary))
    flags |= kEmptyNonWordBoundary;

  return flags;
}

// ByteMapBuilder implements a coloring algorithm.
//
// The first phase is a series of "mark and merge" batches: we mark one or more
// [lo-hi] ranges, then merge them into our internal state. Batching is not for
// performance; rather, it means that the ranges are treated indistinguishably.
//
// Internally, the ranges are represented using a bitmap that stores the splits
// and a vector that stores the colors; both of them are indexed by the ranges'
// last bytes. Thus, in order to merge a [lo-hi] range, we split at lo-1 and at
// hi (if not already split), then recolor each range in between. The color map
// (i.e. from the old color to the new color) is maintained for the lifetime of
// the batch and so underpins this somewhat obscure approach to set operations.
//
// The second phase builds the bytemap from our internal state: we recolor each
// range, then store the new color (which is now the byte class) in each of the
// corresponding array elements. Finally, we output the number of byte classes.
class ByteMapBuilder {
 public:
  ByteMapBuilder() {
    // Initial state: the [0-255] range has color 256.
    // This will avoid problems during the second phase,
    // in which we assign byte classes numbered from 0.
    splits_.Set(255);
    colors_[255] = 256;
    nextcolor_ = 257;
  }

  void Mark(int lo, int hi);
  void Merge();
  void Build(absl::Span<uint8_t> bytemap, int* bytemap_range);

 private:
  int Recolor(int oldcolor);

  Bitmap256 splits_;
  std::array<int, 256> colors_{};
  int nextcolor_;
  std::vector<std::pair<int, int>> colormap_;
  std::vector<std::pair<int, int>> ranges_;

  ByteMapBuilder(const ByteMapBuilder&) = delete;
  ByteMapBuilder& operator=(const ByteMapBuilder&) = delete;
};

void ByteMapBuilder::Mark(int lo, int hi) {
  ABSL_DCHECK_GE(lo, 0);
  ABSL_DCHECK_GE(hi, 0);
  ABSL_DCHECK_LE(lo, 255);
  ABSL_DCHECK_LE(hi, 255);
  ABSL_DCHECK_LE(lo, hi);
  if (lo < 0 || hi > 255 || lo > hi)
    return;

  // Ignore any [0-255] ranges. They cause us to recolor every range, which
  // has no effect on the eventual result and is therefore a waste of time.
  if (lo == 0 && hi == 255)
    return;

  ranges_.emplace_back(lo, hi);
}

void ByteMapBuilder::Merge() {
  for (std::vector<std::pair<int, int>>::const_iterator it = ranges_.begin();
       it != ranges_.end();
       ++it) {
    int lo = it->first - 1;
    int hi = it->second;

    if (0 <= lo && !splits_.Test(lo)) {
      splits_.Set(lo);
      int next = splits_.FindNextSetBit(lo + 1);
      if (next >= 0)
        colors_[static_cast<size_t>(lo)] = colors_[static_cast<size_t>(next)];
    }
    if (!splits_.Test(hi)) {
      splits_.Set(hi);
      int next = splits_.FindNextSetBit(hi + 1);
      if (next >= 0)
        colors_[static_cast<size_t>(hi)] = colors_[static_cast<size_t>(next)];
    }

    int c = lo + 1;
    while (c < 256) {
      int next = splits_.FindNextSetBit(c);
      if (next < 0)
        break;
      size_t idx = static_cast<size_t>(next);
      colors_[idx] = Recolor(colors_[idx]);
      if (next == hi)
        break;
      c = next + 1;
    }
  }
  colormap_.clear();
  ranges_.clear();
}

void ByteMapBuilder::Build(absl::Span<uint8_t> bytemap, int* bytemap_range) {
  ABSL_DCHECK_EQ(bytemap.size(), size_t{256});
  // Assign byte classes numbered from 0.
  nextcolor_ = 0;

  int c = 0;
  while (c < 256) {
    int next = splits_.FindNextSetBit(c);
    if (next < 0)
      break;
    uint8_t b =
        static_cast<uint8_t>(Recolor(colors_[static_cast<size_t>(next)]));
    while (c <= next) {
      bytemap[static_cast<size_t>(c)] = b;
      c++;
    }
  }

  *bytemap_range = nextcolor_;
}

int ByteMapBuilder::Recolor(int oldcolor) {
  // Yes, this is a linear search. There can be at most 256
  // colors and there will typically be far fewer than that.
  // Also, we need to consider keys *and* values in order to
  // avoid recoloring a given range more than once per batch.
  std::vector<std::pair<int, int>>::const_iterator it =
      std::find_if(colormap_.begin(), colormap_.end(),
                   [=](const std::pair<int, int>& kv) -> bool {
                     return kv.first == oldcolor || kv.second == oldcolor;
                   });
  if (it != colormap_.end())
    return it->second;
  int newcolor = nextcolor_;
  nextcolor_++;
  colormap_.emplace_back(oldcolor, newcolor);
  return newcolor;
}

void Prog::ComputeByteMap() {
  // Fill in bytemap with byte classes for the program.
  // Ranges of bytes that are treated indistinguishably
  // will be mapped to a single byte class.
  ByteMapBuilder builder;

  // Don't repeat the work for ^ and $.
  bool marked_line_boundaries = false;
  // Don't repeat the work for \b and \B.
  bool marked_word_boundaries = false;

  for (int id = 0; id < size(); id++) {
    Inst* ip = inst(id);
    if (ip->opcode() == kInstByteRange) {
      int lo = ip->lo();
      int hi = ip->hi();
      builder.Mark(lo, hi);
      if (ip->foldcase() && lo <= 'z' && hi >= 'a') {
        int foldlo = lo;
        int foldhi = hi;
        if (foldlo < 'a')
          foldlo = 'a';
        if (foldhi > 'z')
          foldhi = 'z';
        if (foldlo <= foldhi) {
          foldlo += 'A' - 'a';
          foldhi += 'A' - 'a';
          builder.Mark(foldlo, foldhi);
        }
      }
      // If this Inst is not the last Inst in its list AND the next Inst is
      // also a ByteRange AND the Insts have the same out, defer the merge.
      if (!ip->last() &&
          id + 1 < size() &&
          inst(id + 1)->opcode() == kInstByteRange &&
          ip->out() == inst(id + 1)->out())
        continue;
      builder.Merge();
    } else if (ip->opcode() == kInstEmptyWidth) {
      if (ip->empty() & (kEmptyBeginLine|kEmptyEndLine) &&
          !marked_line_boundaries) {
        builder.Mark('\n', '\n');
        builder.Merge();
        marked_line_boundaries = true;
      }
      if (ip->empty() & (kEmptyWordBoundary|kEmptyNonWordBoundary) &&
          !marked_word_boundaries) {
        // We require two batches here: the first for ranges that are word
        // characters, the second for ranges that are not word characters.
        for (bool isword : {true, false}) {
          int j;
          for (int i = 0; i < 256; i = j) {
            for (j = i + 1; j < 256 &&
                            Prog::IsWordChar(static_cast<uint8_t>(i)) ==
                                Prog::IsWordChar(static_cast<uint8_t>(j));
                 j++)
              ;
            if (Prog::IsWordChar(static_cast<uint8_t>(i)) == isword)
              builder.Mark(i, j - 1);
          }
          builder.Merge();
        }
        marked_word_boundaries = true;
      }
    }
  }

  builder.Build(absl::MakeSpan(bytemap_), &bytemap_range_);

  if ((0)) {  // For debugging, use trivial bytemap.
    ABSL_LOG(ERROR) << "Using trivial bytemap.";
    absl::Span<uint8_t> bytemap(bytemap_);
    for (size_t i = 0; i < bytemap.size(); i++)
      bytemap[i] = static_cast<uint8_t>(i);
    bytemap_range_ = 256;
  }
}

// Prog::Flatten() implements a graph rewriting algorithm.
//
// The overall process is similar to epsilon removal, but retains some epsilon
// transitions: those from Capture and EmptyWidth instructions; and those from
// nullable subexpressions. (The latter avoids quadratic blowup in transitions
// in the worst case.) It might be best thought of as Alt instruction elision.
//
// In conceptual terms, it divides the Prog into "trees" of instructions, then
// traverses the "trees" in order to produce "lists" of instructions. A "tree"
// is one or more instructions that grow from one "root" instruction to one or
// more "leaf" instructions; if a "tree" has exactly one instruction, then the
// "root" is also the "leaf". In most cases, a "root" is the successor of some
// "leaf" (i.e. the "leaf" instruction's out() returns the "root" instruction)
// and is considered a "successor root". A "leaf" can be a ByteRange, Capture,
// EmptyWidth or Match instruction. However, this is insufficient for handling
// nested nullable subexpressions correctly, so in some cases, a "root" is the
// dominator of the instructions reachable from some "successor root" (i.e. it
// has an unreachable predecessor) and is considered a "dominator root". Since
// only Alt instructions can be "dominator roots" (other instructions would be
// "leaves"), only Alt instructions are required to be marked as predecessors.
//
// Dividing the Prog into "trees" comprises two passes: marking the "successor
// roots" and the predecessors; and marking the "dominator roots". Sorting the
// "successor roots" by their bytecode offsets enables iteration in order from
// greatest to least during the second pass; by working backwards in this case
// and flooding the graph no further than "leaves" and already marked "roots",
// it becomes possible to mark "dominator roots" without doing excessive work.
//
// Traversing the "trees" is just iterating over the "roots" in order of their
// marking and flooding the graph no further than "leaves" and "roots". When a
// "leaf" is reached, the instruction is copied with its successor remapped to
// its "root" number. When a "root" is reached, a Nop instruction is generated
// with its successor remapped similarly. As each "list" is produced, its last
// instruction is marked as such. After all of the "lists" have been produced,
// a pass over their instructions remaps their successors to bytecode offsets.
void Prog::Flatten() {
  if (did_flatten_ || size_ <= 0)
    return;
  did_flatten_ = true;

  // Scratch structures. It's important that these are reused by functions
  // that we call in loops because they would thrash the heap otherwise.
  SparseSet reachable(size());
  std::vector<int> stk;
  stk.reserve(static_cast<size_t>(size()));

  // First pass: Marks "successor roots" and predecessors.
  // Builds the mapping from inst-ids to root-ids.
  SparseArray<int> rootmap(size());
  SparseArray<int> predmap(size());
  std::vector<std::vector<int>> predvec;
  MarkSuccessors(&rootmap, &predmap, &predvec, &reachable, &stk);

  // Second pass: Marks "dominator roots".
  SparseArray<int> sorted(rootmap);
  std::sort(sorted.begin(), sorted.end(), sorted.less);
  absl::Span<const SparseArray<int>::IndexValue> sorted_span(
      sorted.begin(), static_cast<size_t>(sorted.size()));
  for (size_t idx = sorted_span.size(); idx > 1; --idx) {
    int inst_id = sorted_span[idx - 1].index();
    if (inst_id != start_unanchored() && inst_id != start())
      MarkDominator(inst_id, &rootmap, &predmap, &predvec, &reachable, &stk);
  }

  // Third pass: Emits "lists". Remaps outs to root-ids.
  // Builds the mapping from root-ids to flat-ids.
  std::vector<int> flatmap(static_cast<size_t>(rootmap.size()));
  std::vector<Inst> flat;
  flat.reserve(static_cast<size_t>(size()));
  for (const auto& entry :
       absl::MakeConstSpan(rootmap.begin(),
                           static_cast<size_t>(rootmap.size()))) {
    size_t root_idx = static_cast<size_t>(entry.value());
    flatmap[root_idx] = static_cast<int>(flat.size());
    EmitList(entry.index(), &rootmap, &flat, &reachable, &stk);
    flat.back().set_last();
    // We have the bounds of the "list", so this is the
    // most convenient point at which to compute hints.
    ComputeHints(&flat, flatmap[root_idx], static_cast<int>(flat.size()));
  }

  list_count_ = static_cast<int>(flatmap.size());
  inst_count_.fill(0);

  // Fourth pass: Remaps outs to flat-ids.
  // Counts instructions by opcode.
  for (size_t id = 0; id < flat.size(); id++) {
    Inst* ip = &flat[id];
    if (ip->opcode() != kInstAltMatch)  // handled in EmitList()
      ip->set_out(flatmap[static_cast<size_t>(ip->out())]);
    inst_count_[static_cast<size_t>(ip->opcode())]++;
  }

#if !defined(NDEBUG)
  // Address a `-Wunused-but-set-variable' warning from Clang 13.x.
  size_t total = 0;
  for (int count : inst_count_)
    total += static_cast<size_t>(count);
  ABSL_CHECK_EQ(total, flat.size());
#endif

  // Remap start_unanchored and start.
  if (start_unanchored() == 0) {
    ABSL_DCHECK_EQ(start(), 0);
  } else if (start_unanchored() == start()) {
    set_start_unanchored(flatmap[1]);
    set_start(flatmap[1]);
  } else {
    set_start_unanchored(flatmap[1]);
    set_start(flatmap[2]);
  }

  // Finally, replace the old instructions with the new instructions.
  size_ = static_cast<int>(flat.size());
  inst_ = PODArray<Inst>(size_);
  std::copy(flat.begin(), flat.end(),
            absl::MakeSpan(inst_.data(), static_cast<size_t>(size_)).begin());

  // Populate the list heads for BitState.
  // 512 instructions limits the memory footprint to 1KiB.
  if (size_ <= 512) {
    list_heads_ = PODArray<uint16_t>(size_);
    absl::Span<uint16_t> heads(list_heads_.data(),
                               static_cast<size_t>(size_));
    // 0xFFFF makes it more obvious if we try to look up a non-head.
    std::fill(heads.begin(), heads.end(), uint16_t{0xFFFF});
    for (int i = 0; i < list_count_; ++i) {
      heads[static_cast<size_t>(flatmap[static_cast<size_t>(i)])] =
          static_cast<uint16_t>(i);
    }
  }

  // BitState allocates a bitmap of size list_count_ * (text.size()+1)
  // for tracking pairs of possibilities that it has already explored.
  const size_t kBitStateBitmapMaxSize = 256 * 1024;  // max size in bits
  if (list_count_ > 0 &&
      static_cast<size_t>(list_count_) <= kBitStateBitmapMaxSize) {
    bit_state_text_max_size_ =
        kBitStateBitmapMaxSize / static_cast<size_t>(list_count_) - 1;
  } else {
    bit_state_text_max_size_ = 0;
  }
}

void Prog::MarkSuccessors(SparseArray<int>* rootmap,
                          SparseArray<int>* predmap,
                          std::vector<std::vector<int>>* predvec,
                          SparseSet* reachable, std::vector<int>* stk) {
  // Mark the kInstFail instruction.
  rootmap->set_new(0, rootmap->size());

  // Mark the start_unanchored and start instructions.
  if (!rootmap->has_index(start_unanchored()))
    rootmap->set_new(start_unanchored(), rootmap->size());
  if (!rootmap->has_index(start()))
    rootmap->set_new(start(), rootmap->size());

  reachable->clear();
  stk->clear();
  stk->push_back(start_unanchored());
  while (!stk->empty()) {
    int id = stk->back();
    stk->pop_back();
  Loop:
    if (reachable->contains(id))
      continue;
    reachable->insert_new(id);

    Inst* ip = inst(id);
    switch (ip->opcode()) {
      default:
        ABSL_LOG(DFATAL) << "unhandled opcode: " << ip->opcode();
        break;

      case kInstAltMatch:
      case kInstAlt:
        // Mark this instruction as a predecessor of each out.
        for (int out : {ip->out(), ip->out1()}) {
          if (!predmap->has_index(out)) {
            predmap->set_new(out, static_cast<int>(predvec->size()));
            predvec->emplace_back();
          }
          (*predvec)[static_cast<size_t>(predmap->get_existing(out))]
              .emplace_back(id);
        }
        stk->push_back(ip->out1());
        id = ip->out();
        goto Loop;

      case kInstByteRange:
      case kInstCapture:
      case kInstEmptyWidth:
        // Mark the out of this instruction as a "root".
        if (!rootmap->has_index(ip->out()))
          rootmap->set_new(ip->out(), rootmap->size());
        id = ip->out();
        goto Loop;

      case kInstNop:
        id = ip->out();
        goto Loop;

      case kInstMatch:
      case kInstFail:
        break;
    }
  }
}

void Prog::MarkDominator(int root, SparseArray<int>* rootmap,
                         SparseArray<int>* predmap,
                         std::vector<std::vector<int>>* predvec,
                         SparseSet* reachable, std::vector<int>* stk) {
  reachable->clear();
  stk->clear();
  stk->push_back(root);
  while (!stk->empty()) {
    int id = stk->back();
    stk->pop_back();
  Loop:
    if (reachable->contains(id))
      continue;
    reachable->insert_new(id);

    if (id != root && rootmap->has_index(id)) {
      // We reached another "tree" via epsilon transition.
      continue;
    }

    Inst* ip = inst(id);
    switch (ip->opcode()) {
      default:
        ABSL_LOG(DFATAL) << "unhandled opcode: " << ip->opcode();
        break;

      case kInstAltMatch:
      case kInstAlt:
        stk->push_back(ip->out1());
        id = ip->out();
        goto Loop;

      case kInstByteRange:
      case kInstCapture:
      case kInstEmptyWidth:
        break;

      case kInstNop:
        id = ip->out();
        goto Loop;

      case kInstMatch:
      case kInstFail:
        break;
    }
  }

  for (int id : absl::MakeConstSpan(
           reachable->begin(), static_cast<size_t>(reachable->size()))) {
    if (predmap->has_index(id)) {
      for (int pred :
           (*predvec)[static_cast<size_t>(predmap->get_existing(id))]) {
        if (!reachable->contains(pred)) {
          // id has a predecessor that cannot be reached from root!
          // Therefore, id must be a "root" too - mark it as such.
          if (!rootmap->has_index(id))
            rootmap->set_new(id, rootmap->size());
        }
      }
    }
  }
}

void Prog::EmitList(int root, SparseArray<int>* rootmap,
                    std::vector<Inst>* flat,
                    SparseSet* reachable, std::vector<int>* stk) {
  reachable->clear();
  stk->clear();
  stk->push_back(root);
  while (!stk->empty()) {
    int id = stk->back();
    stk->pop_back();
  Loop:
    if (reachable->contains(id))
      continue;
    reachable->insert_new(id);

    if (id != root && rootmap->has_index(id)) {
      // We reached another "tree" via epsilon transition. Emit a kInstNop
      // instruction so that the Prog does not become quadratically larger.
      flat->emplace_back();
      flat->back().set_opcode(kInstNop);
      flat->back().set_out(rootmap->get_existing(id));
      continue;
    }

    Inst* ip = inst(id);
    switch (ip->opcode()) {
      default:
        ABSL_LOG(DFATAL) << "unhandled opcode: " << ip->opcode();
        break;

      case kInstAltMatch:
        flat->emplace_back();
        flat->back().set_opcode(kInstAltMatch);
        flat->back().set_out(static_cast<int>(flat->size()));
        flat->back().out1_ = static_cast<uint32_t>(flat->size())+1;
        [[fallthrough]];

      case kInstAlt:
        stk->push_back(ip->out1());
        id = ip->out();
        goto Loop;

      case kInstByteRange:
      case kInstCapture:
      case kInstEmptyWidth:
        flat->push_back(*ip);
        flat->back().set_out(rootmap->get_existing(ip->out()));
        break;

      case kInstNop:
        id = ip->out();
        goto Loop;

      case kInstMatch:
      case kInstFail:
        flat->push_back(*ip);
        break;
    }
  }
}

// For each ByteRange instruction in [begin, end), computes a hint to execution
// engines: the delta to the next instruction (in flat) worth exploring iff the
// current instruction matched.
//
// Implements a coloring algorithm related to ByteMapBuilder, but in this case,
// colors are instructions and recoloring ranges precisely identifies conflicts
// between instructions. Iterating backwards over [begin, end) is guaranteed to
// identify the nearest conflict (if any) with only linear complexity.
void Prog::ComputeHints(std::vector<Inst>* flat, int begin, int end) {
  ABSL_DCHECK(flat != NULL);
  ABSL_DCHECK_GE(begin, 0);
  ABSL_DCHECK_LE(begin, end);
  ABSL_DCHECK_LE(static_cast<size_t>(end), flat->size());
  if (flat == NULL || begin < 0 || end < begin ||
      static_cast<size_t>(end) > flat->size()) {
    return;
  }

  Bitmap256 splits;
  std::array<int, 256> colors{};

  bool dirty = false;
  for (int id = end; id >= begin; --id) {
    if (id == end ||
        (*flat)[static_cast<size_t>(id)].opcode() != kInstByteRange) {
      if (dirty) {
        dirty = false;
        splits.Clear();
      }
      splits.Set(255);
      colors[255] = id;
      // At this point, the [0-255] range is colored with id.
      // Thus, hints cannot point beyond id; and if id == end,
      // hints that would have pointed to id will be 0 instead.
      continue;
    }
    dirty = true;

    // We recolor the [lo-hi] range with id. Note that first ratchets backwards
    // from end to the nearest conflict (if any) during recoloring.
    int first = end;
    auto Recolor = [&](int lo, int hi) {
      // Like ByteMapBuilder, we split at lo-1 and at hi.
      --lo;

      if (0 <= lo && !splits.Test(lo)) {
        splits.Set(lo);
        int next = splits.FindNextSetBit(lo + 1);
        if (next >= 0)
          colors[static_cast<size_t>(lo)] = colors[static_cast<size_t>(next)];
      }
      if (!splits.Test(hi)) {
        splits.Set(hi);
        int next = splits.FindNextSetBit(hi + 1);
        if (next >= 0)
          colors[static_cast<size_t>(hi)] = colors[static_cast<size_t>(next)];
      }

      int c = lo + 1;
      while (c < 256) {
        int next = splits.FindNextSetBit(c);
        if (next < 0)
          break;
        size_t idx = static_cast<size_t>(next);
        // Ratchet backwards...
        first = std::min(first, colors[idx]);
        // Recolor with id - because it's the new nearest conflict!
        colors[idx] = id;
        if (next == hi)
          break;
        c = next + 1;
      }
    };

    Inst* ip = &(*flat)[static_cast<size_t>(id)];
    int lo = ip->lo();
    int hi = ip->hi();
    Recolor(lo, hi);
    if (ip->foldcase() && lo <= 'z' && hi >= 'a') {
      int foldlo = lo;
      int foldhi = hi;
      if (foldlo < 'a')
        foldlo = 'a';
      if (foldhi > 'z')
        foldhi = 'z';
      if (foldlo <= foldhi) {
        foldlo += 'A' - 'a';
        foldhi += 'A' - 'a';
        Recolor(foldlo, foldhi);
      }
    }

    if (first != end) {
      uint16_t hint = static_cast<uint16_t>(std::min(first - id, 32767));
      ip->hint_foldcase_ |= static_cast<uint16_t>(hint << 1);
    }
  }
}

// The final state will always be this, which frees up a register for the hot
// loop and thus avoids the spilling that can occur when building with Clang.
static const size_t kShiftDFAFinal = 9;

// This function takes the prefix as std::string (i.e. not const std::string&
// as normal) because it's going to clobber it, so a temporary is convenient.
static std::unique_ptr<std::array<uint64_t, 256>> BuildShiftDFA(
    std::string prefix) {
  // Normalise ASCII uppercase letters to lowercase so that direct callers
  // passing mixed-case prefixes cannot collide in the packed transition table.
  for (char& ch : prefix) {
    if ('A' <= ch && ch <= 'Z')
      ch += 'a' - 'A';
  }

  // This constant is for convenience now and also for correctness later when
  // we clobber the prefix, but still need to know how long it was initially.
  const size_t size = prefix.size();
  ABSL_DCHECK_GT(size, size_t{0});
  ABSL_DCHECK_LE(size, kShiftDFAFinal);

  // Construct the NFA.
  // The table is indexed by input byte; each element is a bitfield of states
  // reachable by the input byte. Given a bitfield of the current states, the
  // bitfield of states reachable from those is - for this specific purpose -
  // always ((ncurr << 1) | 1). Intersecting the reachability bitfields gives
  // the bitfield of the next states reached by stepping over the input byte.
  // Credits for this technique: the Hyperscan paper by Geoff Langdale et al.
  std::array<uint16_t, 256> nfa{};
  for (size_t i = 0; i < size; ++i) {
    uint8_t b = static_cast<uint8_t>(prefix[i]);
    nfa[b] |= static_cast<uint16_t>(1u << (i + 1));
  }
  // This is the `\C*?` for unanchored search.
  for (size_t b = 0; b < 256; ++b)
    nfa[b] |= 1;

  // This maps from DFA state to NFA states; the reverse mapping is used when
  // recording transitions and gets implemented with plain old linear search.
  // The "Shift DFA" technique limits this to ten states when using uint64_t;
  // to allow for the initial state, we use at most nine bytes of the prefix.
  // That same limit is also why uint16_t is sufficient for the NFA bitfield.
  std::array<uint16_t, kShiftDFAFinal + 1> states{};
  states[0] = 1;
  for (size_t dcurr = 0; dcurr < size; ++dcurr) {
    uint8_t b = static_cast<uint8_t>(prefix[dcurr]);
    uint16_t ncurr = states[dcurr];
    uint16_t nnext = static_cast<uint16_t>(nfa[b] & ((ncurr << 1) | 1));
    size_t dnext = dcurr + 1;
    if (dnext == size)
      dnext = kShiftDFAFinal;
    states[dnext] = nnext;
  }

  // Sort and unique the bytes of the prefix to avoid repeating work while we
  // record transitions. This clobbers the prefix, but it's no longer needed.
  std::sort(prefix.begin(), prefix.end());
  prefix.erase(std::unique(prefix.begin(), prefix.end()), prefix.end());

  // Construct the DFA.
  // The table is indexed by input byte; each element is effectively a packed
  // array of uint6_t; each array value will be multiplied by six in order to
  // avoid having to do so later in the hot loop as well as masking/shifting.
  // Credits for this technique: "Shift-based DFAs" on GitHub by Per Vognsen.
  auto dfa = std::make_unique<std::array<uint64_t, 256>>();
  dfa->fill(0);
  // Record a transition from each state for each of the bytes of the prefix.
  // Note that all other input bytes go back to the initial state by default.
  for (size_t dcurr = 0; dcurr < size; ++dcurr) {
    for (char ch : prefix) {
      uint8_t b = static_cast<uint8_t>(ch);
      uint16_t ncurr = states[dcurr];
      uint16_t nnext = static_cast<uint16_t>(nfa[b] & ((ncurr << 1) | 1));
      size_t dnext = 0;
      while (dnext < kShiftDFAFinal && states[dnext] != nnext)
        ++dnext;
      ABSL_DCHECK_EQ(states[dnext], nnext);
      (*dfa)[b] |= static_cast<uint64_t>(dnext * 6) << (dcurr * 6);
      // Convert ASCII letters to uppercase and record the extra transitions.
      // Note that ASCII letters are guaranteed to be lowercase at this point.
      // #FunFact: 'k' and 's' match U+212A and U+017F, respectively, so they
      // won't occur here when using UTF-8 encoding because the parser will
      // emit character classes.
      if ('a' <= b && b <= 'z') {
        b -= 'a' - 'A';
        (*dfa)[b] |= static_cast<uint64_t>(dnext * 6) << (dcurr * 6);
      }
    }
  }
  // This lets the final state "saturate", which will matter for performance:
  // in the hot loop, we check for a match only at the end of each iteration,
  // so we must keep signalling the match until we get around to checking it.
  for (size_t b = 0; b < 256; ++b) {
    (*dfa)[b] |=
        static_cast<uint64_t>(kShiftDFAFinal * 6) << (kShiftDFAFinal * 6);
  }

  return dfa;
}

void Prog::ConfigurePrefixAccel(const std::string& prefix,
                                bool prefix_foldcase) {
  prefix_dfa_.reset();
  prefix_foldcase_ = false;
  prefix_size_ = prefix.size();
  if (prefix_size_ == 0) {
    prefix_front_ = 0;
    prefix_back_ = 0;
    return;
  }
  prefix_foldcase_ = prefix_foldcase;
  if (prefix_foldcase_) {
    // Use PrefixAccel_ShiftDFA().
    // ... and no more than nine bytes of the prefix. (See above for details.)
    prefix_size_ = std::min(prefix_size_, kShiftDFAFinal);
    prefix_dfa_ = BuildShiftDFA(prefix.substr(0, prefix_size_));
  } else if (prefix_size_ != 1) {
    // Use PrefixAccel_FrontAndBack().
    prefix_front_ = static_cast<unsigned char>(prefix.front());
    prefix_back_ = static_cast<unsigned char>(prefix.back());
  } else {
    // Use memchr(3).
    prefix_front_ = static_cast<unsigned char>(prefix.front());
    prefix_back_ = prefix_front_;
  }
}

const void* Prog::PrefixAccel_ShiftDFA(const void* data, size_t size) {
  if (prefix_size_ == 0 || size < prefix_size_ || prefix_dfa_ == nullptr)
    return NULL;

  const std::array<uint64_t, 256>& dfa = *prefix_dfa_;
  const absl::Span<const uint8_t> all(
      reinterpret_cast<const uint8_t*>(data), size);
  const size_t aligned = size & ~size_t{7};
  uint64_t curr = 0;

  // At the time of writing, rough benchmarks on a Broadwell machine showed
  // that this unroll factor (i.e. eight) achieves a speedup factor of two.
  if (aligned != 0) {
    absl::Span<const uint8_t> chunk = all.subspan(0, aligned);
    const uint8_t* const endp = all.subspan(aligned).data();
    do {
      uint8_t b0 = chunk[0];
      uint8_t b1 = chunk[1];
      uint8_t b2 = chunk[2];
      uint8_t b3 = chunk[3];
      uint8_t b4 = chunk[4];
      uint8_t b5 = chunk[5];
      uint8_t b6 = chunk[6];
      uint8_t b7 = chunk[7];

      uint64_t next0 = dfa[b0];
      uint64_t next1 = dfa[b1];
      uint64_t next2 = dfa[b2];
      uint64_t next3 = dfa[b3];
      uint64_t next4 = dfa[b4];
      uint64_t next5 = dfa[b5];
      uint64_t next6 = dfa[b6];
      uint64_t next7 = dfa[b7];

      uint64_t curr0 = next0 >> (curr  & 63);
      uint64_t curr1 = next1 >> (curr0 & 63);
      uint64_t curr2 = next2 >> (curr1 & 63);
      uint64_t curr3 = next3 >> (curr2 & 63);
      uint64_t curr4 = next4 >> (curr3 & 63);
      uint64_t curr5 = next5 >> (curr4 & 63);
      uint64_t curr6 = next6 >> (curr5 & 63);
      uint64_t curr7 = next7 >> (curr6 & 63);

      if ((curr7 & 63) == kShiftDFAFinal * 6) {
        // At the time of writing, using the same masking subexpressions from
        // the preceding lines caused Clang to clutter the hot loop computing
        // them - even though they aren't actually needed for shifting! Hence
        // these rewritten conditions, which achieve a speedup factor of two.
        const size_t off = static_cast<size_t>(chunk.data() - all.data());
        if (((curr7 - curr0) & 63) == 0) return &all[off + 1 - prefix_size_];
        if (((curr7 - curr1) & 63) == 0) return &all[off + 2 - prefix_size_];
        if (((curr7 - curr2) & 63) == 0) return &all[off + 3 - prefix_size_];
        if (((curr7 - curr3) & 63) == 0) return &all[off + 4 - prefix_size_];
        if (((curr7 - curr4) & 63) == 0) return &all[off + 5 - prefix_size_];
        if (((curr7 - curr5) & 63) == 0) return &all[off + 6 - prefix_size_];
        if (((curr7 - curr6) & 63) == 0) return &all[off + 7 - prefix_size_];
        if (((curr7 - curr7) & 63) == 0) return &all[off + 8 - prefix_size_];
      }

      curr = curr7;
      chunk.remove_prefix(8);
    } while (chunk.data() != endp);
  }

  for (size_t i = aligned; i < size; ++i) {
    uint8_t b = all[i];
    uint64_t next = dfa[b];
    curr = next >> (curr & 63);
    if ((curr & 63) == kShiftDFAFinal * 6)
      return &all[i + 1 - prefix_size_];
  }
  return NULL;
}

#if defined(__AVX2__)
// Finds the least significant non-zero bit in n.
static int FindLSBSet(uint32_t n) {
  ABSL_DCHECK_NE(n, uint32_t{0});
#if defined(__GNUC__)
  return __builtin_ctz(n);
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
  unsigned long c;
  _BitScanForward(&c, n);
  return static_cast<int>(c);
#else
  int c = 31;
  for (int shift = 1 << 4; shift != 0; shift >>= 1) {
    uint32_t word = n << shift;
    if (word != 0) {
      n = word;
      c -= shift;
    }
  }
  return c;
#endif
}
#endif

const void* Prog::PrefixAccel_FrontAndBack(const void* data, size_t size) {
  ABSL_DCHECK_GE(prefix_size_, size_t{2});
  if (prefix_size_ < 2 || size < prefix_size_)
    return NULL;
  const absl::string_view text(reinterpret_cast<const char*>(data), size);
  // Don't bother searching the last prefix_size_-1 bytes for prefix_front_.
  // This also means that probing for prefix_back_ doesn't go out of bounds.
  const size_t search_len = size - (prefix_size_ - 1);
  size_t pos = 0;

#if defined(__AVX2__)
  // Use AVX2 to look for prefix_front_ and prefix_back_ 32 bytes at a time.
  const size_t end_vec = search_len - (search_len % sizeof(__m256i));
  if (end_vec != 0) {
    const __m256i f_set1 =
        _mm256_set1_epi8(static_cast<char>(prefix_front_));
    const __m256i b_set1 =
        _mm256_set1_epi8(static_cast<char>(prefix_back_));
    do {
      const __m256i f_loadu = _mm256_loadu_si256(
          reinterpret_cast<const __m256i*>(&text[pos]));
      const __m256i b_loadu = _mm256_loadu_si256(
          reinterpret_cast<const __m256i*>(&text[pos + prefix_size_ - 1]));
      const __m256i f_cmpeq = _mm256_cmpeq_epi8(f_set1, f_loadu);
      const __m256i b_cmpeq = _mm256_cmpeq_epi8(b_set1, b_loadu);
      const int fb_testz = _mm256_testz_si256(f_cmpeq, b_cmpeq);
      if (fb_testz == 0) {  // ZF: 1 means zero, 0 means non-zero.
        const __m256i fb_and = _mm256_and_si256(f_cmpeq, b_cmpeq);
        const int fb_movemask = _mm256_movemask_epi8(fb_and);
        const int fb_ctz = FindLSBSet(static_cast<uint32_t>(fb_movemask));
        return &text[pos + static_cast<size_t>(fb_ctz)];
      }
      pos += sizeof(__m256i);
    } while (pos != end_vec);
  }
#endif

  const absl::string_view search_view(text.data(), search_len);
  const char front = static_cast<char>(prefix_front_);
  const char back = static_cast<char>(prefix_back_);
  while (pos < search_len) {
    pos = search_view.find(front, pos);
    if (pos == absl::string_view::npos)
      return NULL;
    if (text[pos + prefix_size_ - 1] == back)
      return &text[pos];
    ++pos;
  }
  return NULL;
}

}  // namespace re2
