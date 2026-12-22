#pragma once

#include "sys/sys-log.h"
#include "base/utils.h"

#if PD_DEVICE // assertions don't work on hardware - disable
#define dbg_assert(X)
#else
#if __GNUC__
#define dbg_assert(c) \
	if(!(c)) __builtin_trap()
#elif defined(_MSC_VER) && _MSC_VER
#define dbg_assert(c) \
	if(!(c)) __debugbreak()
#else
#define dbg_assert(c) \
	if(!(c)) *(volatile int *)0 = 0
#endif
#endif

#if PD_DEVICE
#define DEBUG_BREAK() ((void)0)
#elif defined(__clang__)
#define DEBUG_BREAK() __builtin_debugtrap()
#elif (defined(__GNUC__) || defined(__TINYC__)) && (defined(__x86_64__) || defined(__i386__))
#define DEBUG_BREAK() __asm__ volatile("int3")
#elif defined(__GNUC__) && defined(__aarch64__)
#define DEBUG_BREAK() __asm__ volatile("brk #0xf000")
#elif defined(_MSC_VER) && _MSC_VER
#define DEBUG_BREAK() __debugbreak()
#else
#define DEBUG_BREAK() ((void)0)
#endif

#define DEBUG_BREAK_IF(c) \
	do { \
		if(c) DEBUG_BREAK(); \
	} while(0)

#define dbg_static_assert(C, ID) static u8 LUNA_CONCAT(ID, __LINE__)[(C) ? 1 : -1]

// TODO: move to log_panic
#define dbg_not_implemeneted(T) \
	do { \
		log_error(T, "+++ NOT IMPLEMENTED +++"); \
		dbg_assert(0); \
		goto error; \
	} while(0);

// https://learncodethehardway.com/client/#/lesson/9725/learn-c-the-hard-way-lesson-exercise-19-zeds-awesome-debug-macros/
#define dbg_check(A, ...) \
	if(!(A)) { \
		log_error(__VA_ARGS__); \
		dbg_assert(0); \
		goto error; \
	}

#define dbg_check_warn(A, ...) \
	if(!(A)) { \
		log_warn(__VA_ARGS__); \
		goto error; \
	}

#define dbg_sentinel(T) \
	do { \
		log_error(T, "+++ BAD PATH +++"); \
		dbg_assert(0); \
		goto error; \
	} while(0);

#define dbg_check_mem(A, T) dbg_check((A), (T), "Out of memory.")
