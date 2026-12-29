/* undo.h - deshacer y rehacer en campos de texto
 *
 * GTK 2 no trae deshacer ni en GtkTextView ni en GtkEntry. Esto lo agrega:
 * Ctrl+Z deshace, Ctrl+Shift+Z o Ctrl+Y rehace, y el menú del botón
 * derecho suma «Deshacer» y «Rehacer». Lo que se escribe seguido se agrupa
 * por palabras; un pegado o un borrado de una selección es un solo paso.
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_UNDO_H
#define PELICANMAIL_UNDO_H

#include <gtk/gtk.h>

/* w es un GtkTextView o un GtkEntry */
void     undo_attach(GtkWidget *w);
gboolean undo_undo(GtkWidget *w);
gboolean undo_redo(GtkWidget *w);
gboolean undo_can_undo(GtkWidget *w);
gboolean undo_can_redo(GtkWidget *w);
/* olvida el historial (tras cargar el contenido inicial) */
void     undo_reset(GtkWidget *w);

#endif
