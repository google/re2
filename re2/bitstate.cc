// Copyright 2008 The RE2 Authors.  All Rights Reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

// Tested by search_test.cc, exhaustive_test.cc, tester.cc

// Prog::SearchBitState is a regular expression search with submatch
// tracking for small regular expressions and texts.  Similarly to
// testing/backtrack.cc, it allocates a bitmap with (count of
// lists) * (length of text) bits to make sure it never explores the
// same (instruction list, character position) multiple times.  This
// limits the search to run in time linear in the length of the text.
//
// Unlike testing/backtrack.cc, SearchBitState is not recursive
// on the text.
//
// SearchBitState is a fast replacement for the NFA code on small
// regexps and texts when SearchOnePass cannot be used.

#include <stddef.h>
#include <stdint.h>

#include <algorithm>
#include <functional>
#include <limits>
#include <utility>

#include "absl/base/attributes.h"
#include "absl/log/absl_check.h"
#include "absl/log/absl_log.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "re2/pod_array.h"
#include "re2/prog.h"
#include "re2/regexp.h"

namespace re2 {

static constexpr size_t kNoCapture = std::numeric_limits<size_t>::max();

static inline const char* OffsetPtr(absl::string_view sv, size_t pos) {
  sv.remove_prefix(pos);
  return sv.data();
}

static inline absl::string_view Slice(absl::string_view sv,
                                      size_t start, size_t len) {
  sv.remove_prefix(start);
  return absl::string_view(sv.data(), len);
}

// Returns true iff text lies within context, using std::less/std::greater so
// unrelated pointers do not invoke undefined behavior.
static bool ContainsText(absl::string_view context, absl::string_view text) {
  if (text.data() == NULL)
    return text.size() == 0 && context.data() == NULL && context.size() == 0;
  if (context.data() == NULL)
    return false;
  const char* cbegin = context.data();
  const char* cend = OffsetPtr(context, context.size());
  const char* tbegin = text.data();
  const char* tend = OffsetPtr(text, text.size());
  return !std::less<const char*>()(tbegin, cbegin) &&
         !std::greater<const char*>()(tend, cend);
}

struct Job {
  int id;
  int rle;     // run length encoding
  size_t pos;  // offset in text_, or saved capture offset when id < 0
};

class BitState {
 public:
  explicit BitState(Prog* prog);

  // The usual Search prototype.
  // Can only call Search once per BitState.
  bool Search(absl::string_view text, absl::string_view context, bool anchored,
              bool longest, absl::string_view* submatch, int nsubmatch);

 private:
  static inline bool ShouldVisit(size_t text_size,
                                 absl::Span<uint64_t> visited,
                                 uint16_t list_id, size_t pos);
  void Push(int id, size_t pos);
  ABSL_ATTRIBUTE_NOINLINE bool GrowStack();
  ABSL_ATTRIBUTE_NOINLINE void RecordMatch();
  bool TrySearch(int id0, size_t pos0);

  // Search parameters
  Prog* prog_;                             // program being run
  absl::string_view text_;                 // text being searched
  absl::string_view context_;              // greater context of text searched
  bool anchored_;                          // whether search is anchored
  bool longest_;                           // whether search wants longest match
  bool endmatch_;                          // whether match must end at end
  absl::Span<absl::string_view> submatch_; // submatches to fill in

  // Search state
  static constexpr size_t kVisitedBits = 64;
  PODArray<uint64_t> visited_;  // bitmap: (list ID, offset) pairs visited
  PODArray<size_t> cap_;        // capture registers (offsets or kNoCapture)
  PODArray<Job> job_;           // stack of text positions to explore
  int njob_;                    // stack size

  BitState(const BitState&) = delete;
  BitState& operator=(const BitState&) = delete;
};

BitState::BitState(Prog* prog)
  : prog_(prog),
    anchored_(false),
    longest_(false),
    endmatch_(false),
    njob_(0) {
}

// Given the text length and current visited state,
// as well as a list ID, should the search visit the (list ID, pos) pair?
// If so, remember that it was visited so that the next time,
// we don't repeat the visit.
// We pass text_size and visited to this as a static method so that the
// caller can do those loads once instead of this code dereferencing
// them multiple times.
bool BitState::ShouldVisit(size_t text_size,
                           absl::Span<uint64_t> visited,
                           uint16_t list_id, size_t pos) {
  size_t n = static_cast<size_t>(list_id) * (text_size + 1) + pos;
  size_t word_idx = n / kVisitedBits;
  uint64_t mask = uint64_t{1} << (n & (kVisitedBits - 1));
  if (visited[word_idx] & mask)
    return false;
  visited[word_idx] |= mask;
  return true;
}

// Grow the stack. Returns true on success.
bool BitState::GrowStack() {
  int cur = job_.size();
  if (cur > 0 && cur <= std::numeric_limits<int>::max() / 2) {
    PODArray<Job> tmp(2 * cur);
    absl::Span<const Job> src(job_.data(), static_cast<size_t>(njob_));
    absl::Span<Job> dst(tmp.data(), static_cast<size_t>(tmp.size()));
    std::copy(src.begin(), src.end(), dst.begin());
    job_ = std::move(tmp);
  }
  if (njob_ >= job_.size()) {
    ABSL_LOG(DFATAL) << "GrowStack() failed: "
                     << "njob_ = " << njob_ << ", "
                     << "job_.size() = " << job_.size();
    return false;
  }
  return true;
}

void BitState::RecordMatch() {
  const size_t text_size = text_.size();
  for (size_t i = 0; i < submatch_.size(); i++) {
    size_t start = cap_[static_cast<int>(2 * i)];
    size_t finish = cap_[static_cast<int>(2 * i + 1)];
    if (start == kNoCapture || finish == kNoCapture ||
        finish < start || finish > text_size) {
      submatch_[i] = absl::string_view();
    } else {
      submatch_[i] = Slice(text_, start, finish - start);
    }
  }
}

// Push (id, pos) onto the stack, growing it if necessary.
void BitState::Push(int id, size_t pos) {
  if (njob_ >= job_.size() && !GrowStack())
    return;

  // If id < 0, it's undoing a Capture,
  // so we mustn't interfere with that.
  if (id >= 0 && njob_ > 0) {
    Job& top = job_[njob_ - 1];
    if (id == top.id &&
        top.rle < std::numeric_limits<int>::max() &&
        pos > top.pos &&
        pos - top.pos == static_cast<size_t>(top.rle) + 1) {
      ++top.rle;
      return;
    }
  }

  Job& top = job_[njob_++];
  top.id = id;
  top.rle = 0;
  top.pos = pos;
}

// Try a search from instruction id0 at offset pos0.
// Return whether it succeeded.
bool BitState::TrySearch(int id0, size_t pos0) {
  bool matched = false;
  const size_t text_size = text_.size();
  absl::Span<const uint16_t> list_heads(
      prog_->list_heads(), static_cast<size_t>(prog_->size()));
  absl::Span<uint64_t> visited(
      visited_.data(), static_cast<size_t>(visited_.size()));
  njob_ = 0;
  // Push() no longer checks ShouldVisit(),
  // so we must perform the check ourselves.
  ABSL_DCHECK_LT(list_heads[static_cast<size_t>(id0)], prog_->list_count());
  if (ShouldVisit(text_size, visited,
                  list_heads[static_cast<size_t>(id0)], pos0))
    Push(id0, pos0);
  while (njob_ > 0) {
    // Pop job off stack.
    --njob_;
    int id = job_[njob_].id;
    int& rle = job_[njob_].rle;
    size_t pos = job_[njob_].pos;

    if (id < 0) {
      // Undo the Capture.
      cap_[prog_->inst(-id)->cap()] = pos;
      continue;
    }

    if (rle > 0) {
      pos += static_cast<size_t>(rle);
      // Revivify job on stack.
      --rle;
      ++njob_;
    }

  Loop:
    // Visit id, pos.
    Prog::Inst* ip = prog_->inst(id);
    switch (ip->opcode()) {
      default:
        ABSL_LOG(DFATAL) << "Unexpected opcode: " << ip->opcode();
        return false;

      case kInstFail:
        break;

      case kInstAltMatch:
        if (ip->greedy(prog_)) {
          // out1 is the Match instruction.
          id = ip->out1();
          pos = text_size;
          goto Loop;
        }
        if (longest_) {
          // ip must be non-greedy...
          // out is the Match instruction.
          id = ip->out();
          pos = text_size;
          goto Loop;
        }
        goto Next;

      case kInstByteRange: {
        int c = -1;
        if (pos < text_size)
          c = static_cast<unsigned char>(text_[pos]);
        if (!ip->Matches(c))
          goto Next;

        if (ip->hint() != 0)
          Push(id + ip->hint(), pos);  // try the next when we're done
        id = ip->out();
        pos++;
        goto CheckAndLoop;
      }

      case kInstCapture:
        if (!ip->last())
          Push(id + 1, pos);  // try the next when we're done

        if (0 <= ip->cap() && ip->cap() < cap_.size()) {
          // Capture pos to register, but save old value first.
          Push(-id, cap_[ip->cap()]);  // undo when we're done
          cap_[ip->cap()] = pos;
        }

        id = ip->out();
        goto CheckAndLoop;

      case kInstEmptyWidth:
        if (static_cast<uint32_t>(ip->empty()) &
            ~Prog::EmptyFlags(context_, OffsetPtr(text_, pos)))
          goto Next;

        if (!ip->last())
          Push(id + 1, pos);  // try the next when we're done
        id = ip->out();
        goto CheckAndLoop;

      case kInstNop:
        if (!ip->last())
          Push(id + 1, pos);  // try the next when we're done
        id = ip->out();

      CheckAndLoop:
        // Sanity check: id is the head of its list, which must
        // be the case if id-1 is the last of *its* list. :)
        ABSL_DCHECK(id == 0 || prog_->inst(id - 1)->last());
        ABSL_DCHECK_LT(list_heads[static_cast<size_t>(id)],
                       prog_->list_count());
        if (ShouldVisit(text_size, visited,
                        list_heads[static_cast<size_t>(id)], pos))
          goto Loop;
        break;

      case kInstMatch: {
        if (endmatch_ && pos != text_size)
          goto Next;

        // We found a match.  If the caller doesn't care
        // where the match is, no point going further.
        if (submatch_.empty())
          return true;

        // Record best match so far.
        // Only need to check end point, because this entire
        // call is only considering one start position.
        cap_[1] = pos;
        if (!matched ||
            (longest_ && pos - cap_[0] > submatch_[0].size())) {
          RecordMatch();
        }
        matched = true;

        // If going for first match, we're done.
        if (!longest_)
          return true;

        // If we used the entire text, no longer match is possible.
        if (pos == text_size)
          return true;

        // Otherwise, continue on in hope of a longer match.
        // Note the absence of the ShouldVisit() check here
        // due to execution remaining in the same list.
      Next:
        if (!ip->last()) {
          id++;
          goto Loop;
        }
        break;
      }
    }
  }
  return matched;
}

// Search text (within context) for prog_.
bool BitState::Search(absl::string_view text, absl::string_view context,
                      bool anchored, bool longest, absl::string_view* submatch,
                      int nsubmatch) {
  if (prog_->start() <= 0 || prog_->start() >= prog_->size() ||
      !prog_->CanBitState() || prog_->list_count() <= 0)
    return false;
  if (nsubmatch < 0 || nsubmatch > std::numeric_limits<int>::max() / 2 ||
      (nsubmatch > 0 && submatch == NULL))
    return false;

  // Search parameters.
  text_ = text;
  context_ = context;
  if (context_.data() == NULL) {
    if (context_.size() != 0) {
      ABSL_LOG(DFATAL) << "null context with non-zero size";
      return false;
    }
    context_ = text;
  }
  if (!ContainsText(context_, text_)) {
    ABSL_LOG(DFATAL) << "context does not contain text";
    return false;
  }
  if (prog_->anchor_start() && context_.data() != text_.data())
    return false;
  if (prog_->anchor_end() &&
      OffsetPtr(context_, context_.size()) != OffsetPtr(text_, text_.size()))
    return false;
  anchored_ = anchored || prog_->anchor_start();
  longest_ = longest || prog_->anchor_end();
  endmatch_ = prog_->anchor_end();
  submatch_ = absl::MakeSpan(submatch, static_cast<size_t>(nsubmatch));
  for (size_t i = 0; i < submatch_.size(); i++)
    submatch_[i] = absl::string_view();

  // Allocate scratch space with checked unsigned arithmetic to avoid signed
  // overflow and under-allocation of the visited bitmap.
  const size_t list_count = static_cast<size_t>(prog_->list_count());
  const size_t text_size = text.size();
  if (text_size == std::numeric_limits<size_t>::max())
    return false;
  const size_t text_len_plus_1 = text_size + 1;
  if (text_len_plus_1 >
      (std::numeric_limits<size_t>::max() - (kVisitedBits - 1)) / list_count)
    return false;
  const size_t nvisited =
      (list_count * text_len_plus_1 + kVisitedBits - 1) / kVisitedBits;
  if (nvisited > static_cast<size_t>(std::numeric_limits<int>::max()))
    return false;
  visited_ = PODArray<uint64_t>(static_cast<int>(nvisited));
  absl::Span<uint64_t> visited_span(visited_.data(), nvisited);
  std::fill(visited_span.begin(), visited_span.end(), uint64_t{0});

  int ncap = 2 * nsubmatch;
  if (ncap < 2)
    ncap = 2;
  cap_ = PODArray<size_t>(ncap);
  absl::Span<size_t> cap_span(cap_.data(), static_cast<size_t>(ncap));
  std::fill(cap_span.begin(), cap_span.end(), kNoCapture);

  // When sizeof(Job) == 16, we start with a nice round 1KiB. :)
  job_ = PODArray<Job>(64);

  // Anchored search must start at text.begin().
  if (anchored_) {
    cap_[0] = 0;
    return TrySearch(prog_->start(), 0);
  }

  // Unanchored search, starting from each possible text position.
  // Notice that we have to try the empty string at the end of the text,
  // so the loop condition is pos <= text_size, not pos < text_size.
  // This looks like it's quadratic in the size of the text,
  // but we are not clearing visited_ between calls to TrySearch,
  // so no work is duplicated and it ends up still being linear.
  for (size_t pos = 0; pos <= text_size; pos++) {
    // Try to use prefix accel (e.g. memchr) to skip ahead.
    if (pos < text_size && prog_->can_prefix_accel()) {
      absl::string_view rem = Slice(text, pos, text_size - pos);
      const void* next = prog_->PrefixAccel(rem.data(), rem.size());
      if (next == NULL) {
        pos = text_size;
      } else {
        pos = static_cast<size_t>(
            static_cast<const char*>(next) - text.data());
      }
    }

    cap_[0] = pos;
    if (TrySearch(prog_->start(), pos))  // Match must be leftmost; done.
      return true;
  }
  return false;
}

// Bit-state search.
bool Prog::SearchBitState(absl::string_view text, absl::string_view context,
                          Anchor anchor, MatchKind kind,
                          absl::string_view* match, int nmatch) {
  if (nmatch < 0 || nmatch > std::numeric_limits<int>::max() / 2 ||
      (nmatch > 0 && match == NULL))
    return false;

  // If full match, we ask for an anchored longest match
  // and then check that match[0] == text.
  // So make sure match[0] exists.
  absl::string_view sp0;
  if (kind == kFullMatch) {
    anchor = kAnchored;
    if (nmatch == 0) {
      match = &sp0;
      nmatch = 1;
    }
  }

  // Run the search.
  BitState b(this);
  bool anchored = anchor == kAnchored;
  bool longest = kind != kFirstMatch;
  if (!b.Search(text, context, anchored, longest, match, nmatch))
    return false;
  if (kind == kFullMatch && match->size() != text.size())
    return false;
  return true;
}

}  // namespace re2
