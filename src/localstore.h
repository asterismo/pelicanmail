/* localstore.h - guardar mensajes en carpetas locales: Maildir (cur/),
 * MH de Sylpheed (1, 2, 3…) o carpeta de archivos .eml
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_LOCALSTORE_H
#define PELICANMAIL_LOCALSTORE_H

#include <glib.h>

gboolean local_is_maildir(const char *dir);

/* Copia o mueve el archivo 'src' a 'destdir'. Devuelve la ruta nueva o NULL */
char    *local_store_file(const char *src, const char *destdir, gboolean move);

/* Guarda un mensaje (bytes) en 'destdir'. maildir_flags: letras Maildir
 * para el nombre (por ejemplo "S"). Devuelve la ruta nueva o NULL. */
char    *local_store_bytes(const char *destdir, GBytes *data, const char *maildir_flags);

#endif
