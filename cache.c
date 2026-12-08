#include <stdlib.h>
#include <string.h>
#include <pthread.h>

#include "cache.h"

static cache_entry_t *cache_head = NULL;
static pthread_mutex_t cache_mutex = PTHREAD_MUTEX_INITIALIZER;

int cache_init(void) {
    cache_head = NULL;
    return 0;
}

static cache_entry_t *create_entry(const char *url) {
    cache_entry_t *entry = malloc(sizeof(cache_entry_t));
    if (entry == NULL) {
        return NULL;
    }

    size_t url_len = strlen(url);
    entry->url = malloc(url_len + 1);
    if (entry->url == NULL) {
        free(entry);
        return NULL;
    }
    memcpy(entry->url, url, url_len + 1);

    entry->data = malloc(CACHE_INIT_CAP);
    if (entry->data == NULL) {
        free(entry->url);
        free(entry);
        return NULL;
    }

    entry->size = 0;
    entry->capacity = CACHE_INIT_CAP;
    entry->flag_complete = 0;
    entry->flag_error = 0;
    entry->refcount = 1;
    entry->next = NULL;

    if (pthread_mutex_init(&entry->mutex, NULL) != 0) {
        free(entry->data);
        free(entry->url);
        free(entry);
        return NULL;
    }
    if (pthread_cond_init(&entry->cond, NULL) != 0) {
        pthread_mutex_destroy(&entry->mutex);
        free(entry->data);
        free(entry->url);
        free(entry);
        return NULL;
    }

    return entry;
}

static void free_entry(cache_entry_t *entry) {
    pthread_cond_destroy(&entry->cond);
    pthread_mutex_destroy(&entry->mutex);
    free(entry->data);
    free(entry->url);
    free(entry);
}

cache_entry_t *cache_get_or_create(const char *url, int *flag_created) {
    pthread_mutex_lock(&cache_mutex);

    cache_entry_t *cur = cache_head;
    while (cur != NULL) {
        if (strcmp(cur->url, url) == 0) {
            pthread_mutex_lock(&cur->mutex);
            int flag_err = cur->flag_error;
            if (!flag_err) {
                cur->refcount++;
                pthread_mutex_unlock(&cur->mutex);
                *flag_created = 0;
                pthread_mutex_unlock(&cache_mutex);
                return cur;
            }
            pthread_mutex_unlock(&cur->mutex);
        }
        cur = cur->next;
    }

    cache_entry_t *entry = create_entry(url);
    if (entry == NULL) {
        *flag_created = 0;
        pthread_mutex_unlock(&cache_mutex);
        return NULL;
    }

    entry->next = cache_head;
    cache_head = entry;
    *flag_created = 1;

    pthread_mutex_unlock(&cache_mutex);
    return entry;
}

void cache_retain(cache_entry_t *entry) {
    pthread_mutex_lock(&entry->mutex);
    entry->refcount++;
    pthread_mutex_unlock(&entry->mutex);
}

void cache_release(cache_entry_t *entry) {
    pthread_mutex_lock(&cache_mutex);
    pthread_mutex_lock(&entry->mutex);

    entry->refcount--;
    int flag_free = (entry->refcount == 0 && entry->flag_error);
    if (flag_free) {
        cache_entry_t **pp = &cache_head;
        while (*pp != NULL) {
            if (*pp == entry) {
                *pp = entry->next;
                break;
            }
            pp = &(*pp)->next;
        }
    }

    pthread_mutex_unlock(&entry->mutex);
    pthread_mutex_unlock(&cache_mutex);

    if (flag_free) {
        free_entry(entry);
    }
}

int cache_append(cache_entry_t *entry, const char *buf, size_t len) {
    pthread_mutex_lock(&entry->mutex);

    if (entry->size + len > entry->capacity) {
        size_t new_cap = entry->capacity * 2;
        while (new_cap < entry->size + len) {
            new_cap *= 2;
        }
        char *new_data = realloc(entry->data, new_cap);
        if (new_data == NULL) {
            entry->flag_error = 1;
            pthread_cond_broadcast(&entry->cond);
            pthread_mutex_unlock(&entry->mutex);
            return -1;
        }
        entry->data = new_data;
        entry->capacity = new_cap;
    }

    memcpy(entry->data + entry->size, buf, len);
    entry->size += len;

    pthread_cond_broadcast(&entry->cond);
    pthread_mutex_unlock(&entry->mutex);
    return 0;
}

void cache_finish(cache_entry_t *entry, int flag_ok) {
    pthread_mutex_lock(&entry->mutex);
    if (flag_ok) {
        entry->flag_complete = 1;
    } else {
        entry->flag_error = 1;
    }
    pthread_cond_broadcast(&entry->cond);
    pthread_mutex_unlock(&entry->mutex);
}

void cache_destroy(void) {
    pthread_mutex_lock(&cache_mutex);
    cache_entry_t *cur = cache_head;
    while (cur != NULL) {
        cache_entry_t *next = cur->next;
        free_entry(cur);
        cur = next;
    }
    cache_head = NULL;
    pthread_mutex_unlock(&cache_mutex);
}
