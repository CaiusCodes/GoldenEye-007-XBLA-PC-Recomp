// ge - reads of guest memory that may land on an unmapped page.
//
// The native renderer and its probe read guest memory at addresses the game
// hands them (texture, vertex and shader pointers). A bad one must cost a
// texture or a draw, not the game. On Windows that is __try / __except (the
// files are built with -fasync-exceptions). Elsewhere the same blocks use
// sigsetjmp: a handler in the SDK's exception chain (rex::arch::ExceptionHandler,
// which owns SIGSEGV / SIGBUS) jumps back out of a faulting read inside a
// guarded block; any other fault goes on to the SDK's handling as before.
//
//   GE_GUARD_BEGIN
//     ... reads ...
//   GE_GUARD_FAULT
//     return false;   // a read faulted
//   GE_GUARD_END
//
// Guarded blocks may return or nest. Locals changed inside the block and read
// after a fault must be volatile (setjmp rules); the blocks here only return.
#pragma once

#if defined(_WIN32)

#define GE_GUARD_BEGIN __try {
#define GE_GUARD_FAULT } __except (EXCEPTION_EXECUTE_HANDLER) {
#define GE_GUARD_END }

#else

#include <csetjmp>
#include <csignal>

#include <pthread.h>

namespace ge::guard {

struct Frame {
  sigjmp_buf env;
};

// The innermost guarded block of this thread (none: faults are not ours).
inline thread_local Frame* current = nullptr;

// Puts the jump-out handler into the SDK's exception chain (once).
void InstallOnce();

// Leaves `current` as it was when the block ends, by return or by a fault.
struct Scope {
  Frame* previous;
  explicit Scope(Frame* p) : previous(p) {}
  ~Scope() { current = previous; }
};

// The fault arrived with SIGSEGV / SIGBUS blocked (the handler's own mask);
// sigsetjmp(.., 0) skips the costly mask save, so unblock them again here.
inline void Unblock() {
  sigset_t set;
  sigemptyset(&set);
  sigaddset(&set, SIGSEGV);
  sigaddset(&set, SIGBUS);
  pthread_sigmask(SIG_UNBLOCK, &set, nullptr);
}

}  // namespace ge::guard

#define GE_GUARD_BEGIN                                                 \
  {                                                                    \
    ge::guard::InstallOnce();                                          \
    ge::guard::Frame ge_guard_frame_;                                  \
    ge::guard::Scope ge_guard_scope_(ge::guard::current);              \
    if (sigsetjmp(ge_guard_frame_.env, 0) == 0) {                      \
      ge::guard::current = &ge_guard_frame_;
#define GE_GUARD_FAULT                                                 \
    } else {                                                           \
      ge::guard::current = ge_guard_scope_.previous;                   \
      ge::guard::Unblock();
#define GE_GUARD_END                                                   \
    }                                                                  \
  }

#endif
