#ifndef CACHE_H
#define CACHE_H

#include <stddef.h>
#include <pthread.h>

#define CACHE_INIT_CAP 16384

typedef struct cache_entry {
    char *url;
    char *data;
    size_t size;
    size_t capacity;
    int flag_complete;
    int flag_error;
    int refcount;
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    struct cache_entry *next;
} cache_entry_t;

int cache_init(void);
cache_entry_t *cache_get_or_create(const char *url, int *flag_created);
void cache_retain(cache_entry_t *entry);
void cache_release(cache_entry_t *entry);
int cache_append(cache_entry_t *entry, const char *buf, size_t len);
void cache_finish(cache_entry_t *entry, int flag_ok);
void cache_destroy(void);

#endif
