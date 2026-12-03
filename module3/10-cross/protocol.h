#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdint.h>

/*
 * Сообщения между CLI и водителем. Они фиксированного размера и меньше
 * PIPE_BUF, поэтому запись в pipe атомарна и сообщения не разрываются.
 */

enum request_type { REQ_TASK, REQ_STATUS };

struct request {
    uint32_t type;
    uint32_t seq;     /* номер запроса, чтобы отличать запоздавшие ответы */
    uint32_t seconds; /* длительность задачи для REQ_TASK */
};

enum reply_type {
    REP_ACCEPTED,  /* задача принята */
    REP_BUSY,      /* водитель занят */
    REP_AVAILABLE, /* водитель свободен */
    REP_ERROR      /* не удалось запустить таймер */
};

struct reply {
    uint32_t type;
    uint32_t seq;
    uint32_t seconds; /* оставшееся время для REP_BUSY */
};

#endif
