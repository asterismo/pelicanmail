/* netlog.h - registro de conexiones (IMAP y SMTP)
 *
 * Guarda en memoria las últimas líneas que se intercambiaron con los
 * servidores, para ver qué pasa cuando una cuenta no conecta. Las
 * contraseñas nunca se guardan: los comandos de autenticación quedan como
 * «AUTHENTICATE PLAIN ********». El contenido de los mensajes tampoco: de
 * un FETCH o un DATA solo queda la primera línea y el tamaño.
 *
 * Se puede escribir desde cualquier hilo; los oyentes se avisan en el
 * hilo principal.
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_NETLOG_H
#define PELICANMAIL_NETLOG_H

#include <glib.h>

typedef enum {
    NETLOG_INFO,    /* conectando, TLS negociado... */
    NETLOG_SEND,    /* lo que mandamos */
    NETLOG_RECV,    /* lo que contestó el servidor */
    NETLOG_ERROR
} NetLogKind;

typedef struct {
    guint64     seq;
    gint64      time;    /* microsegundos, hora local de g_get_real_time */
    NetLogKind  kind;
    char       *who;     /* cuenta o «Prueba de conexión» */
    char       *proto;   /* "IMAP", "SMTP" */
    char       *text;
} NetLogLine;

/* Nombre que acompaña a las líneas que escriba este hilo */
void     netlog_set_who(const char *who);

void     netlog(NetLogKind kind, const char *proto, const char *fmt, ...) G_GNUC_PRINTF(3, 4);
/* Datos crudos: solo la primera línea (recortada) y, si hay más, el tamaño */
void     netlog_data(NetLogKind kind, const char *proto, const char *data, gsize len);

/* Recorre las líneas guardadas con seq > after (hilo principal) */
void     netlog_foreach(guint64 after, void (*func)(const NetLogLine *l, gpointer data),
                        gpointer data);
void     netlog_clear(void);

/* Avisa (en el hilo principal, agrupado) que hay líneas nuevas */
guint    netlog_connect(void (*func)(gpointer data), gpointer data);
void     netlog_disconnect(guint id);

#endif
