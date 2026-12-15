/* bodyview.h - el cuerpo de un mensaje en una GtkTextView: texto plano con
 * enlaces y citas, o un HTML sencillo con imágenes incrustadas
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_BODYVIEW_H
#define PELICANMAIL_BODYVIEW_H

#include <gtk/gtk.h>
#include <gmime/gmime.h>

/* Estilos, cursor de mano y clic en los enlaces (una vez por vista) */
void     body_view_setup(GtkWidget *tv);

/* Texto plano: los enlaces quedan subrayados y se abren con un clic; las
 * líneas citadas («>») en otro color */
void     body_show_text(GtkWidget *tv, const char *text);

/* HTML sin motor web: negrita, cursiva, títulos, listas, citas, tablas
 * como texto, enlaces e imágenes incrustadas (cid: y data:). Las imágenes
 * de internet no se bajan (privacidad): devuelve cuántas quedaron sin
 * mostrar. */
guint    body_show_html(GtkWidget *tv, const char *html, GMimeObject *root);

/* El HTML tal cual, con sus imágenes incrustadas, en el navegador */
gboolean body_open_in_browser(const char *html, GMimeObject *root, GError **err);

/* Qué hacer con un enlace «mailto:» (por ejemplo, abrir la redacción) */
typedef void (*BodyMailtoFunc)(const char *address, gpointer data);
void     body_set_mailto_func(BodyMailtoFunc f, gpointer data);

#endif
