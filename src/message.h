/* message.h - carga y análisis de mensajes con GMime
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_MESSAGE_H
#define PELICANMAIL_MESSAGE_H

#include <glib.h>
#include <gmime/gmime.h>

typedef enum {
    CRYPTO_NONE = 0,
    CRYPTO_SIGNED,            /* multipart/signed (PGP/MIME o S/MIME) */
    CRYPTO_ENCRYPTED,         /* multipart/encrypted */
    CRYPTO_INLINE_SIGNED,     /* -----BEGIN PGP SIGNED MESSAGE----- */
    CRYPTO_INLINE_ENCRYPTED   /* -----BEGIN PGP MESSAGE----- */
} CryptoKind;

/* Resumen para la lista de mensajes */
typedef struct {
    char      *path;
    char      *from;        /* nombre o dirección, UTF-8 */
    char      *from_name;   /* nombre del remitente o NULL */
    char      *from_email;  /* dirección del remitente o NULL (libreta) */
    char      *subject;     /* asunto decodificado (RFC 2047), UTF-8 */
    char      *to;          /* Para y Cc, para mostrar (filtro de la lista) */
    gint64     date;        /* epoch UTC, 0 si no hay */
    gint64     size;        /* tamaño del archivo en bytes */
    guint      n_attach;
    CryptoKind crypto;
} MsgSummary;

GMimeMessage *msg_load(const char *path, GError **err);

MsgSummary   *msg_summary_new(const char *path);
void          msg_summary_free(MsgSummary *s);

/* Texto del cuerpo para mostrar (UTF-8 válido, nuevo). El HTML se
 * convierte a texto plano. */
char         *msg_body_text(GMimeMessage *msg);

/* Partes adjuntas (GMimePart*, prestadas: viven mientras viva msg) */
GPtrArray    *msg_attachments(GMimeMessage *msg);

CryptoKind    msg_crypto_kind(GMimeMessage *msg);

/* Las mismas operaciones sobre cualquier raíz MIME (p. ej. el contenido
 * ya descifrado de un mensaje cifrado) */
GMimeObject  *msg_find_body(GMimeObject *root, gboolean *is_html);
char         *msg_body_text_obj(GMimeObject *root);
GPtrArray    *msg_attachments_obj(GMimeObject *root);

/* Utilidades de cabeceras (cadenas nuevas, UTF-8 válido) */
char         *msg_from_display(GMimeMessage *msg);
char         *msg_addr_list(InternetAddressList *list);
char         *msg_date_string(GMimeMessage *msg);

#endif
