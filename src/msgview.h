/* msgview.h - vista de un mensaje: cabeceras, cuerpo, barra de adjuntos
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_MSGVIEW_H
#define PELICANMAIL_MSGVIEW_H

#include <gtk/gtk.h>

typedef struct _MsgView MsgView;

MsgView   *msgview_new(void);
GtkWidget *msgview_widget(MsgView *mv);
gboolean   msgview_show_file(MsgView *mv, const char *path, GError **err);
void       msgview_clear(MsgView *mv);
void       msgview_free(MsgView *mv);
char      *msgview_title(MsgView *mv);
void       msgview_set_thumbnails(MsgView *mv, gboolean on);
void       msgview_set_attach_bottom(MsgView *mv, gboolean bottom);

#endif
