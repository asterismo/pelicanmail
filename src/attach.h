/* attach.h - manejo de adjuntos: guardar, abrir con la aplicación asociada
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_ATTACH_H
#define PELICANMAIL_ATTACH_H

#include <gtk/gtk.h>
#include <gio/gio.h>
#include <gmime/gmime.h>

/* Nombre de archivo seguro (sin rutas ni caracteres de control). Nuevo. */
char     *attach_filename(GMimePart *part, guint index);

/* Tipo MIME efectivo: el declarado, o adivinado por el nombre si el
 * declarado es genérico (application/octet-stream). Nuevo. */
char     *attach_content_type(GMimePart *part, const char *filename);

/* Tamaño decodificado en bytes */
gssize    attach_size(GMimePart *part);

gboolean  attach_save(GMimePart *part, const char *path, GError **err);

/* Extrae a un directorio temporal privado y devuelve la ruta. Nuevo. */
char     *attach_extract_temp(GMimePart *part, guint index, GError **err);

/* Abre con 'app', o con la aplicación por defecto para su tipo MIME,
 * o como último recurso con xdg-open. Pide confirmación para tipos
 * ejecutables. */
gboolean  attach_open(GMimePart *part, guint index, GAppInfo *app,
                      GtkWidget *parent, GError **err);

/* Borra temporales de adjuntos de sesiones anteriores */
void      attach_cleanup_stale(void);

#endif
