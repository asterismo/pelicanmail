/* compose.h - ventana para escribir, responder y reenviar mensajes
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_COMPOSE_H
#define PELICANMAIL_COMPOSE_H

#include <gtk/gtk.h>
#include "account.h"

typedef enum {
    COMPOSE_NONE = 0,
    COMPOSE_NEW,
    COMPOSE_REPLY,
    COMPOSE_REPLY_ALL,
    COMPOSE_FORWARD,
    COMPOSE_DRAFT        /* seguir un borrador guardado */
} ComposeMode;

/* Pide una contraseña en el hilo principal. smtp: para el servidor de
 * envío. why: motivo (p. ej. «la rechazó el servidor») o NULL si es la
 * primera vez: entonces puede devolver la guardada sin preguntar.
 * Devuelve NULL si el usuario cancela. */
typedef char *(*ComposePasswordFunc)(Account *a, gboolean smtp, const char *why,
                                     gpointer data);
void compose_set_password_func(ComposePasswordFunc f, gpointer data);

/* path: mensaje de origen (responder, reenviar, borrador) o NULL.
 * account_id/folder/uid: de dónde viene (IMAP), para marcarlo como
 * respondido o borrar el borrador viejo; pueden ser NULL/0. */
void compose_open(GtkWindow *parent, ComposeMode mode, const char *path,
                  const char *account_id, const char *folder, guint32 uid);

/* Mensaje nuevo con Para ya cargado (desde la libreta) */
void compose_open_to(GtkWindow *parent, const char *account_id, const char *to);

#endif
