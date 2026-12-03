#ifndef COMMON_H
#define COMMON_H

#include <netinet/in.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* Максимальная длина сообщения клиента. С запасом помещается в MTU 1500. */
#define MAX_MSG 1400
/* Ответ сервера: сообщение + пробел + номер. */
#define MAX_REPLY (MAX_MSG + 32)
/* Буфер приёма: максимальный размер IP-пакета. */
#define PACKET_BUF 65536

/*
 * Служебное сообщение о закрытии. Начинается с нулевого байта, поэтому
 * не может совпасть с обычной текстовой строкой пользователя.
 */
#define CLOSE_MSG "\0CLOSE"
#define CLOSE_MSG_LEN (sizeof(CLOSE_MSG) - 1)

/* Разобранная UDP-датаграмма. Адреса и порты - в сетевом порядке байт. */
struct datagram {
    uint32_t src_ip;
    uint32_t dst_ip;
    uint16_t src_port;
    uint16_t dst_port;
    const unsigned char *data; /* указывает внутрь буфера приёма */
    size_t len;
};

/* Выставляется обработчиком сигнала. */
extern volatile sig_atomic_t stop_requested;

/*
 * Устанавливает обработчики сигналов завершения и блокирует эти сигналы.
 * В wait_mask возвращается маска для ppoll(): сигналы доставляются только
 * во время ожидания, поэтому не теряются между проверкой флага и ожиданием.
 */
int setup_signals(sigset_t *wait_mask);

/* Raw-сокет для UDP с самостоятельным формированием IP-заголовка. */
int open_raw_socket(void);

/*
 * Обычный UDP-сокет, который только занимает порт: без него ядро отвечало
 * бы на наши датаграммы сообщением ICMP "port unreachable".
 * port - в сетевом порядке (0 - любой свободный), на выходе - занятый порт.
 */
int reserve_port(uint16_t *port);

/* Собирает IP + UDP + данные и отправляет. 0 - успех, -1 - ошибка. */
int send_udp(int fd, uint32_t src_ip, uint16_t src_port,
             uint32_t dst_ip, uint16_t dst_port,
             const void *data, size_t len);

/* Разбирает принятый IP-пакет. 0 - это корректный UDP, -1 - иначе. */
int parse_udp(const unsigned char *packet, size_t size, struct datagram *out);

/* Разбор номера порта 1..65535. 0 - успех, -1 - ошибка. */
int parse_port(const char *text, uint16_t *port);

#endif
