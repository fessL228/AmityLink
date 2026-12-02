#ifndef AMITY_STORE_H
#define AMITY_STORE_H

/* Настройки клиента в amity.ini рядом с EXE.
   Только ANSI-API Windows: GetPrivateProfileString / WritePrivateProfileString. */

#include "render.h"

#define AMITY_STORE_HOST_MAX 48
#define AMITY_STORE_PORT_DEF 47891

typedef struct {
    char host[AMITY_STORE_HOST_MAX];       /* резервный IP хоста, [net] Host= */
    int  port;                             /* [net] Port= */
    char broadcast[AMITY_STORE_HOST_MAX];  /* [net] Broadcast= */
    int  discoverPort;                     /* [net] DiscoverPort= */
} AmityNetConfig;

/* Каталог EXE с завершающим обратным слэшем. 0 — путь получить не удалось. */
int amity_app_dir(char *out, int cap);

void store_net_defaults(AmityNetConfig *n);
int  store_load_net(AmityNetConfig *n);       /* 1 — файл прочитан, 0 — взяты значения по умолчанию */
void store_save_net(const AmityNetConfig *n);

/* Копия будильника: чтобы клиент звенел и без хоста. */
int  store_load_alarm(AmityState *s, long *lastRingDay);
void store_save_alarm(const AmityState *s, long lastRingDay);

int  store_load_page(void);                   /* [ui] Page= */
void store_save_page(int page);

/* Язык интерфейса и тема: [ui] Lang= (0 русский, 1 English),
   [ui] Theme= (0 светлая, 1 тёмная).  По умолчанию русский/светлая. */
void store_ui_defaults(int *lang, int *theme);
int  store_load_ui(int *lang, int *theme);    /* 1 — файл прочитан */
void store_save_ui(int lang, int theme);

/* Заметки: ровно AMITY_NOTE_BYTES байт в notes.dat рядом с EXE.
   Сохранение атомарное: пишем notes.tmp и переименовываем. */
int  store_notes_load(unsigned char *bits, int bytes);
void store_notes_save(const unsigned char *bits, int bytes);

#endif
