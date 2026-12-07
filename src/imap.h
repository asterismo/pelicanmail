/* imap.h - cliente IMAP4rev1 mínimo sobre GIO (síncrono: usar en un hilo)
 *
 * TLS con verificación de certificados del sistema (glib-networking). Un
 * certificado no confiable se puede aceptar por su huella SHA-256.
 *
 * PelicanMail - GPLv3 o posterior */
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
/* Descarga encabezados (headers_only) o el mensaje entero de un UID */
GBytes    *imap_fetch_uid(ImapConn *c, guint32 uid, gboolean headers_only, GError **err);
/* Descarga varios UIDs en tandas; llama a 'each' por cada mensaje */
typedef void (*ImapEachFunc)(guint32 uid, GBytes *data, gpointer user);
gboolean   imap_fetch_many(ImapConn *c, const guint32 *uids, guint n, gboolean headers_only,
                           ImapEachFunc each, gpointer user, GError **err);
/* Cantidad de no leídos de una carpeta sin seleccionarla */
gboolean   imap_status_unseen(ImapConn *c, const char *raw, guint *unseen, GError **err);
gboolean   imap_store_seen(ImapConn *c, guint32 uid, gboolean seen, GError **err);

void       imap_folder_free(ImapFolder *f);
void       imap_msginfo_free(ImapMsgInfo *m);

/* Utilidad: UTF-7 modificado de IMAP (RFC 3501 §5.1.3) a UTF-8 */
char      *imap_mutf7_to_utf8(const char *s);

#endif
