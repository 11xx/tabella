#ifndef TAB_CPU_H
#define TAB_CPU_H

#include <stdbool.h>

/*
 * Vector code is compiled for its processor function by function, and chosen when the program runs. TAB_PLAIN leaves
 * all of it out, for tests.
 */
#if defined(_WIN32) && !defined(__clang__)
#define TAB_X86 0 /* gcc keeps vectors of 32 bytes on a stack that Windows aligns to 16, and then expects 32 */
#elif !defined(TAB_PLAIN) && defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#define TAB_X86 1
/* What cannot be asked for is not used either: clang knows the name of lzcnt since version 19. */
#if defined(__clang__) && (__clang_major__ < 19 || defined(__apple_build_version__))
#define TAB_AVX2 __attribute__((target("avx2,bmi,bmi2,popcnt")))
#define TAB_HAS_LZCNT 1
#else
#define TAB_AVX2 __attribute__((target("avx2,bmi,bmi2,lzcnt,popcnt")))
#define TAB_HAS_LZCNT __builtin_cpu_supports("lzcnt")
#endif
#else
#define TAB_X86 0
#endif

/* Every 64-bit ARM has NEON, so that there is nothing to choose. */
#if !defined(TAB_PLAIN) && defined(__aarch64__) && defined(__ARM_NEON) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define TAB_ARM 1
#define TAB_AVX2
#else
#define TAB_ARM 0
#endif
#define TAB_VECTORS (TAB_X86 || TAB_ARM) /* code that vectors.h makes fit for both */

static inline bool tab_cpu_has_avx2(void) {
#if TAB_X86
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("bmi") && __builtin_cpu_supports("bmi2") &&
           TAB_HAS_LZCNT && __builtin_cpu_supports("popcnt");
#else
    return false;
#endif
}

/* Whether code under TAB_VECTORS runs here. */
static inline bool tab_cpu_has_vectors(void) {
    return TAB_ARM || tab_cpu_has_avx2();
}

#endif
