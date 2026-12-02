/* Оффлайн-тест приёмного буфера net.cpp.

   Сеть не нужна: Winsock-функции не вызываются, но линкуются из wsock32.lib,
   чтобы разрешились ссылки в невызванных функциях net.cpp.  Модуль
   включается целиком (приёмная логика статическая), стабы заменяют
   store-зависимости (amity_log/amity_app_dir).

   Проверяет сценарии с физического планшета Windows 95:
   - пачка строк одним TCP-сегментом (приветствие хоста, каскад NEWS_*)
     больше старого буфера 512 байт — все строки должны дойти;
   - одна строка длиннее лимита AMITY_NET_LINE_MAX роняется, строки до и
     после неё в той же пачке сохраняются;
   - накопитель (AMITY_NET_RX_MAX) полон неразобранными строками — лишнее
     роняется, память цела, буфер полностью разбирается.

   Сборка: tools/net_test/build.bat (Windows x86, MSVC 14.44).
*/

#define static            /* сделать внутренности net.cpp видимыми тесту */
#include <windows.h>
#include <winsock.h>
#include <stdio.h>
#include <string.h>

/* Стаб вместо store.cpp: net.cpp сам реализует amity_log, но каталог
   приложения для него берётся из store.h (amity_app_dir). */
int amity_app_dir(char *out, int cap)
{
    if (!out || cap <= 0) return 0;
    strcpy(out, "C:\\test\\");
    return 1;
}

#include "net.cpp"
#undef static

static int gChecks;
static int gFail;

static void ok(int cond, const char *what)
{
    gChecks++;
    if (!cond) {
        gFail++;
        printf("FAIL %s\n", what);
    }
}

static void eq_int(int got, int want, const char *what)
{
    gChecks++;
    if (got != want) {
        gFail++;
        printf("FAIL %s: got %d want %d\n", what, got, want);
    }
}

static void eq_str(const char *got, const char *want, const char *what)
{
    gChecks++;
    if (strcmp(got, want) != 0) {
        gFail++;
        printf("FAIL %s: got \"%s\" want \"%s\"\n", what, got, want);
    }
}

/* ---------- пачка строк одним сегментом ---------- */

static void test_burst(void)
{
    char burst[1400];
    char want[1400];
    char out[AMITY_NET_LINE_MAX];
    char got[1400];
    int n = 0, w = 0, gn = 0, i, rc;

    /* Приветствие хоста: TIME, каскад NEWS_* из 6 новостей, NEWS_END.
       Длины заголовков доводят пачку больше старого буфера в 512 байт —
       ровно сценарий «RSS не показан + Переполнен буфер» на планшете. */
    n += sprintf(burst + n, "TIME|1542100000|180|0730|1\r\n");
    w += sprintf(want + w, "TIME|1542100000|180|0730|1\n");
    n += sprintf(burst + n, "NEWS_BEGIN\r\n");
    w += sprintf(want + w, "NEWS_BEGIN\n");
    for (i = 0; i < 6; i++) {
        n += sprintf(burst + n,
                     "NEWS_ITEM|Item number %d of six in the burst "
                     "to exceed the old 512-byte line buffer|Source|12:%02d\r\n",
                     i, 30 + i);
        w += sprintf(want + w,
                     "NEWS_ITEM|Item number %d of six in the burst "
                     "to exceed the old 512-byte line buffer|Source|12:%02d\n",
                     i, 30 + i);
    }
    n += sprintf(burst + n, "NEWS_END\r\n");
    w += sprintf(want + w, "NEWS_END\n");

    ok(n > 512, "burst: exceeds old 512-byte buffer");
    ok(n <= AMITY_NET_RX_MAX, "burst: fits the receive queue");

    rx_append(burst, n);
    ok(sDropLine == 0, "burst: nothing dropped");
    ok(net_last_error()[0] == 0, "burst: no overflow reported");

    while ((rc = net_read_line(out, (int)sizeof out)) == 1) {
        int L = (int)strlen(out);
        memcpy(got + gn, out, (size_t)L);
        gn += L;
        got[gn++] = '\n';
    }
    eq_int(rc, 0, "burst: drained exactly");
    got[gn] = 0;
    eq_int(gn, w, "burst: byte count matches");
    eq_str(got, want, "burst: lines preserved in order");
    eq_int(sLineLen, 0, "burst: queue empty after drain");
}

/* ---------- длинная строка: роняется только она ---------- */

static void test_long_line(void)
{
    char burst[700];
    char out[AMITY_NET_LINE_MAX];
    int n = 0, i, lines = 0, rc;

    n += sprintf(burst + n, "OK1\r\n");
    n += sprintf(burst + n, "LONG|");
    for (i = 0; i < 600; i++) burst[n++] = 'x';
    n += sprintf(burst + n, "\r\nOK2\r\n");

    rx_append(burst, n);
    ok(sDropLine == 0, "long line: drop finished at newline");

    while ((rc = net_read_line(out, (int)sizeof out)) == 1) {
        if (lines == 0) eq_str(out, "OK1", "long line: first line kept");
        if (lines == 1) eq_str(out, "OK2", "long line: last line kept");
        lines++;
    }
    eq_int(rc, 0, "long line: drained");
    eq_int(lines, 2, "long line: only surrounding lines survive");
    ok(net_last_error()[0] != 0, "long line: overflow reported");
}

/* ---------- накопитель полон: лишнее роняется, память цела ---------- */

static void test_queue_full(void)
{
    char line[64];
    char out[AMITY_NET_LINE_MAX];
    int i, L, total = 0, lines = 0, rc;

    /* 100 строк по ~55 байт = ~5500 байт: больше ёмкости накопителя */
    for (i = 0; i < 100; i++) {
        L = sprintf(line, "LINE|%03d|abcdefghijklmnopqrstuvwxyz0123456789\r\n", i);
        rx_append(line, L);
        total += L;
    }
    ok(total > AMITY_NET_RX_MAX, "queue full: burst bigger than queue");
    ok(net_last_error()[0] != 0, "queue full: overflow reported");

    while ((rc = net_read_line(out, (int)sizeof out)) == 1) lines++;
    eq_int(rc, 0, "queue full: drained");
    ok(lines > 0, "queue full: some lines survived");
    ok(lines < 100, "queue full: overflow dropped tail");
    eq_int(sLineLen, 0, "queue full: queue empty after drain");
    eq_int(sDropLine, 0, "queue full: drop cleared");
    ok(net_last_error()[0] != 0, "queue full: error still visible");
}

/* ---------- main ---------- */

int main(void)
{
    printf("AmityLink net buffer test: line max %d, rx queue %d\n",
           AMITY_NET_LINE_MAX, AMITY_NET_RX_MAX);

    test_burst();
    test_long_line();
    test_queue_full();

    printf("net_test: %d checks, %d failed\n", gChecks, gFail);
    return gFail ? 1 : 0;
}
