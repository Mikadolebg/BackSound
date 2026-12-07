#include <pthread.h>
#include <stddef.h>

/* Console builds (the host tests check it against stand-ins of musl's
   functions). OpenOrbis links musl's malloc, which takes its
   locks only once musl itself has created a thread (its threads_minus_1
   counter). Threads come from libkernel's pthread_create here, so that
   malloc never locks, and two threads allocating at once corrupt the
   heap. The linker sends
   every call of malloc, calloc, realloc and free through these wrappers
   (--wrap, see the Makefile), which hold one lock around each.

   ld.lld also wraps musl's own calls between them (calloc and realloc call
   malloc and free), so a thread that holds the lock may take it again: the
   lock counts its depth. It is not a recursive pthread mutex because the
   OpenOrbis headers give musl's mutex type values while libkernel expects
   FreeBSD's. */

void* __real_malloc(size_t size);
void* __real_calloc(size_t count, size_t size);
void* __real_realloc(void* p, size_t size);
void __real_free(void* p);

static pthread_mutex_t g_heap;
static int g_ready;
/* Written by the thread holding g_heap; read by any thread, which only
   needs to know whether it is that thread itself. */
static pthread_t g_owner;
static int g_depth;

/* Before main, while a single thread runs: allocations made before this
   need no lock. */
__attribute__((constructor)) static void heap_lock_init(void)
{
    g_ready = pthread_mutex_init(&g_heap, NULL) == 0;
}

static void heap_lock(void)
{
    if(!g_ready)
        return;
    pthread_t self = pthread_self();
    int depth = __atomic_load_n(&g_depth, __ATOMIC_RELAXED);
    if(depth > 0 && pthread_equal(__atomic_load_n(&g_owner, __ATOMIC_RELAXED), self))
    {
        __atomic_store_n(&g_depth, depth + 1, __ATOMIC_RELAXED);
        return;
    }
    pthread_mutex_lock(&g_heap);
    __atomic_store_n(&g_owner, self, __ATOMIC_RELAXED);
    __atomic_store_n(&g_depth, 1, __ATOMIC_RELAXED);
}

static void heap_unlock(void)
{
    if(!g_ready)
        return;
    int depth = __atomic_load_n(&g_depth, __ATOMIC_RELAXED);
    if(depth > 1)
    {
        __atomic_store_n(&g_depth, depth - 1, __ATOMIC_RELAXED);
        return;
    }
    __atomic_store_n(&g_depth, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_owner, (pthread_t)0, __ATOMIC_RELAXED);
    pthread_mutex_unlock(&g_heap);
}

void* __wrap_malloc(size_t size)
{
    heap_lock();
    void* p = __real_malloc(size);
    heap_unlock();
    return p;
}

void* __wrap_calloc(size_t count, size_t size)
{
    heap_lock();
    void* p = __real_calloc(count, size);
    heap_unlock();
    return p;
}

void* __wrap_realloc(void* p, size_t size)
{
    heap_lock();
    void* q = __real_realloc(p, size);
    heap_unlock();
    return q;
}

void __wrap_free(void* p)
{
    heap_lock();
    __real_free(p);
    heap_unlock();
}
