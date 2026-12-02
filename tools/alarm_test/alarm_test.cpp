/* Оффлайн-тест синтеза звука будильника (alarm_sound_build).

   Звук на машине теста не проигрывается: проверяется только структура
   WAV в памяти — заголовки RIFF/fmt/data, размер, диапазон семплов и
   каденция (тон-пауза-тон-пауза-тон-длинная пауза).  alarm_sound_start/
   stop/poll в тесте не вызываются; ссылки на PlaySoundA и MessageBeep
   удовлетворяются winmm.lib/user32.lib при линковке.

   Сборка: tools/alarm_test/build.bat (Windows x86, MSVC 14.44).
*/

#include <stdio.h>
#include <string.h>
#include "alarm_sound.h"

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

static unsigned long rd32(const unsigned char *p)
{
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8) |
           ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

static unsigned rd16(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

/* Тон присутствует: в блоке есть семплы заметно выше/ниже тишины. */
static int has_tone(const unsigned char *s, int n)
{
    int i;
    for (i = 0; i < n; i++)
        if (s[i] > 140 || s[i] < 116) return 1;
    return 0;
}

/* Блок — полная тишина (ровно 128, тишина синтезируется константой). */
static int is_silence(const unsigned char *s, int n)
{
    int i;
    for (i = 0; i < n; i++)
        if (s[i] != 128) return 0;
    return 1;
}

int main(void)
{
    static char buf[8192];
    unsigned char *b = (unsigned char *)buf;
    int total, dataLen, i;

    total = alarm_sound_build(buf, (int)sizeof buf);
    ok(total > 0, "build returns size");
    eq_int(total, 7244, "build total size (44 + 7200 samples)");
    eq_int(alarm_sound_build(buf, 100), 0, "build small cap rejected");
    eq_int(alarm_sound_build(NULL, (int)sizeof buf), 0, "build null rejected");

    if (total <= 0) {
        printf("alarm_test: aborted, no wav\n");
        return gFail ? 1 : 0;
    }

    /* заголовки */
    ok(memcmp(b, "RIFF", 4) == 0, "RIFF magic");
    eq_int((int)rd32(b + 4), total - 8, "RIFF size field");
    ok(memcmp(b + 8, "WAVE", 4) == 0, "WAVE tag");
    ok(memcmp(b + 12, "fmt ", 4) == 0, "fmt tag");
    eq_int((int)rd32(b + 16), 16, "fmt chunk size");
    eq_int((int)rd16(b + 20), 1, "PCM format");
    eq_int((int)rd16(b + 22), 1, "mono");
    eq_int((int)rd32(b + 24), 8000, "sample rate");
    eq_int((int)rd32(b + 28), 8000, "byte rate");
    eq_int((int)rd16(b + 32), 1, "block align");
    eq_int((int)rd16(b + 34), 8, "bits per sample");
    ok(memcmp(b + 36, "data", 4) == 0, "data tag");
    dataLen = (int)rd32(b + 40);
    eq_int(dataLen, 7200, "data size");

    /* каденция: тон(120 мс) пауза(90) тон(120) пауза(90) тон(120) пауза(360) */
    {
        const int tA = 960, gA = 720, tB = 960, gB = 720, tC = 960, gC = 2880;
        int off = 44;
        ok(has_tone(b + off, tA), "first tone present");
        off += tA;
        ok(is_silence(b + off, gA), "first gap silent");
        off += gA;
        ok(has_tone(b + off, tB), "second tone present");
        off += tB;
        ok(is_silence(b + off, gB), "second gap silent");
        off += gB;
        ok(has_tone(b + off, tC), "third tone present");
        off += tC;
        ok(is_silence(b + off, gC), "tail silent");
        eq_int(off + gC, 44 + dataLen, "samples end at data boundary");
    }

    /* семплы в диапазоне 8-бит и атака/спад у тонов */
    {
        int peakHi = 0, peakLo = 0, rampOk = 1;
        for (i = 44; i < 44 + dataLen; i++) {
            if (b[i] > peakHi) peakHi = b[i];
            if (b[i] < peakLo) peakLo = b[i];
        }
        ok(peakHi > 200, "peak high near full scale");
        ok(peakLo < 56, "peak low near full scale");
        /* атака первого тона: первый семпл близок к тишине (128) */
        for (i = 0; i < 5; i++) {
            int v = (int)b[44 + i];
            if (v < 110 || v > 146) rampOk = 0;
        }
        ok(rampOk, "attack ramp starts near silence");
    }

    printf("alarm_test: %d checks, %d failed\n", gChecks, gFail);
    return gFail ? 1 : 0;
}
