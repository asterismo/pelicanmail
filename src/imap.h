/* imap.h - cliente IMAP4rev1 mínimo sobre GIO (síncrono: usar en un hilo)
 *
 * TLS con verificación de certificados del sistema (glib-networking). Un
 * certificado no confiable se puede aceptar por su huella SHA-256.
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_IMAP_H
#define PELICANMAIL_IMAP_H

#include <gio/gio.h>
#include "account.h"

#define IMAP_ERROR (imap_error_quark())
GQuark imap_error_quark(void);

typedef enum {
    IMAP_ERROR_PROTOCOL,      /* respuesta inesperada */
    IMAP_ERROR_NO,            /* el servidor respondió NO */
    IMAP_ERROR_BAD,           /* el servidor respondió BAD */
    IMAP_ERROR_AUTH,          /* usuario o contraseña incorrectos */
    IMAP_ERROR_CERT,          /* certificado no confiable (ver cert_*) */
    IMAP_ERROR_NO_TLS         /* se pidió STARTTLS y el servidor no lo ofrece */
} ImapError;

typedef struct _ImapConn ImapConn;

typedef struct {
    char     *name;        /* nombre en UTF-8 para mostrar */
    char     *raw;         /* nombre tal como lo usa el servidor (UTF-7 mod.) */
    char      delim;
    gboolean  noselect;
    char     *special;     /* "\Sent", "\Trash", ... o NULL */
} ImapFolder;

typedef struct {
    guint32   uid;
    char     *flags;       /* letras Maildir: S (leído), R, F, T, D */
    gint64    internaldate;
    gint64    size;
} ImapMsgInfo;

typedef struct {
    guint32   uidvalidity;
    guint32   uidnext;
    guint32   exists;
} ImapSelect;

/* Conectar y autenticar. trusted_fpr: huella SHA-256 (hex) de un
 * certificado que el usuario aceptó antes, o NULL. Si el certificado no es
 * confiable, devuelve NULL con IMAP_ERROR_CERT y deja en *cert_fpr y
 * *cert_info la huella y una descripción para mostrar. */
ImapConn  *imap_connect(const char *host, int port, AccountSecurity sec,
                        const char *trusted_fpr, GCancellable *cancel,
                        char **cert_fpr, char **cert_info,
                        AccountSecurity *used_sec, GError **err);
/* Si se pidió SSL/TLS y el puerto habla IMAP sin cifrar, se usa STARTTLS
 * (nunca texto plano) y *used_sec lo indica. */

/* Conecta y negocia TLS sin iniciar sesión, para «Probar conexión» */
gboolean   imap_test(const char *host, int port, AccountSecurity sec,
                     const char *trusted_fpr, GCancellable *cancel,
                     char **cert_fpr, char **cert_info,
                     AccountSecurity *used_sec, GError **err);
gboolean   imap_login(ImapConn *c, const char *user, const char *pass, GError **err);
void       imap_logout(ImapConn *c);    /* también libera */

GPtrArray *imap_list(ImapConn *c, GError **err);                 /* ImapFolder* */
gboolean   imap_select(ImapConn *c, const char *raw, gboolean readonly,
                       ImapSelect *out, GError **err);
GPtrArray *imap_fetch_infos(ImapConn *c, GError **err);          /* ImapMsgInfo* */
/* Tamaño y cantidad de adjuntos (por BODYSTRUCTURE) sin bajar nada más;
 * -1 si el servidor no lo dio */
typedef void (*ImapInfoFunc)(guint32 uid, gint64 size, gint attachments, gpointer user);
gboolean   imap_fetch_infos_struct(ImapConn *c, const guint32 *uids, guint n, ImapInfoFunc each,
                                   gpointer user, GError **err);
/* Descarga encabezados (headers_only) o el mensaje entero de un UID */
GBytes    *imap_fetch_uid(ImapConn *c, guint32 uid, gboolean headers_only, GError **err);
/* Descarga varios UIDs en tandas; llama a 'each' por cada mensaje */
typedef void (*ImapEachFunc)(guint32 uid, GBytes *data, gpointer user);
gboolean   imap_fetch_many(ImapConn *c, const guint32 *uids, guint n, gboolean headers_only,
                           ImapEachFunc each, gpointer user, GError **err);
/* Cantidad de no leídos de una carpeta sin seleccionarla */
gboolean   imap_status_unseen(ImapConn *c, const char *raw, guint *unseen, GError **err);
gboolean   imap_store_seen(ImapConn *c, guint32 uid, gboolean seen, GError **err);
/* uidset: "12" o "3,5,9". flags: "\\Flagged", "\\Seen"... */
gboolean   imap_store_flags(ImapConn *c, const char *uidset, const char *flags,
                            gboolean on, GError **err);
/* Mueve de la carpeta seleccionada a 'dest' (MOVE, o COPY + borrar) */
gboolean   imap_move(ImapConn *c, const char *uidset, const char *dest, GError **err);
/* Copia de la carpeta seleccionada a 'dest' (misma cuenta) */
gboolean   imap_copy(ImapConn *c, const char *uidset, const char *dest, GError **err);
/* Borra para siempre (\Deleted + EXPUNGE) */
gboolean   imap_delete(ImapConn *c, const char *uidset, GError **err);
gboolean   imap_quota(ImapConn *c, guint64 *used_kib, guint64 *limit_kib);
/* Avance de una respuesta larga (la lista de una carpeta grande): f se
 * llama cada 500 líneas «*» con lo leído y el total esperado. NULL lo saca. */
typedef void (*ImapProgressFunc)(gpointer data, const char *label, guint done, guint total);
void       imap_set_progress(ImapConn *c, ImapProgressFunc f, gpointer data, const char *label,
                             guint total);
/* Agrega un mensaje a una carpeta (Enviados, Borradores) */
gboolean   imap_append(ImapConn *c, const char *mailbox, const char *flags,
                       GBytes *data, GError **err);

void       imap_folder_free(ImapFolder *f);
void       imap_msginfo_free(ImapMsgInfo *m);

/* UIDs (en la carpeta seleccionada) con ese encabezado: "3,5" o "" */
char      *imap_search_header(ImapConn *c, const char *header, const char *value,
                              GError **err);

/* Busca texto en el cuerpo (UID SEARCH BODY, en el servidor): "3,5" o "" */
char      *imap_search_body(ImapConn *c, const char *text, GError **err);

/* Negocia TLS sobre una conexión ya abierta (también la usa SMTP). Si el
 * certificado no es confiable: NULL con IMAP_ERROR_CERT y la huella y
 * descripción en *cert_fpr / *cert_info. */
GIOStream *tls_wrap(GIOStream *base, const char *host, int port, const char *trusted,
                    GCancellable *cancel, char **cert_fpr, char **cert_info, GError **err);

/* Utilidad: UTF-7 modificado de IMAP (RFC 3501 §5.1.3) a UTF-8 */
char      *imap_mutf7_to_utf8(const char *s);
char      *imap_utf8_to_mutf7(const char *s);
gboolean   imap_create(ImapConn *c, const char *raw, GError **err);
gboolean   imap_delete_mailbox(ImapConn *c, const char *raw, GError **err);
gboolean   imap_rename(ImapConn *c, const char *from, const char *to, GError **err);

#endif
