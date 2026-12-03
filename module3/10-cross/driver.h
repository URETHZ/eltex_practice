#ifndef DRIVER_H
#define DRIVER_H

/*
 * Главный цикл процесса-водителя: читает запросы из request_fd, пишет ответы
 * в reply_fd. Возвращает код завершения процесса, когда CLI закрывает pipe.
 */
int driver_run(int request_fd, int reply_fd);

#endif
