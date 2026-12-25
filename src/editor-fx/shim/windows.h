// The few Windows names src\party\atmos.cpp uses, for the editor's effects module (fx.wasm).
#pragma once
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
typedef int32_t LONG;
typedef unsigned long long ULONGLONG;
typedef uint32_t DWORD;
union LARGE_INTEGER { long long QuadPart; };
struct SRWLOCK { int x; };
#define SRWLOCK_INIT {0}
#define _TRUNCATE size_t(-1)
#define EXCEPTION_EXECUTE_HANDLER 1
#define __try if (true)
#define __except(x) else
inline void AcquireSRWLockShared(SRWLOCK*) {}
inline void ReleaseSRWLockShared(SRWLOCK*) {}
inline void AcquireSRWLockExclusive(SRWLOCK*) {}
inline void ReleaseSRWLockExclusive(SRWLOCK*) {}
inline LONG InterlockedExchange(volatile LONG* p, LONG v) { LONG o = *p; *p = v; return o; }
extern ULONGLONG g_fxClock;   // ms, set by the page
inline ULONGLONG GetTickCount64() { return g_fxClock; }
inline void QueryPerformanceFrequency(LARGE_INTEGER* v) { v->QuadPart = 1000; }
inline void QueryPerformanceCounter(LARGE_INTEGER* v) { v->QuadPart = (long long)g_fxClock; }
inline int _vsnprintf_s(char* b, size_t, size_t, const char*, va_list) { b[0] = 0; return 0; }   // (logging is off)
template <size_t N> int sprintf_s(char (&b)[N], const char*, ...) { b[0] = 0; return 0; }
inline int sprintf_s(char* b, size_t, const char*, ...) { b[0] = 0; return 0; }
