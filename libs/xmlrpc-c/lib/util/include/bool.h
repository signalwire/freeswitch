/* This takes the place of C99 stdbool.h, which at least some Windows
   compilers don't have.  (October 2005).

   Before June 2026, Xmlrpc-c never used <stdbool.h>.  For most of its life,
   it just defined bool, true, and false here.  For a brief period in 2025-26,
   Xmlrpc-c defined bool, true, and false unless the compiler was C23 or
   better, in which case Xmlrpc-c relied on the built-in bool type.  But we
   found the musl libc actually defines '__bool_true_false_are_defined' even
   though it doesn't define those things, so to work around that, we now use
   <stdbool.h> whenever it is available.
*/

#ifdef __cplusplus
/* bool has always been part of the C++ language */
#elif __STDC_VERSION__ >= 199901L
/* bool is part of the C99 standard, via stdbool.h */
#include <stdbool.h>
/* Note that bool is native to the compiler starting in C23 -- no stdbool.h
   required; for simplicity, we don't take advantage of that.
*/
#else
/* At least the GNU compiler defines __bool_true_false_are_defined */
#ifndef __bool_true_false_are_defined
#define __bool_true_false_are_defined
typedef enum {
    false = 0,
    true = 1
} bool;
#endif
#endif

