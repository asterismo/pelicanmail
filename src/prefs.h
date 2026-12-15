/* prefs.h - preferencias de lectura y redacción (fuente, texto plano, HTML)
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_PREFS_H
#define PELICANMAIL_PREFS_H

#include <gtk/gtk.h>

/* Texto plano con fuente monoespaciada al leer y al escribir */
gboolean    prefs_plain_mono(void);
void        prefs_set_plain_mono(gboolean on);
/* Fuente de ese modo («Monospace 10» por defecto) */
const char *prefs_body_font(void);
void        prefs_set_body_font(const char *font);
/* Mostrar el HTML de entrada cuando el mensaje lo tiene */
gboolean    prefs_prefer_html(void);
void        prefs_set_prefer_html(gboolean on);

/* Aplica la fuente a una vista de texto (o la del tema, si no hay modo
 * texto plano) */
void        prefs_apply_font(GtkWidget *text_view);

/* Avisos de cambio (para las ventanas abiertas) */
typedef void (*PrefsFunc)(gpointer data);
guint       prefs_connect(PrefsFunc f, gpointer data);
void        prefs_disconnect(guint id);

#endif
