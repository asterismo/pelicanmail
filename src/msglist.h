/* msglist.h - modelo de la lista de mensajes
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 *
 * Un GtkTreeModel propio sobre el índice de la carpeta (Summary): cada
 * fila es solo un número que apunta a un MsgRow, y las columnas se
 * calculan al dibujar. Con 50 mil mensajes ocupa unos pocos megabytes,
 * en vez de una copia de cada texto por columna como un GtkListStore.
 */
#ifndef PELICANMAIL_MSGLIST_H
#define PELICANMAIL_MSGLIST_H

#include <gtk/gtk.h>
#include "summary.h"

enum { L_ATTACH, L_CRYPTO, L_FROM, L_SUBJECT, L_DATESTR, L_DATE, L_PATH,
       L_SIZESTR, L_SIZE, L_NATT, L_CRYPTOK, L_UID, L_UNREAD, L_WEIGHT,
       L_FLAGGED, L_BG, L_ANSWERED, L_ACCOUNT, L_N };

#define FLAG_BG "#FFF0D2"   /* fondo de los mensajes importantes */

#define MSG_TYPE_LIST  (msg_list_get_type())
#define MSG_LIST(o)    (G_TYPE_CHECK_INSTANCE_CAST((o), MSG_TYPE_LIST, MsgList))

typedef struct _MsgList MsgList;

GType     msg_list_get_type(void);
MsgList  *msg_list_new(void);

/* Muestra las filas 'idx' (guint, índices en s->rows; se las queda) del
 * índice 's'. Conviene sacar el modelo de la vista antes de llamarla. */
void      msg_list_set(MsgList *l, Summary *s, GArray *idx);
void      msg_list_clear(MsgList *l);
Summary  *msg_list_summary(MsgList *l);
/* Carpetas de lo que uno manda: la columna Remitente muestra a quién va
 * (se llama antes de msg_list_set) */
void      msg_list_set_show_to(MsgList *l, gboolean on);
guint     msg_list_length(MsgList *l);

MsgRow   *msg_list_row(MsgList *l, GtkTreeIter *it);
void      msg_list_changed(MsgList *l, GtkTreeIter *it);
void      msg_list_set_path(MsgList *l, GtkTreeIter *it, const char *path);
void      msg_list_remove(MsgList *l, GtkTreeIter *it);
gboolean  msg_list_find_uid(MsgList *l, guint32 uid, GtkTreeIter *it);
/* Igual, pero en la Entrada combinada (acc no NULL: también la cuenta) */
gboolean  msg_list_find(MsgList *l, const char *acc, guint32 uid, GtkTreeIter *it);

#endif
