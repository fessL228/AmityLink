#include <windows.h>
#include <winsock.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "net.h"
#include "store.h"

/* ---------- настройки таймаутов ---------- */
#define DISCOVER_PERIOD  2000   /* период повтора UDP-поиска, мс */
#define DISCOVER_TRIES   3      /* столько попыток до резервного адреса */
#define CONNECT_TIMEOUT  5000   /* ожидание TCP-подключения, мс */
#define RX_TIMEOUT      10000   /* без единого байта — рвать соединение, мс */
#define OFFLINE_RETRY    5000   /* пауза автономного режима до нового поиска, мс */

#define DISCOVER_TEXT "AMITY-DISCOVER|1\r\n"

/* короткие тексты ошибок для s->lastError (CP1251) */
static const char *E_WINSOCK = "\xED\xE5\xF2 Winsock";
static const char *E_SOCKET  = "\xED\xE5\xF2 \xF1\xEE\xEA\xE5\xF2\xE0";
static const char *E_BIND    = "\xED\xE5 \xF3\xE4\xE0\xEB\xEE\xF1\xFC \xEE\xF2\xEA\xF0\xFB\xF2\xFC UDP";
static const char *E_HOST    = "\xF5\xEE\xF1\xF2 \xED\xE5 \xED\xE0\xE9\xE4\xE5\xED";
static const char *E_CONNECT = "\xF5\xEE\xF1\xF2 \xED\xE5 \xEE\xF2\xE2\xE5\xF7\xE0\xE5\xF2";
static const char *E_LOST    = "\xF1\xE2\xFF\xE7\xFC \xEF\xEE\xF2\xE5\xF0\xFF\xED\xE0";
static const char *E_SEND    = "\xEE\xF8\xE8\xE1\xEA\xE0 \xEE\xF2\xEF\xF0\xE0\xE2\xEA\xE8";
static const char *E_RXBUF   = "\xEF\xE5\xF0\xE5\xEF\xEE\xEB\xED\xE5\xED \xE1\xF3\xF4\xE5\xF0";

/* ---------- состояние ---------- */

static int    sWsa;                          /* Winsock запущен */
static SOCKET sTcp = INVALID_SOCKET;
static SOCKET sUdp = INVALID_SOCKET;
static int    sState = AMITY_NET_OFFLINE;
static DWORD  sStateTick;
static DWORD  sDiscoverTick;
static int    sDiscoverCount;
static DWORD  sConnectTick;
static int    sConnectFallback;              /* подключаемся к резервному адресу */
static int    sNewConnection;                /* взведён один раз после connect */
static DWORD  sLastRxTick;

static char   sFallbackHost[AMITY_NET_HOST_MAX];
static int    sFallbackPort = AMITY_NET_DEFAULT_PORT;
static char   sBroadcast[AMITY_NET_HOST_MAX] = "255.255.255.255";
static unsigned short sDiscoverPort = AMITY_NET_DISCOVER_PORT;

static char   sHostAddr[24];
static char   sHostName[32];
static char   sLocalAddr[24];
static char   sLastError[64];
static int    sPeerPort = AMITY_NET_DEFAULT_PORT;

/* Приёмный накопитель: байты складываются сюда, пока строка не закрыта \n.
   Ёмкость накопителя (AMITY_NET_RX_MAX) больше предела одной строки
   (AMITY_NET_LINE_MAX): хост шлёт пачки строк одним TCP-сегментом
   (приветствие, каскад NEWS_*), и пачка должна поместиться целиком —
   иначе «Переполнен буфер» ронял бы конец каскада и новости не доходили. */
#define AMITY_NET_RX_MAX 4096
static char   sLine[AMITY_NET_RX_MAX + 1];
static int    sLineLen;      /* занято байт в накопителе */
static int    sDropLine;     /* текущую строку роняем до \n */
static int    sLineCur;      /* длина текущей (последней) строки в накопителе */

/* ---------- служебное ---------- */

static void set_str(char *dst, int cap, const char *src)
{
    int n;
    if (cap <= 0) return;
    n = (int)strlen(src);
    if (n > cap - 1) n = cap - 1;
    memcpy(dst, src, (size_t)n);
    dst[n] = 0;
}

void amity_log(const char *event, int code)
{
    char dir[MAX_PATH];
    char path[MAX_PATH];
    SYSTEMTIME st;
    FILE *f;

    if (!amity_app_dir(dir, (int)sizeof dir)) return;
    if ((int)strlen(dir) + 10 >= (int)sizeof path) return;
    strcpy(path, dir);
    strcat(path, "amity.log");

    f = fopen(path, "a");
    if (!f) return;
    GetLocalTime(&st);
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d ",
            (int)st.wYear, (int)st.wMonth, (int)st.wDay,
            (int)st.wHour, (int)st.wMinute, (int)st.wSecond);
    fputs(event, f);
    if (code) fprintf(f, " code=%d", code);
    fputc('\n', f);
    fclose(f);
}

static void fail(const char *event, int code, const char *human)
{
    amity_log(event, code);
    if (human && human[0]) set_str(sLastError, (int)sizeof sLastError, human);
}

/* ---------- сокеты ---------- */

static void stop_tcp(void)
{
    if (sTcp != INVALID_SOCKET) {
        closesocket(sTcp);
        sTcp = INVALID_SOCKET;
    }
    sNewConnection = 0;
}

static void go_offline(void)
{
    stop_tcp();
    sState = AMITY_NET_OFFLINE;
    sStateTick = GetTickCount();
}

static int udp_open(void)
{
    struct sockaddr_in sa;
    BOOL bcast = TRUE;
    unsigned long nb = 1;

    if (sUdp != INVALID_SOCKET) return 1;
    sUdp = socket(AF_INET, SOCK_DGRAM, 0);
    if (sUdp == INVALID_SOCKET) {
        fail("udp socket", WSAGetLastError(), E_SOCKET);
        return 0;
    }
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons(0);
    sa.sin_addr.s_addr = INADDR_ANY;
    if (bind(sUdp, (struct sockaddr *)&sa, (int)sizeof sa) == SOCKET_ERROR) {
        fail("udp bind", WSAGetLastError(), E_BIND);
        closesocket(sUdp);
        sUdp = INVALID_SOCKET;
        return 0;
    }
    setsockopt(sUdp, SOL_SOCKET, SO_BROADCAST, (const char *)&bcast, (int)sizeof bcast);
    ioctlsocket(sUdp, FIONBIO, &nb);
    return 1;
}

static void send_discover(void)
{
    struct sockaddr_in sa;
    int rc;

    if (sUdp == INVALID_SOCKET) return;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons(sDiscoverPort);
    sa.sin_addr.s_addr = inet_addr(sBroadcast);
    if (sa.sin_addr.s_addr == INADDR_NONE) sa.sin_addr.s_addr = INADDR_BROADCAST;
    rc = sendto(sUdp, DISCOVER_TEXT, (int)strlen(DISCOVER_TEXT), 0,
                (struct sockaddr *)&sa, (int)sizeof sa);
    if (rc == SOCKET_ERROR) fail("discover send", WSAGetLastError(), E_SEND);
}

static void connected_now(void)
{
    struct sockaddr_in sa;
    int len = (int)sizeof sa;

    sState = AMITY_NET_CONNECTED;
    sStateTick = GetTickCount();
    sLastRxTick = sStateTick;
    sNewConnection = 1;
    sLineLen = 0;
    sLine[0] = 0;
    sDropLine = 0;
    sLineCur = 0;
    if (getsockname(sTcp, (struct sockaddr *)&sa, &len) == 0)
        set_str(sLocalAddr, (int)sizeof sLocalAddr, inet_ntoa(sa.sin_addr));
    amity_log("tcp connected", 0);
}

static int start_connect(unsigned long ip, int port, int fallback)
{
    struct sockaddr_in sa;
    unsigned long nb = 1;
    SOCKET so;

    stop_tcp();
    so = socket(AF_INET, SOCK_STREAM, 0);
    if (so == INVALID_SOCKET) {
        fail("tcp socket", WSAGetLastError(), E_SOCKET);
        go_offline();
        return 0;
    }
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port);
    sa.sin_addr.s_addr = ip;
    set_str(sHostAddr, (int)sizeof sHostAddr, inet_ntoa(sa.sin_addr));
    sPeerPort = port;
    sConnectFallback = fallback;

    ioctlsocket(so, FIONBIO, &nb);
    if (connect(so, (struct sockaddr *)&sa, (int)sizeof sa) == 0) {
        sTcp = so;
        connected_now();
        return 1;
    }
    if (WSAGetLastError() != WSAEWOULDBLOCK) {
        fail("tcp connect", WSAGetLastError(), E_CONNECT);
        closesocket(so);
        if (fallback) go_offline();
        return 0;
    }
    sTcp = so;
    sState = AMITY_NET_CONNECTING;
    sStateTick = GetTickCount();
    sConnectTick = sStateTick;
    return 1;
}

static void fallback_connect(void)
{
    unsigned long ip;

    if (!sFallbackHost[0]) {
        fail("fallback missing", 0, E_HOST);
        go_offline();
        return;
    }
    ip = inet_addr(sFallbackHost);
    if (ip == INADDR_NONE) {
        /* gethostbyname на Windows 95 может подвиснуть на WINS/DNS,
           поэтому имя в INI не разрешаем: только числовой адрес. */
        fail("fallback not an ip", 0, E_HOST);
        go_offline();
        return;
    }
    amity_log("fallback connect", (int)sFallbackPort);
    if (!start_connect(ip, sFallbackPort, 1)) go_offline();
}

static void restart_discovery(void)
{
    stop_tcp();
    sLineLen = 0;
    sLine[0] = 0;
    sDropLine = 0;
    sLineCur = 0;
    if (!udp_open()) {
        go_offline();
        return;
    }
    sState = AMITY_NET_DISCOVER;
    sDiscoverCount = 1;
    send_discover();
    sDiscoverTick = GetTickCount();
    sStateTick = sDiscoverTick;
}

/* ---------- ответ на UDP-поиск ----------
   AMITY-HOST|1|<port>|<имя ПК>; адрес берём из отправителя. */
static void handle_discover_reply(const char *buf, const struct sockaddr_in *from)
{
    const char *p = buf;
    char port[16];
    char name[64];
    int n, ip;

    if (strncmp(p, "AMITY-HOST|1|", 13) != 0) return;
    p += 13;

    n = 0;
    while (*p && *p != '|' && *p != '\r' && n < (int)sizeof port - 1) port[n++] = *p++;
    port[n] = 0;
    if (*p == '|') p++;

    n = 0;
    while (*p && *p != '\r' && *p != '\n' && n < (int)sizeof name - 1) name[n++] = *p++;
    name[n] = 0;

    if (!port[0]) return;
    ip = atoi(port);
    if (ip < 1 || ip > 65535) ip = AMITY_NET_DEFAULT_PORT;

    set_str(sHostName, (int)sizeof sHostName, name);
    set_str(sHostAddr, (int)sizeof sHostAddr, inet_ntoa(from->sin_addr));
    amity_log("host found", ip);
    start_connect(from->sin_addr.s_addr, ip, 0);
}

/* ---------- шаги автомата ---------- */

static void poll_discover(DWORD now)
{
    char buf[128];
    struct sockaddr_in from;
    int fromLen, n;

    for (;;) {
        fromLen = (int)sizeof from;
        n = recvfrom(sUdp, buf, (int)sizeof buf - 1, 0,
                     (struct sockaddr *)&from, &fromLen);
        if (n == SOCKET_ERROR) {
            int e = WSAGetLastError();
            if (e != WSAEWOULDBLOCK) fail("udp recv", e, E_LOST);
            break;
        }
        if (n <= 0) break;
        buf[n] = 0;
        handle_discover_reply(buf, &from);
        if (sState != AMITY_NET_DISCOVER) return;   /* уже подключаемся */
    }

    if (sDiscoverCount < DISCOVER_TRIES) {
        if ((DWORD)(now - sDiscoverTick) >= DISCOVER_PERIOD) {
            send_discover();
            sDiscoverCount++;
            sDiscoverTick = now;
        }
        return;
    }
    if ((DWORD)(now - sDiscoverTick) < DISCOVER_PERIOD) return;

    amity_log("discover exhausted", 0);
    set_str(sLastError, (int)sizeof sLastError, E_HOST);
    if (sFallbackHost[0]) fallback_connect();
    else go_offline();
}

static void connect_failed(void)
{
    stop_tcp();
    if (sConnectFallback) {
        go_offline();
        return;
    }
    if (sFallbackHost[0]) {
        fallback_connect();
        return;
    }
    go_offline();
}

static void poll_connecting(DWORD now)
{
    fd_set wf;
    struct timeval tv;
    int ok, err = 0, len = (int)sizeof err;

    if (sTcp == INVALID_SOCKET) {
        restart_discovery();
        return;
    }
    FD_ZERO(&wf);
    FD_SET(sTcp, &wf);
    tv.tv_sec = 0;
    tv.tv_usec = 0;
    ok = select(0, NULL, &wf, NULL, &tv);
    if (ok > 0) {
        if (getsockopt(sTcp, SOL_SOCKET, SO_ERROR, (char *)&err, &len) == SOCKET_ERROR)
            err = WSAGetLastError();
        if (err == 0) {
            connected_now();
            return;
        }
        fail("connect", err, E_CONNECT);
        connect_failed();
        return;
    }
    if (ok == SOCKET_ERROR) {
        fail("select", WSAGetLastError(), E_CONNECT);
        connect_failed();
        return;
    }
    if ((DWORD)(now - sConnectTick) > CONNECT_TIMEOUT) {
        fail("connect timeout", 0, E_CONNECT);
        connect_failed();
    }
}

/* Начало текущей строки в накопителе: позиция сразу после последнего \n.
   Нужно, чтобы при слишком длинной строке не терять уже готовые строки,
   лежащие в накопителе до неё. */
static int line_start(void)
{
    int i = sLineLen;
    while (i > 0 && sLine[i - 1] != '\n') i--;
    return i;
}

static void rx_append(const char *buf, int n)
{
    int i;

    for (i = 0; i < n; i++) {
        char ch = buf[i];
        if (sDropLine) {
            if (ch == '\n') {
                sDropLine = 0;
                sLineCur = 0;
            }
            continue;
        }
        if (ch == '\n') {
            if (sLineLen < AMITY_NET_RX_MAX) {
                sLine[sLineLen++] = '\n';
                sLine[sLineLen] = 0;
            } else {
                /* накопитель полон готовыми строками, а их ещё не разобрали:
                   лишнее роняем до перевода строки */
                fail("rx queue full", 0, E_RXBUF);
                sLineLen = line_start();
                sLine[sLineLen] = 0;
                sDropLine = 1;
                sLineCur = 0;
                continue;
            }
            sLineCur = 0;
            continue;
        }
        /* обычный байт строки */
        if (sLineCur >= AMITY_NET_LINE_MAX - 1) {
            /* одна строка длиннее предела: роняем её до \n, уже готовые
               строки в накопителе не трогаем */
            fail("rx line long", 0, E_RXBUF);
            sLineLen = line_start();
            sLine[sLineLen] = 0;
            sDropLine = 1;
            sLineCur = 0;
            continue;
        }
        if (sLineLen >= AMITY_NET_RX_MAX) {
            /* накопитель полон (приложение должно было разобрать строки
               между тиками): роняем до \n и освобождаем текущую строку */
            fail("rx queue full", 0, E_RXBUF);
            sLineLen = line_start();
            sLine[sLineLen] = 0;
            sDropLine = 1;
            sLineCur = 0;
            continue;
        }
        sLine[sLineLen++] = ch;
        sLine[sLineLen] = 0;
        sLineCur++;
    }
}

static void poll_connected(DWORD now)
{
    char buf[256];
    int n, e, i;

    if (sTcp == INVALID_SOCKET) {
        restart_discovery();
        return;
    }
    for (i = 0; i < 4; i++) {
        n = recv(sTcp, buf, (int)sizeof buf, 0);
        if (n > 0) {
            sLastRxTick = now;
            rx_append(buf, n);
            continue;
        }
        if (n == 0) {
            fail("peer closed", 0, E_LOST);
            restart_discovery();
            return;
        }
        e = WSAGetLastError();
        if (e == WSAEWOULDBLOCK) break;
        fail("recv", e, E_LOST);
        restart_discovery();
        return;
    }
    if ((DWORD)(now - sLastRxTick) > RX_TIMEOUT) {
        fail("rx timeout", 0, E_LOST);
        restart_discovery();
    }
}

/* ---------- публичный интерфейс ---------- */

int net_start(void)
{
    WSADATA wsa;
    int rc;

    if (sWsa) return 1;
    rc = WSAStartup(0x0101, &wsa);
    if (rc != 0) {
        sWsa = 0;
        fail("winsock startup", rc, E_WINSOCK);
        sState = AMITY_NET_OFFLINE;
        sStateTick = GetTickCount();
        return 0;
    }
    sWsa = 1;
    sState = AMITY_NET_IDLE;
    sStateTick = GetTickCount();
    amity_log("winsock ready", 0);
    restart_discovery();
    return 1;
}

void net_shutdown(void)
{
    stop_tcp();
    if (sUdp != INVALID_SOCKET) {
        closesocket(sUdp);
        sUdp = INVALID_SOCKET;
    }
    if (sWsa) {
        WSACleanup();
        sWsa = 0;
    }
    sState = AMITY_NET_OFFLINE;
    amity_log("net shutdown", 0);
}

void net_poll(void)
{
    DWORD now = GetTickCount();

    if (!sWsa) {
        if ((DWORD)(now - sStateTick) >= OFFLINE_RETRY) net_start();
        return;
    }
    switch (sState) {
    case AMITY_NET_DISCOVER:
        poll_discover(now);
        break;
    case AMITY_NET_CONNECTING:
        poll_connecting(now);
        break;
    case AMITY_NET_CONNECTED:
        poll_connected(now);
        break;
    case AMITY_NET_OFFLINE:
        if ((DWORD)(now - sStateTick) >= OFFLINE_RETRY) restart_discovery();
        break;
    default:
        restart_discovery();
        break;
    }
}

void net_set_fallback(const char *host, int port)
{
    if (host) set_str(sFallbackHost, (int)sizeof sFallbackHost, host);
    else sFallbackHost[0] = 0;
    if (port > 0 && port < 65536) sFallbackPort = port;
}

void net_set_broadcast(const char *addr)
{
    if (addr && addr[0]) set_str(sBroadcast, (int)sizeof sBroadcast, addr);
}

void net_set_discover_port(int port)
{
    if (port >= 1 && port <= 65535) sDiscoverPort = (unsigned short)port;
    /* вне диапазона — остаётся значение по умолчанию AMITY_NET_DISCOVER_PORT */
}

int net_state(void)
{
    return sState;
}

int net_is_connected(void)
{
    return (sWsa && sState == AMITY_NET_CONNECTED && sTcp != INVALID_SOCKET) ? 1 : 0;
}

int net_send_line(const char *line)
{
    char buf[AMITY_NET_LINE_MAX + 4];
    int len;

    if (!line || !net_is_connected()) return 0;
    len = (int)strlen(line);
    if (len > AMITY_NET_LINE_MAX - 2) len = AMITY_NET_LINE_MAX - 2;
    memcpy(buf, line, (size_t)len);
    buf[len++] = '\r';
    buf[len++] = '\n';
    buf[len] = 0;

    if (send(sTcp, buf, len, 0) == SOCKET_ERROR) {
        fail("send", WSAGetLastError(), E_SEND);
        return 0;
    }
    return 1;
}

int net_read_line(char *out, int cap)
{
    int i, n;

    if (!out || cap <= 0) return 0;
    if (sLineLen <= 0) return 0;
    for (i = 0; i < sLineLen; i++)
        if (sLine[i] == '\n') break;
    if (i >= sLineLen) return 0;

    n = i;
    if (n > 0 && sLine[n - 1] == '\r') n--;
    if (n > cap - 1) n = cap - 1;
    memcpy(out, sLine, (size_t)n);
    out[n] = 0;

    sLineLen -= i + 1;
    if (sLineLen < 0) sLineLen = 0;
    memmove(sLine, sLine + i + 1, (size_t)sLineLen);
    sLine[sLineLen] = 0;
    return 1;
}

int net_take_connected(void)
{
    int v = sNewConnection;
    sNewConnection = 0;
    return v;
}

const char *net_host_addr(void)  { return sHostAddr; }
const char *net_host_name(void)  { return sHostName; }
const char *net_local_addr(void) { return sLocalAddr; }
int net_peer_port(void)          { return sPeerPort; }
const char *net_last_error(void) { return sLastError; }

void net_clear_error(void)
{
    sLastError[0] = 0;
}
