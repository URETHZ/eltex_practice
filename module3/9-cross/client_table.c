#include "client_table.h"

#include <stdlib.h>

#define INITIAL_CAPACITY 16

static size_t bucket_index(uint32_t ip, uint16_t port, size_t capacity)
{
    uint64_t key = ((uint64_t)ip << 16) | port;

    /* Мультипликативное хеширование (метод Кнута). */
    key *= 0x9E3779B97F4A7C15ULL;
    return (size_t)(key >> 32) & (capacity - 1);
}

int table_init(struct client_table *table)
{
    table->buckets = calloc(INITIAL_CAPACITY, sizeof(*table->buckets));
    if (!table->buckets)
        return -1;
    table->capacity = INITIAL_CAPACITY;
    table->size = 0;
    return 0;
}

/* Удваивает число корзин и перераспределяет узлы. */
static void table_grow(struct client_table *table)
{
    size_t capacity = table->capacity * 2;
    struct client_node **buckets = calloc(capacity, sizeof(*buckets));
    size_t i;

    if (!buckets)
        return; /* таблица продолжит работать, только цепочки длиннее */

    for (i = 0; i < table->capacity; i++) {
        struct client_node *node = table->buckets[i];
        while (node) {
            struct client_node *next = node->next;
            size_t j = bucket_index(node->ip, node->port, capacity);
            node->next = buckets[j];
            buckets[j] = node;
            node = next;
        }
    }

    free(table->buckets);
    table->buckets = buckets;
    table->capacity = capacity;
}

uint64_t table_increment(struct client_table *table, uint32_t ip, uint16_t port)
{
    size_t i = bucket_index(ip, port, table->capacity);
    struct client_node *node;

    for (node = table->buckets[i]; node; node = node->next)
        if (node->ip == ip && node->port == port)
            return ++node->counter;

    node = malloc(sizeof(*node));
    if (!node)
        return 0;
    node->ip = ip;
    node->port = port;
    node->counter = 1;
    node->next = table->buckets[i];
    table->buckets[i] = node;
    table->size++;

    /* Коэффициент заполнения держим не выше 0.75. */
    if (table->size * 4 > table->capacity * 3)
        table_grow(table);

    return 1;
}

int table_remove(struct client_table *table, uint32_t ip, uint16_t port)
{
    struct client_node **link =
        &table->buckets[bucket_index(ip, port, table->capacity)];

    while (*link) {
        struct client_node *node = *link;
        if (node->ip == ip && node->port == port) {
            *link = node->next;
            free(node);
            table->size--;
            return 1;
        }
        link = &node->next;
    }
    return 0;
}

void table_free(struct client_table *table)
{
    size_t i;

    for (i = 0; i < table->capacity; i++) {
        struct client_node *node = table->buckets[i];
        while (node) {
            struct client_node *next = node->next;
            free(node);
            node = next;
        }
    }
    free(table->buckets);
    table->buckets = NULL;
    table->capacity = 0;
    table->size = 0;
}
