#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <unistd.h>

void *realloc(void *pointer, size_t size);

void *realloc(void *pointer, size_t size)
{
    static unsigned long calls = 0;
    const char *requested = getenv("NEUROS_TEST_FAIL_REALLOC");
    union {
        void *object;
        void *(*function)(void *, size_t);
    } original;

    calls++;
    if(requested != NULL && calls == strtoul(requested, NULL, 10)) { errno = ENOMEM; return(NULL); }
    original.object = dlsym(RTLD_NEXT, "realloc");
    if(original.object == NULL) { _exit(127); }
    return(original.function(pointer, size));
}
