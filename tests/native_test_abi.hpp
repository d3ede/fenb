#pragma once

// MSVC cannot define free __thiscall functions. Its test bridges reserve EDX
// while keeping the native ECX/stack layout. LLVM supports the exact function
// type and needs it to avoid undefined behavior under optimization.
#if defined(_MSC_VER) && !defined(__clang__)
#define FENB_TEST_THISCALL __fastcall
#define FENB_TEST_EDX , void *
#define FENB_TEST_EDX_ARG , nullptr
#else
#define FENB_TEST_THISCALL __thiscall
#define FENB_TEST_EDX
#define FENB_TEST_EDX_ARG
#endif
