#include <malloc.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"

/* common/heap_lock.c with stand-ins for musl's four functions, which call
   one another through the wrappers as ld.lld links them on the console
   (calloc and realloc reach malloc and free through __wrap_*). Each
   stand-in checks that no other thread is inside the allocator. */

#define THREADS 4
#define ROUNDS 20000

void* __wrap_malloc(size_t size);
void __wrap_free(void* p);
void* __wrap_calloc(size_t count, size_t size);
void* __wrap_realloc(void* p, size_t size);

/* Who is inside the allocator: kept by the stand-ins, under the lock being
   tested. */
static pthread_t g_inside;
static int g_inside_depth;
static int g_overlaps;

static void enter(void)
{
    if(g_inside_depth > 0 && !pthread_equal(g_inside, pthread_self()))
        __atomic_add_fetch(&g_overlaps, 1, __ATOMIC_RELAXED);
    g_inside = pthread_self();
    g_inside_depth++;
}

static void leave(void)
{
    g_inside_depth--;
}

void* __real_malloc(size_t size)
{
    enter();
    void* p = malloc(size);
    leave();
    return p;
}

void __real_free(void* p)
{
    enter();
    free(p);
    leave();
}

void* __real_calloc(size_t count, size_t size)
{
    enter();
    void* p = __wrap_malloc(count * size);
    if(p)
        memset(p, 0, count * size);
    leave();
    return p;
}

void* __real_realloc(void* p, size_t size)
{
    enter();
    void* q = __wrap_malloc(size);
    if(q && p)
    {
        size_t old = malloc_usable_size(p);
        memcpy(q, p, old < size ? old : size);
    }
    __wrap_free(p);
    leave();
    return q;
}

/* Returns the number of wrong results (CHECK is for the main thread). */
static void* worker(void* arg)
{
    (void)arg;
    intptr_t wrong = 0;
    for(int i = 0; i < ROUNDS; i++)
    {
        char* a = __wrap_malloc(16);
        char* b = __wrap_calloc(4, 8);
        if(!a || !b || b[31] != 0)
            wrong++;
        if(a)
            memset(a, 1, 16);
        a = __wrap_realloc(a, 64);
        if(!a || a[15] != 1)
            wrong++;
        __wrap_free(a);
        __wrap_free(b);
    }
    return (void*)wrong;
}

int main(void)
{
    pthread_t t[THREADS];
    for(int i = 0; i < THREADS; i++)
        CHECK_EQ_INT(pthread_create(&t[i], NULL, worker, NULL), 0);
    for(int i = 0; i < THREADS; i++)
    {
        void* wrong = NULL;
        pthread_join(t[i], &wrong);
        CHECK_EQ_INT((intptr_t)wrong, 0);
    }
    CHECK_EQ_INT(g_overlaps, 0);
    CHECK_EQ_INT(g_inside_depth, 0);
    return check_report("test_heap_lock");
}
