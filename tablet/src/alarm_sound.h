#ifndef AMITY_ALARM_SOUND_H
#define AMITY_ALARM_SOUND_H

/* Звук будильника: winmm PlaySoundA с коротким синтезированным WAV
   (SND_MEMORY|SND_ASYNC|SND_LOOP — петля играет в фоне), запасной
   вариант — MessageBeep, если звукового устройства нет.  Никаких файлов
   и внешних ресурсов: сигнал собирается в память при первом срабатывании.
   Совместимость: Windows 95 / Win32 API, winmm.lib (PlaySoundA), user32
   (MessageBeep). */

void alarm_sound_start(void);   /* начать повторяющийся сигнал (идемпотентно) */
void alarm_sound_stop(void);    /* остановить (выключение/пропуск/выход) */
void alarm_sound_poll(void);    /* каденция запасного MessageBeep; звать в тике */

/* Сборка WAV в память (заголовки RIFF + 8-битные семплы 8 кГц, моно).
   Возвращает размер в байтах, 0 — буфер мал.  Без WinAPI, чтобы
   синтетический тест проверял структуру сигнала без звукового устройства. */
int alarm_sound_build(char *buf, int cap);

#endif
