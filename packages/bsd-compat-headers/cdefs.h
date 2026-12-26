/* sys/cdefs.h: the traditional BSD and glibc macros, for sources which expect
 * them. musl deliberately has no such header. Part of Andesite Linux, MIT. */
#ifndef _SYS_CDEFS_H
#define _SYS_CDEFS_H

#ifdef __cplusplus
# define __BEGIN_DECLS extern "C" {
# define __END_DECLS }
#else
# define __BEGIN_DECLS
# define __END_DECLS
#endif

#define __P(args) args
#define __PMT(args) args
#define __CONCAT(x, y) x ## y
#define __STRING(x) #x

#ifndef __cplusplus
# define __THROW
# define __NTH(fct) fct
#else
# define __THROW noexcept(true)
# define __NTH(fct) fct __THROW
#endif

#ifndef __GNUC_PREREQ
# define __GNUC_PREREQ(maj, min) \
	((__GNUC__ << 16) + __GNUC_MINOR__ >= ((maj) << 16) + (min))
#endif

#ifndef __predict_true
# define __predict_true(e) __builtin_expect(!!(e), 1)
# define __predict_false(e) __builtin_expect(!!(e), 0)
#endif
#ifndef __offsetof
# define __offsetof(type, field) __builtin_offsetof(type, field)
#endif
#ifndef __containerof
# define __containerof(x, s, m) \
	((s *)(void *)((char *)(__UINTPTR_TYPE__)(x) - __builtin_offsetof(s, m)))
#endif
#ifndef __DECONST
# define __DECONST(type, var) ((type)(__UINTPTR_TYPE__)(const void *)(var))
#endif

#endif
