#ifndef HOST_STUB_GLOB_H
#define HOST_STUB_GLOB_H
#include <stddef.h>
typedef struct { size_t gl_pathc; char **gl_pathv; } glob_t;
int glob(const char *pattern, int flags, void *errfunc, glob_t *result);
void globfree(glob_t *result);
#endif
