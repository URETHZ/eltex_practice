#ifndef CLIENT_TABLE_H
#define CLIENT_TABLE_H

#include <stddef.h>
#include <stdint.h>

/*
 * Хеш-таблица с цепочками: ключ - (ip, port) клиента, значение - счётчик
 * сообщений. Поиск, вставка и удаление - в среднем O(1).
 */

struct client_node {
    uint32_t ip;
    uint16_t port;
    uint64_t counter;
    struct client_node *next;
};

struct client_table {
    struct client_node **buckets;
    size_t capacity; /* всегда степень двойки */
    size_t size;
};

int table_init(struct client_table *table);

/*
 * Увеличивает счётчик клиента (создавая запись при необходимости) и
 * возвращает новое значение. 0 - не хватило памяти.
 */
uint64_t table_increment(struct client_table *table, uint32_t ip, uint16_t port);

/* Удаляет клиента. 1 - удалён, 0 - такого не было. */
int table_remove(struct client_table *table, uint32_t ip, uint16_t port);

void table_free(struct client_table *table);

#endif
