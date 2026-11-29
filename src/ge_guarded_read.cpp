// ge - see ge_guarded_read.h. Outside Windows only.

#include "ge_guarded_read.h"

#if !defined(_WIN32)

#include <mutex>

#include <rex/exception_handler.h>

namespace ge::guard {
namespace {

// Called from the SDK's SIGSEGV / SIGBUS handler, after its own handlers (MMIO
// and the like) declined the fault. Inside a guarded block: jump back to it.
bool JumpOut(rex::arch::Exception* /*ex*/, void* /*data*/) {
  Frame* frame = current;
  if (!frame) return false;
  current = nullptr;
  siglongjmp(frame->env, 1);
}

}  // namespace

void InstallOnce() {
  static std::once_flag once;
  std::call_once(once, [] { rex::arch::ExceptionHandler::Install(JumpOut, nullptr); });
}

}  // namespace ge::guard

#endif
