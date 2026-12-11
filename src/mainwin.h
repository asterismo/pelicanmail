/* mainwin.h - ventana principal de tres paneles
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_MAINWIN_H
#define PELICANMAIL_MAINWIN_H

#include <gtk/gtk.h>

typedef struct _MainWin MainWin;

MainWin *mainwin_new(void);
void     mainwin_set_root(MainWin *mw, const char *dir);
void     mainwin_add_files(MainWin *mw, char **files);
void     mainwin_refresh_accounts(MainWin *mw);
void     mainwin_first_run(MainWin *mw);
void     mainwin_start_sync(MainWin *mw);
void     mainwin_present(MainWin *mw);

#endif
