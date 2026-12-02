#ifndef AMITY_NET_H
#define AMITY_NET_H

/* Сеть AmityLink на Winsock 1.1 (wsock32.lib).
   Все операции неблокирующие: net_poll() вызывается из таймера окна и
   продвигает состояние «поиск -> подключение -> обмен -> потеря связи».
   Модуль не знает о протоколе: он только возит строки. */

#define AMITY_NET_DISCOVER_PORT 47890
#define AMITY_NET_DEFAULT_PORT  47891
/* Предел длины одной строки протокола без перевода строки.  Приёмный
   накопитель в net.cpp вмещает несколько таких строк (пачку из одного
   TCP-сегмента), но отдельная строка длиннее лимита роняется. */
#define AMITY_NET_LINE_MAX      512
#define AMITY_NET_HOST_MAX      48

/* состояния */
#define AMITY_NET_IDLE       0
#define AMITY_NET_DISCOVER   1
#define AMITY_NET_CONNECTING 2
#define AMITY_NET_CONNECTED  3
#define AMITY_NET_OFFLINE    4

int  net_start(void);      /* 1 — Winsock поднят, 0 — сеть недоступна */
void net_shutdown(void);
void net_poll(void);       /* шаг конечного автомата, без ожидания */

void net_set_fallback(const char *host, int port);   /* Host= и Port= из INI */
void net_set_broadcast(const char *addr);            /* Broadcast= из INI */
void net_set_discover_port(int port);                /* DiscoverPort= из INI */

int  net_state(void);
int  net_is_connected(void);
int  net_send_line(const char *line);                /* 1 — строка ушла целиком */

/* Готовая строка без \r\n. 1 — строка есть, 0 — больше нет, -1 — ошибка. */
int  net_read_line(char *out, int cap);

/* 1 однократно сразу после установления TCP: приложение шлёт HELLO. */
int  net_take_connected(void);

const char *net_host_addr(void);    /* IP найденного хоста */
const char *net_host_name(void);    /* имя из ответа на поиск */
const char *net_local_addr(void);   /* IP планшета после подключения */
int  net_peer_port(void);           /* порт TCP хоста: из ответа на поиск или из INI */
const char *net_last_error(void);   /* короткий текст последней ошибки, CP1251 */
void net_clear_error(void);         /* связь восстановлена: очистить текст ошибки */

/* Журнал amity.log рядом с EXE: время, событие, код Winsock. */
void amity_log(const char *event, int code);

#endif
