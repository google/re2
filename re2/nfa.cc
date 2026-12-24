// Copyright 2006-2007 The RE2 Authors.  All Rights Reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file.

// Tested by search_test.cc.
//
// Prog::SearchNFA, an NFA search.
// This is an actual NFA like the theorists talk about,
// not the pseudo-NFA found in backtracking regexp implementations.
//
// IMPLEMENTATION
//
// This algorithm is a variant of one that appeared in Rob Pike's sam editor,
// which is a variant of the one described in Thompson's 1968 CACM paper.
// See http://swtch.com/~rsc/regexp/ for various history.  The main feature
// over the DFA implementation is that it tracks submatch boundaries.
//
// When the choice of submatch boundaries is ambiguous, this particular
// implementation makes the same choices that traditional backtracking
// implementations (in particular, Perl and PCRE) do.
// Note that unlike in Perl and PCRE, this algorithm *cannot* take exponential
// time in the length of the input.
//
// Like Thompson's original machine and like the DFA implementation, this
// implementation notices a match only once it is one byte past it.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <algorithm>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <utility>

#include "absl/log/absl_check.h"
#include "absl/log/absl_log.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "re2/pod_array.h"
#include "re2/prog.h"
#include "re2/regexp.h"
#include "re2/sparse_array.h"
#include "re2/sparse_set.h"

namespace re2 {

static const bool ExtraDebug = false;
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

class NFA {
 public:
  NFA(Prog* prog);
  ~NFA();

  // Searches for a matching string.
  //   * If anchored is true, only considers matches starting at offset.
  //     Otherwise finds lefmost match at or after offset.
  //   * If longest is true, returns the longest match starting
  //     at the chosen start point.  Otherwise returns the so-called
  //     left-biased match, the one traditional backtracking engines
  //     (like Perl and PCRE) find.
  // Records submatch boundaries in submatch[1..nsubmatch-1].
  // Submatch[0] is the entire match.  When there is a choice in
  // which text matches each subexpression, the submatch boundaries
  // are chosen to match what a backtracking implementation would choose.
  bool Search(absl::string_view text, absl::string_view context, bool anchored,
              bool longest, absl::string_view* submatch, int nsubmatch);

 private:
  struct Thread {
    union {
      int ref;
      Thread* next;  // when on free list
    };
    std::unique_ptr<size_t[]> capture;
  };

  // State for explicit stack in AddToThreadq.
  struct AddState {
    int id;     // Inst to process
    Thread* t;  // if not null, set t0 = t before processing id
  };

  // Threadq is a list of threads.  The list is sorted by the order
  // in which Perl would explore that particular state -- the earlier
  // choices appear earlier in the list.
  typedef SparseArray<Thread*> Threadq;

  inline Thread* AllocThread();
  inline Thread* Incref(Thread* t);
  inline void Decref(Thread* t);

  // Follows all empty arrows from id0 and enqueues all the states reached.
  // Enqueues only the ByteRange instructions that match byte c.
  // context_ and text_ are used (with pos) for evaluating empty-width specials.
  // pos is the current offset in text_, and t0 is the current thread.
  void AddToThreadq(Threadq* q, int id0, int c, size_t pos, Thread* t0);

  // Run runq on byte c, appending new states to nextq.
  // Updates matched_ and match_ as new, better matches are found.
  // context_ and text_ are used (with pos) for evaluating empty-width specials.
  // pos is the offset of byte c in text_ for AddToThreadq;
  // pos-1 will be used when processing Match instructions.
  // Frees all the threads on runq.
  // If there is a shortcut to the end, returns that shortcut.
  int Step(Threadq* runq, Threadq* nextq, int c, size_t pos);

  // Returns text version of capture information, for debugging.
  std::string FormatCapture(const std::unique_ptr<size_t[]>& capture);

  void CopyCapture(std::unique_ptr<size_t[]>* dst,
                   const std::unique_ptr<size_t[]>& src) {
    absl::Span<const size_t> s(src.get(), static_cast<size_t>(ncapture_));
    absl::Span<size_t> d(dst->get(), static_cast<size_t>(ncapture_));
    std::copy(s.begin(), s.end(), d.begin());
  }

  Prog* prog_;                        // underlying program
  int start_;                         // start instruction in program
  int ncapture_;                      // number of submatches to track
  bool longest_;                      // whether searching for longest match
  bool endmatch_;                     // whether match must end at text.end()
  absl::string_view text_;            // text being searched
  absl::string_view context_;         // greater context of text searched
  size_t context_offset_;             // offset of text in context
  Threadq q0_, q1_;                   // pre-allocated for Search.
  PODArray<AddState> stack_;          // pre-allocated for AddToThreadq
  std::deque<Thread> arena_;          // thread arena
  Thread* freelist_;                  // thread freelist
  std::unique_ptr<size_t[]> match_;   // best match so far (offsets/kNoCapture)
  bool matched_;                      // any match so far?

  NFA(const NFA&) = delete;
  NFA& operator=(const NFA&) = delete;
};

NFA::NFA(Prog* prog) {
  prog_ = prog;
  start_ = prog_->start();
  ncapture_ = 0;
  longest_ = false;
  endmatch_ = false;
  context_offset_ = 0;
  freelist_ = NULL;
  matched_ = false;
  if (prog_->size() <= 0) {
    start_ = 0;
    return;
  }
  q0_.resize(prog_->size());
  q1_.resize(prog_->size());
  // See NFA::AddToThreadq() for why this is so.
  int64_t nstack64 =
      2 * static_cast<int64_t>(prog_->inst_count(kInstCapture)) +
      static_cast<int64_t>(prog_->inst_count(kInstEmptyWidth)) +
      static_cast<int64_t>(prog_->inst_count(kInstNop)) + 1;  // + 1 for start
  if (nstack64 <= 0 || nstack64 > std::numeric_limits<int>::max()) {
    start_ = 0;
    return;
  }
  stack_ = PODArray<AddState>(static_cast<int>(nstack64));
}

NFA::~NFA() = default;

NFA::Thread* NFA::AllocThread() {
  Thread* t = freelist_;
  if (t != NULL) {
    freelist_ = t->next;
    t->ref = 1;
    // We don't need to touch t->capture because
    // the caller will immediately overwrite it.
    return t;
  }
  arena_.emplace_back();
  t = &arena_.back();
  t->ref = 1;
  t->capture.reset(new size_t[static_cast<size_t>(ncapture_)]);
  return t;
}

NFA::Thread* NFA::Incref(Thread* t) {
  ABSL_DCHECK(t != NULL);
  t->ref++;
  return t;
}

void NFA::Decref(Thread* t) {
  ABSL_DCHECK(t != NULL);
  t->ref--;
  if (t->ref > 0)
    return;
  ABSL_DCHECK_EQ(t->ref, 0);
  t->next = freelist_;
  freelist_ = t;
}

// Follows all empty arrows from id0 and enqueues all the states reached.
// Enqueues only the ByteRange instructions that match byte c.
// context_ and text_ are used (with pos) for evaluating empty-width specials.
// pos is the current offset in text_, and t0 is the current thread.
void NFA::AddToThreadq(Threadq* q, int id0, int c, size_t pos, Thread* t0) {
  if (id0 == 0)
    return;

  // Use stack_ to hold our stack of instructions yet to process.
  // It was preallocated as follows:
  //   two entries per Capture;
  //   one entry per EmptyWidth; and
  //   one entry per Nop.
  // This reflects the maximum number of stack pushes that each can
  // perform. (Each instruction can be processed at most once.)
  absl::Span<AddState> stk(stack_.data(), static_cast<size_t>(stack_.size()));
  size_t nstk = 0;

  stk[nstk++] = {id0, NULL};
  while (nstk > 0) {
    ABSL_DCHECK_LE(nstk, stk.size());
    AddState a = stk[--nstk];

  Loop:
    if (a.t != NULL) {
      // t0 was a thread that we allocated and copied in order to
      // record the capture, so we must now decref it.
      Decref(t0);
      t0 = a.t;
    }

    int id = a.id;
    if (id == 0)
      continue;
    if (q->has_index(id)) {
      if (ExtraDebug)
        absl::FPrintF(stderr, "  [%d%s]\n", id, FormatCapture(t0->capture));
      continue;
    }

    // Create entry in q no matter what.  We might fill it in below,
    // or we might not.  Even if not, it is necessary to have it,
    // so that we don't revisit id0 during the recursion.
    q->set_new(id, NULL);
    Thread** tp = &q->get_existing(id);
    int j;
    Thread* t;
    Prog::Inst* ip = prog_->inst(id);
    switch (ip->opcode()) {
    default:
      ABSL_LOG(DFATAL) << "unhandled " << ip->opcode() << " in AddToThreadq";
      break;

    case kInstFail:
      break;

    case kInstAltMatch:
      // Save state; will pick up at next byte.
      t = Incref(t0);
      *tp = t;

      ABSL_DCHECK(!ip->last());
      a = {id + 1, NULL};
      goto Loop;

    case kInstNop:
      if (!ip->last())
        stk[nstk++] = {id + 1, NULL};

      // Continue on.
      a = {ip->out(), NULL};
      goto Loop;

    case kInstCapture:
      if (!ip->last())
        stk[nstk++] = {id + 1, NULL};

      if ((j = ip->cap()) >= 0 && j < ncapture_) {
        // Push a dummy whose only job is to restore t0
        // once we finish exploring this possibility.
        stk[nstk++] = {0, t0};

        // Record capture.
        t = AllocThread();
        CopyCapture(&t->capture, t0->capture);
        t->capture[static_cast<size_t>(j)] = pos;
        t0 = t;
      }
      a = {ip->out(), NULL};
      goto Loop;

    case kInstByteRange:
      if (!ip->Matches(c))
        goto Next;

      // Save state; will pick up at next byte.
      t = Incref(t0);
      *tp = t;
      if (ExtraDebug)
        absl::FPrintF(stderr, " + %d%s\n", id, FormatCapture(t0->capture));

      if (ip->hint() == 0)
        break;
      a = {id + ip->hint(), NULL};
      goto Loop;

    case kInstMatch:
      // Save state; will pick up at next byte.
      t = Incref(t0);
      *tp = t;
      if (ExtraDebug)
        absl::FPrintF(stderr, " ! %d%s\n", id, FormatCapture(t0->capture));

    Next:
      if (ip->last())
        break;
      a = {id + 1, NULL};
      goto Loop;

    case kInstEmptyWidth:
      if (!ip->last())
        stk[nstk++] = {id + 1, NULL};

      // Continue on if we have all the right flag bits.
      if (static_cast<uint32_t>(ip->empty()) &
          ~Prog::EmptyFlags(context_, OffsetPtr(text_, pos)))
        break;
      a = {ip->out(), NULL};
      goto Loop;
    }
  }
}

// Run runq on byte c, appending new states to nextq.
// Updates matched_ and match_ as new, better matches are found.
// context_ and text_ are used (with pos) for evaluating empty-width specials.
// pos is the offset of byte c in text_ for AddToThreadq;
// pos-1 will be used when processing Match instructions.
// Frees all the threads on runq.
// If there is a shortcut to the end, returns that shortcut.
int NFA::Step(Threadq* runq, Threadq* nextq, int c, size_t pos) {
  nextq->clear();

  absl::Span<Threadq::IndexValue> run_entries(
      runq->begin(), static_cast<size_t>(runq->size()));
  for (size_t idx = 0; idx < run_entries.size(); ++idx) {
    Thread* t = run_entries[idx].value();
    if (t == NULL)
      continue;

    if (longest_) {
      // Can skip any threads started after our current best match.
      if (matched_ && match_[0] < t->capture[0]) {
        Decref(t);
        continue;
      }
    }

    int id = run_entries[idx].index();
    Prog::Inst* ip = prog_->inst(id);

    switch (ip->opcode()) {
      default:
        // Should only see the values handled below.
        ABSL_LOG(DFATAL) << "Unhandled " << ip->opcode() << " in step";
        break;

      case kInstByteRange:
        AddToThreadq(nextq, ip->out(), c, pos, t);
        break;

      case kInstAltMatch:
        if (idx != 0)
          break;
        // The match is ours if we want it.
        if (ip->greedy(prog_) || longest_) {
          CopyCapture(&match_, t->capture);
          matched_ = true;

          Decref(t);
          for (size_t k = idx + 1; k < run_entries.size(); ++k) {
            if (run_entries[k].value() != NULL)
              Decref(run_entries[k].value());
          }
          runq->clear();
          if (ip->greedy(prog_))
            return ip->out1();
          return ip->out();
        }
        break;

      case kInstMatch: {
        ABSL_DCHECK_GT(pos, size_t{0});
        size_t end_pos = pos - 1;
        if (endmatch_ && end_pos != text_.size())
          break;

        if (longest_) {
          // Leftmost-longest mode: save this match only if
          // it is either farther to the left or at the same
          // point but longer than an existing match.
          if (!matched_ || t->capture[0] < match_[0] ||
              (t->capture[0] == match_[0] && end_pos > match_[1])) {
            CopyCapture(&match_, t->capture);
            match_[1] = end_pos;
            matched_ = true;
          }
        } else {
          // Leftmost-biased mode: this match is by definition
          // better than what we've already found (see next line).
          CopyCapture(&match_, t->capture);
          match_[1] = end_pos;
          matched_ = true;

          // Cut off the threads that can only find matches
          // worse than the one we just found: don't run the
          // rest of the current Threadq.
          Decref(t);
          for (size_t k = idx + 1; k < run_entries.size(); ++k) {
            if (run_entries[k].value() != NULL)
              Decref(run_entries[k].value());
          }
          runq->clear();
          return 0;
        }
        break;
      }
    }
    Decref(t);
  }
  runq->clear();
  return 0;
}

std::string NFA::FormatCapture(const std::unique_ptr<size_t[]>& capture) {
  std::string s;
  for (size_t i = 0; i < static_cast<size_t>(ncapture_); i += 2) {
    if (capture[i] == kNoCapture)
      s += "(?,?)";
    else if (capture[i + 1] == kNoCapture)
      s += absl::StrFormat("(%zu,?)", capture[i] + context_offset_);
    else
      s += absl::StrFormat("(%zu,%zu)",
                           capture[i] + context_offset_,
                           capture[i + 1] + context_offset_);
  }
  return s;
}

bool NFA::Search(absl::string_view text, absl::string_view context,
                 bool anchored, bool longest, absl::string_view* submatch,
                 int nsubmatch) {
  if (start_ <= 0 || start_ >= prog_->size())
    return false;

  if (context.data() == NULL) {
    if (context.size() != 0) {
      ABSL_LOG(DFATAL) << "null context with non-zero size";
      return false;
    }
    context = text;
  }

  // Sanity check: make sure that text lies within context.
  if (!ContainsText(context, text)) {
    ABSL_LOG(DFATAL) << "context does not contain text";
    return false;
  }

  if (prog_->anchor_start() && context.data() != text.data())
    return false;
  if (prog_->anchor_end() &&
      OffsetPtr(context, context.size()) != OffsetPtr(text, text.size()))
    return false;
  anchored |= prog_->anchor_start();
  if (prog_->anchor_end()) {
    longest = true;
    endmatch_ = true;
  }

  if (nsubmatch < 0) {
    ABSL_LOG(DFATAL) << "Bad args: nsubmatch=" << nsubmatch;
    return false;
  }
  if (nsubmatch > std::numeric_limits<int>::max() / 2 ||
      (nsubmatch > 0 && submatch == NULL)) {
    return false;
  }
  if (text.size() == std::numeric_limits<size_t>::max())
    return false;

  absl::Span<absl::string_view> submatch_span(
      submatch, static_cast<size_t>(nsubmatch));

  // Save search parameters.
  ncapture_ = 2 * nsubmatch;
  longest_ = longest;
  text_ = text;
  context_ = context;

  if (nsubmatch == 0) {
    // We need to maintain match[0], both to distinguish the
    // longest match (if longest is true) and also to tell
    // whether we've seen any matches at all.
    ncapture_ = 2;
  }

  match_.reset(new size_t[static_cast<size_t>(ncapture_)]);
  absl::Span<size_t> match_span(match_.get(), static_cast<size_t>(ncapture_));
  std::fill(match_span.begin(), match_span.end(), kNoCapture);
  matched_ = false;

  // For debugging prints.
  context_offset_ = text.data() == NULL
                        ? 0
                        : static_cast<size_t>(text.data() - context.data());
  const size_t text_size = text.size();

  if (ExtraDebug)
    absl::FPrintF(stderr, "NFA::Search %s (context: %s) anchored=%d longest=%d\n",
                  text, context, anchored, longest);

  // Set up search.
  Threadq* runq = &q0_;
  Threadq* nextq = &q1_;
  runq->clear();
  nextq->clear();

  // Loop over the text, stepping the machine.
  for (size_t pos = 0;; pos++) {
    if (ExtraDebug) {
      int c = 0;
      if (pos == 0 && context_offset_ == 0)
        c = '^';
      else if (pos > text_size)
        c = '$';
      else if (pos < text_size)
        c = static_cast<unsigned char>(text[pos]);

      absl::FPrintF(stderr, "%c:", c);
      absl::Span<Threadq::IndexValue> entries(
          runq->begin(), static_cast<size_t>(runq->size()));
      for (size_t i = 0; i < entries.size(); ++i) {
        Thread* t = entries[i].value();
        if (t == NULL)
          continue;
        absl::FPrintF(stderr, " %d%s", entries[i].index(),
                      FormatCapture(t->capture));
      }
      absl::FPrintF(stderr, "\n");
    }

    // This is a no-op the first time around the loop because runq is empty.
    int c = pos < text_size ? static_cast<unsigned char>(text[pos]) : -1;
    int id = Step(runq, nextq, c, pos);
    ABSL_DCHECK_EQ(runq->size(), 0);
    using std::swap;
    swap(nextq, runq);
    nextq->clear();
    if (id != 0) {
      // We're done: full match ahead.
      pos = text_size;
      for (;;) {
        if (id <= 0 || id >= prog_->size())
          break;
        Prog::Inst* ip = prog_->inst(id);
        switch (ip->opcode()) {
          default:
            ABSL_LOG(DFATAL) << "Unexpected opcode in short circuit: "
                             << ip->opcode();
            break;

          case kInstCapture:
            if (ip->cap() >= 0 && ip->cap() < ncapture_)
              match_[static_cast<size_t>(ip->cap())] = pos;
            id = ip->out();
            continue;

          case kInstNop:
            id = ip->out();
            continue;

          case kInstMatch:
            match_[1] = pos;
            matched_ = true;
            break;
        }
        break;
      }
      break;
    }

    if (pos > text_size)
      break;

    // Start a new thread if there have not been any matches.
    // (No point in starting a new thread if there have been
    // matches, since it would be to the right of the match
    // we already found.)
    if (!matched_ && (!anchored || pos == 0)) {
      // Try to use prefix accel (e.g. memchr) to skip ahead.
      // The search must be unanchored and there must be zero
      // possible matches already.
      if (!anchored && runq->size() == 0 &&
          pos < text_size && prog_->can_prefix_accel()) {
        absl::string_view rem = Slice(text, pos, text_size - pos);
        const void* next = prog_->PrefixAccel(rem.data(), rem.size());
        if (next == NULL) {
          pos = text_size;
        } else {
          pos = static_cast<size_t>(
              static_cast<const char*>(next) - text.data());
        }
      }

      Thread* t = AllocThread();
      CopyCapture(&t->capture, match_);
      t->capture[0] = pos;
      int next_c = pos < text_size ? static_cast<unsigned char>(text[pos]) : -1;
      AddToThreadq(runq, start_, next_c, pos, t);
      Decref(t);
    }

    // If all the threads have died, stop early.
    if (runq->size() == 0) {
      if (ExtraDebug)
        absl::FPrintF(stderr, "dead\n");
      break;
    }
  }

  absl::Span<Threadq::IndexValue> remaining(
      runq->begin(), static_cast<size_t>(runq->size()));
  for (size_t i = 0; i < remaining.size(); ++i) {
    if (remaining[i].value() != NULL)
      Decref(remaining[i].value());
  }

  if (matched_) {
    for (size_t i = 0; i < submatch_span.size(); i++) {
      size_t start = match_[2 * i];
      size_t finish = match_[2 * i + 1];
      if (start == kNoCapture || finish == kNoCapture ||
          finish < start || finish > text_size) {
        submatch_span[i] = absl::string_view();
      } else {
        submatch_span[i] = Slice(text, start, finish - start);
      }
    }
    if (ExtraDebug)
      absl::FPrintF(stderr, "match (%zu,%zu)\n",
                    match_[0] + context_offset_,
                    match_[1] + context_offset_);
    return true;
  }
  return false;
}

bool Prog::SearchNFA(absl::string_view text, absl::string_view context,
                     Anchor anchor, MatchKind kind, absl::string_view* match,
                     int nmatch) {
  if (ExtraDebug)
    Dump();

  if (start() <= 0 || start() >= size())
    return false;
  if (nmatch > std::numeric_limits<int>::max() / 2 ||
      (nmatch > 0 && match == NULL))
    return false;

  NFA nfa(this);
  absl::string_view sp;
  if (kind == kFullMatch) {
    anchor = kAnchored;
    if (nmatch == 0) {
      match = &sp;
      nmatch = 1;
    }
  }
  if (!nfa.Search(text, context, anchor == kAnchored, kind != kFirstMatch,
                  match, nmatch))
    return false;
  if (kind == kFullMatch && match->size() != text.size())
    return false;
  return true;
}

// For each instruction i in the program reachable from the start, compute the
// number of instructions reachable from i by following only empty transitions
// and record that count as fanout[i].
//
// fanout holds the results and is also the work queue for the outer iteration.
// reachable holds the reached nodes for the inner iteration.
void Prog::Fanout(SparseArray<int>* fanout) {
  if (fanout == NULL)
    return;
  fanout->clear();
  if (size() <= 0 || start() < 0 || start() >= size())
    return;
  ABSL_DCHECK_EQ(fanout->max_size(), size());
  if (fanout->max_size() < size())
    return;
  SparseSet reachable(size());
  fanout->set_new(start(), 0);
  for (size_t i = 0; i < static_cast<size_t>(fanout->size()); ++i) {
    int root = absl::MakeSpan(
        fanout->begin(), static_cast<size_t>(fanout->size()))[i].index();
    int count = 0;
    reachable.clear();
    reachable.insert(root);
    for (size_t j = 0; j < static_cast<size_t>(reachable.size()); ++j) {
      int id = absl::MakeSpan(
          reachable.begin(), static_cast<size_t>(reachable.size()))[j];
      if (id < 0 || id >= size())
        continue;
      Prog::Inst* ip = inst(id);
      switch (ip->opcode()) {
        default:
          ABSL_LOG(DFATAL) << "unhandled " << ip->opcode()
                           << " in Prog::Fanout()";
          break;

        case kInstByteRange:
          if (!ip->last() && id + 1 < size())
            reachable.insert(id + 1);

          count++;
          if (ip->out() >= 0 && ip->out() < size() &&
              !fanout->has_index(ip->out())) {
            fanout->set_new(ip->out(), 0);
          }
          break;

        case kInstAltMatch:
          ABSL_DCHECK(!ip->last());
          if (!ip->last() && id + 1 < size())
            reachable.insert(id + 1);
          break;

        case kInstCapture:
        case kInstEmptyWidth:
        case kInstNop:
          if (!ip->last() && id + 1 < size())
            reachable.insert(id + 1);

          if (ip->out() >= 0 && ip->out() < size())
            reachable.insert(ip->out());
          break;

        case kInstMatch:
          if (!ip->last() && id + 1 < size())
            reachable.insert(id + 1);
          break;

        case kInstFail:
          break;
      }
    }
    absl::MakeSpan(
        fanout->begin(), static_cast<size_t>(fanout->size()))[i].value() =
        count;
  }
}

}  // namespace re2
