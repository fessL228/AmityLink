/* AmityLink — звук будильника (Windows 95, winmm).

   Сигнал — короткая различимая каденция из трёх тонов с паузами, одна
   петля ~0.9 c.  Синтезируется в память при первом срабатывании и
   проигрывается SND_MEMORY|SND_ASYNC|SND_LOOP, пока alarm_sound_stop()
   не остановит.  Если PlaySound не смог начать (нет звуковой карты),
   включается запасной вариант: MessageBeep по каденции из app_tick —
   на Windows 95 он пищит встроенным динамиком даже без звукового
   устройства. */

#include <windows.h>
#include <mmsystem.h>          /* PlaySoundA (winmm.lib) */
#include <math.h>
#include <string.h>
#include "alarm_sound.h"

#define ALARM_RATE  8000       /* 8 кГц — хватает для тона и дёшево на 486 */
#define ALARM_AMP   90         /* амплитуда 8-битного тона (0..127 от 128) */

static char  sWav[8192];
static int   sWavLen;
static int   sPlaying;         /* PlaySound крутит петлю */
static int   sFallback;        /* звука нет: MessageBeep по каденции */
static DWORD sFallbackTick;    /* GetTickCount последнего гудка */

/* ---------- сборка WAV ---------- */

static void le16(char *p, unsigned v)
{
    p[0] = (char)(v & 0xFF);
    p[1] = (char)((v >> 8) & 0xFF);
}

static void le32(char *p, unsigned long v)
{
    p[0] = (char)(v & 0xFF);
    p[1] = (char)((v >> 8) & 0xFF);
    p[2] = (char)((v >> 16) & 0xFF);
    p[3] = (char)((v >> 24) & 0xFF);
}

int alarm_sound_build(char *buf, int cap)
{
    /* Каденция: C6, пауза, E6, пауза, C6, длинная пауза — «дзынь-дзынь-
       дзынь…» с заметной границей петли. */
    static const struct { int freq; int ms; } seq[6] = {
        { 1046, 120 }, { 0, 90 }, { 1318, 120 },
        { 0, 90 },     { 1046, 120 }, { 0, 360 }
    };
    const int ramp = 10;       /* семплов атака/спад, чтобы тон не щёлкал */
    int dataLen = 0, total, i, j, pos = 0;

    for (i = 0; i < 6; i++) dataLen += seq[i].ms * ALARM_RATE / 1000;
    total = 44 + dataLen;
    if (!buf || cap < total) return 0;

    memcpy(buf + pos, "RIFF", 4); pos += 4;
    le32(buf + pos, (unsigned long)(total - 8)); pos += 4;
    memcpy(buf + pos, "WAVE", 4); pos += 4;
    memcpy(buf + pos, "fmt ", 4); pos += 4;
    le32(buf + pos, 16); pos += 4;               /* размер fmt */
    le16(buf + pos, 1); pos += 2;                /* PCM */
    le16(buf + pos, 1); pos += 2;                /* моно */
    le32(buf + pos, ALARM_RATE); pos += 4;
    le32(buf + pos, ALARM_RATE); pos += 4;       /* байт/с (8 бит) */
    le16(buf + pos, 1); pos += 2;                /* блок */
    le16(buf + pos, 8); pos += 2;                /* бит на семпл */
    memcpy(buf + pos, "data", 4); pos += 4;
    le32(buf + pos, (unsigned long)dataLen); pos += 4;

    for (i = 0; i < 6; i++) {
        int n = seq[i].ms * ALARM_RATE / 1000;
        double w = seq[i].freq
                 ? 2.0 * 3.14159265358979323846 * seq[i].freq / ALARM_RATE
                 : 0.0;
        for (j = 0; j < n; j++) {
            int v = 128;
            if (seq[i].freq) {
                v = 128 + (int)(ALARM_AMP * sin(w * j));
                if (j < ramp)      v = 128 + ((v - 128) * j) / ramp;
                if (j >= n - ramp) v = 128 + ((v - 128) * (n - 1 - j)) / ramp;
            }
            if (v < 0) v = 0;
            if (v > 255) v = 255;
            buf[pos++] = (char)v;
        }
    }
    return total;
}

/* ---------- воспроизведение ---------- */

void alarm_sound_start(void)
{
    if (sPlaying || sFallback) return;

    if (sWavLen <= 0) {
        sWavLen = alarm_sound_build(sWav, (int)sizeof sWav);
        if (sWavLen <= 0) {
            sFallback = 1;               /* буфер не влез: только гудки */
            sFallbackTick = 0;
            return;
        }
    }

    /* SND_MEMORY|SND_ASYNC|SND_LOOP: петля в фоне, память держим статиком.
       SND_NODEFAULT — не играть системный звук вместо нашего. */
    if (PlaySoundA((LPCSTR)sWav, NULL,
                   SND_MEMORY | SND_ASYNC | SND_LOOP | SND_NODEFAULT)) {
        sPlaying = 1;
    } else {
        sFallback = 1;                   /* нет звукового устройства */
        sFallbackTick = 0;
    }
}

void alarm_sound_stop(void)
{
    if (sPlaying) PlaySoundA(NULL, NULL, 0);
    sPlaying = 0;
    sFallback = 0;
    sFallbackTick = 0;
}

void alarm_sound_poll(void)
{
    DWORD now = GetTickCount();
    if (!sFallback) return;
    /* различимая каденция даже без звуковой карты: гудок каждые ~0.6 c */
    if (sFallbackTick == 0 || (DWORD)(now - sFallbackTick) >= 620) {
        sFallbackTick = now;
        MessageBeep(MB_OK);
    }
}
