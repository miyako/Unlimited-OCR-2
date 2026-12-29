/*
 * MSVC compatibility shim for the pinned upstream C sources (uocr_core,
 * uocr_api). Force-included only for C targets when compiling with MSVC.
 *
 * MSVC's C11 mode still lacks _Thread_local, max_align_t and _Static_assert,
 * and <stdatomic.h> additionally requires /std:c11 +
 * /experimental:c11atomics (set in cli/CMakeLists.txt).
 */
#ifndef UOCR_MSC_COMPAT_H
#define UOCR_MSC_COMPAT_H

#if defined(_MSC_VER) && !defined(__clang__)

#define _Thread_local __declspec(thread)

/* MSVC does not define max_align_t; this union matches its alignment role. */
typedef union uocr_msc_max_align {
    long double ld;
    double d;
    long long ll;
    void *p;
    long l;
} uocr_msc_max_align_t;
#define max_align_t uocr_msc_max_align_t

/* File-scope _Static_assert equivalent; __LINE__ keeps names unique. */
#define _Static_assert(condition, message) \
    typedef char uocr_static_assert_##__COUNTER__[(condition) ? 1 : -1]

#endif /* _MSC_VER && !__clang__ */

#endif /* UOCR_MSC_COMPAT_H */
